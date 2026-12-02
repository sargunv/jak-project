#!/usr/bin/env python3
"""Drive a real PS Vita over Wi-Fi through vitacompanion (FTP on 1337, commands on 1338).

The Vita needs HENkaku with unsafe homebrew on and vitacompanion 1.11 or later (its user plugin
under *main and its kernel plugin under *KERNEL in ur0:tai/config.txt). Set VITA_IP.

  vita-hw.py ping
  vita-hw.py put <local> <ux0:remote>        upload a file (folders are created)
  vita-hw.py put-dir <local-dir> <ux0:dir>   upload a folder, skipping same-size files already there
  vita-hw.py progress <local-dir> <ux0:dir>  how much of a folder is on the Vita already
  vita-hw.py get <ux0:remote> <local>        download a file
  vita-hw.py ls <ux0:dir> | rm <ux0:path>      rm takes folders too
  vita-hw.py rm <ux0:remote>
  vita-hw.py install <vpk>                   unpack a VPK, upload it and promote it (install)
  vita-hw.py launch <TITLEID> | kill [TITLEID] | reboot
  vita-hw.py cmd '<vitacompanion command>'   e.g. 'press cross; wait 100ms; release cross'
  vita-hw.py run <TITLEID> <ux0:log> [--until TEXT] [--timeout S] [--out FILE]
      launch an installed app, poll its log until TEXT appears (or the app's log stops growing
      for 30 s), download the log, then close the app
"""

import argparse
import contextlib
import ftplib
import os
import socket
import struct
import sys
import tempfile
import time
import zipfile

FTP_PORT = 1337
CMD_PORT = 1338


def ip():
    v = os.environ.get("VITA_IP")
    if not v:
        sys.exit("set VITA_IP to the Vita's address")
    return v


def cmd(text):
    with socket.create_connection((ip(), CMD_PORT), timeout=5) as s:
        s.sendall((text + "\n").encode())
        try:
            s.settimeout(2)
            reply = s.recv(4096).decode(errors="replace").strip()
        except (TimeoutError, ConnectionResetError):
            reply = ""
    print(f">> {text}" + (f": {reply}" if reply else ""))
    return reply


def remote(path):
    # ux0:data/x -> ux0:/data/x, the form vitacompanion's FTP server takes
    dev, _, rest = path.partition(":")
    return f"{dev}:/{rest.lstrip('/')}"


def ftp():
    f = ftplib.FTP()
    f.connect(ip(), FTP_PORT, timeout=30)
    f.login()
    f.set_pasv(True)
    return f


def mkdirs(f, rdir):
    dev, _, rest = rdir.partition(":/")
    cur = f"{dev}:"
    for part in [p for p in rest.split("/") if p]:
        cur = f"{cur}/{part}"
        with contextlib.suppress(ftplib.error_perm):
            f.mkd(cur)


def size(f, rpath):
    try:
        f.voidcmd("TYPE I")
        return f.size(rpath)
    except ftplib.error_perm:
        return None


def put(f, local, rpath):
    mkdirs(f, rpath.rsplit("/", 1)[0])
    with open(local, "rb") as fh:
        f.storbinary(f"STOR {rpath}", fh, blocksize=1 << 16)


def get(f, rpath, local):
    # into a temporary file first: a failed download (the Vita crashed) keeps the last copy
    if local in ("-", "/dev/stdout"):
        f.retrbinary(f"RETR {rpath}", sys.stdout.buffer.write)
        return
    fd, tmp = tempfile.mkstemp(dir=os.path.dirname(os.path.abspath(local)), prefix=".vita-hw-")
    try:
        with os.fdopen(fd, "wb") as fh:
            f.retrbinary(f"RETR {rpath}", fh.write)
        os.replace(tmp, local)
    finally:
        if os.path.exists(tmp):
            os.unlink(tmp)


def title_id(sfo):
    # param.sfo: header, key table, data table; find TITLE_ID
    magic, _, key_off, data_off, n = struct.unpack_from("<4sIIII", sfo)
    if magic != b"\0PSF":
        sys.exit("not a param.sfo")
    for i in range(n):
        k, _, ln, _, d = struct.unpack_from("<HHIII", sfo, 20 + 16 * i)
        key = sfo[key_off + k : sfo.index(b"\0", key_off + k)].decode()
        if key == "TITLE_ID":
            return sfo[data_off + d : data_off + d + ln].rstrip(b"\0").decode()
    sys.exit("no TITLE_ID in param.sfo")


def put_tree(f, local, base):
    for root, _, files in os.walk(local):
        for name in files:
            lp = os.path.join(root, name)
            put(f, lp, base + "/" + os.path.relpath(lp, local).replace(os.sep, "/"))


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    ap.add_argument("op")
    ap.add_argument("args", nargs="*")
    ap.add_argument("--until", default=None)
    ap.add_argument("--timeout", type=float, default=600)
    ap.add_argument("--out", default=None)
    a = ap.parse_args()
    op, args = a.op, a.args

    if op == "ping":
        f = ftp()
        print(f.nlst(remote("ux0:")))
        f.quit()
    elif op == "put":
        f = ftp()
        put(f, args[0], remote(args[1]))
        f.quit()
    elif op == "put-dir":
        f = ftp()
        base = remote(args[1]).rstrip("/")
        n = skipped = 0
        for root, _, files in os.walk(args[0]):
            for name in files:
                lp = os.path.join(root, name)
                rp = base + "/" + os.path.relpath(lp, args[0]).replace(os.sep, "/")
                if size(f, rp) == os.path.getsize(lp):
                    skipped += 1
                    continue
                # Wi-Fi drops connections now and then: reconnect and send the file again
                for attempt in range(6):
                    try:
                        put(f, lp, rp)
                        break
                    except (OSError, EOFError, ftplib.Error) as e:
                        if attempt == 5:
                            raise
                        print(f"({rp}: {e}; retrying)", flush=True)
                        with contextlib.suppress(OSError, EOFError, ftplib.Error):
                            f.close()
                        time.sleep(5 * (attempt + 1))
                        f = ftp()
                n += 1
                print(f"{rp} ({os.path.getsize(lp) >> 10} KB)", flush=True)
        print(f"uploaded {n}, already there {skipped}")
        f.quit()
    elif op == "progress":
        f = ftp()
        base = remote(args[1]).rstrip("/")
        tot = done = n = nd = 0
        for root, _, files in os.walk(args[0]):
            for name in files:
                lp = os.path.join(root, name)
                sz = os.path.getsize(lp)
                tot, n = tot + sz, n + 1
                if size(f, base + "/" + os.path.relpath(lp, args[0]).replace(os.sep, "/")) == sz:
                    done, nd = done + sz, nd + 1
        f.quit()
        print(f"{nd} of {n} files, {done >> 20} of {tot >> 20} MB ({100 * done // max(tot, 1)}%)")
    elif op == "get":
        f = ftp()
        get(f, remote(args[0]), args[1])
        f.quit()
    elif op == "ls":
        f = ftp()
        f.retrlines(f"LIST {remote(args[0])}")
        f.quit()
    elif op == "rm":
        # a file, or a folder and everything in it
        f = ftp()

        def rm(path):
            try:
                f.delete(path)
                return
            except ftplib.error_perm:
                pass
            names = []
            f.retrlines(f"LIST {path}", names.append)
            for line in names:
                name = line.split(None, 8)[-1]
                if name not in (".", ".."):
                    rm(path.rstrip("/") + "/" + name)
            f.rmd(path)

        rm(remote(args[0]))
        f.quit()
    elif op == "install":
        # vitacompanion promotes an unpacked app folder (it doesn't install VPKs)
        with zipfile.ZipFile(args[0]) as z, tempfile.TemporaryDirectory() as tmp:
            tid = title_id(z.read("sce_sys/param.sfo"))
            z.extractall(tmp)
            cmd(f"quit {tid}")
            rdir = f"ux0:data/opengoal/install/{tid}"
            f = ftp()
            put_tree(f, tmp, remote(rdir))
            f.quit()
        reply = cmd(f"promote {rdir}")
        print(f"{tid}: {reply or 'promote sent'}")
    elif op == "launch":
        cmd(f"launch {args[0]}")
    elif op in ("kill", "quit"):
        cmd(f"quit {args[0] if args else 'all'}")
    elif op == "cmd":
        cmd(" ".join(args))
    elif op == "reboot":
        cmd("reboot")
    elif op == "run":
        title, rlog = args[0], remote(args[1])
        out = a.out or os.path.basename(args[1])
        f = ftp()
        with contextlib.suppress(ftplib.error_perm):
            f.delete(rlog)
        f.quit()
        cmd(f"launch {title}")
        start = last_change = time.time()
        last = -1
        while time.time() - start < a.timeout:
            time.sleep(5)
            try:
                f = ftp()
                n = size(f, rlog)
                if n is not None and n != last:
                    last, last_change = n, time.time()
                    if a.until:
                        get(f, rlog, out)
                        with open(out, errors="replace") as fh:
                            found = a.until in fh.read()
                        if found:
                            f.quit()
                            break
                f.quit()
            except (OSError, ftplib.Error) as e:
                print(f"(poll: {e})")
            if last >= 0 and not a.until and time.time() - last_change > 30:
                break
        f = ftp()
        get(f, rlog, out)
        f.quit()
        cmd(f"quit {title}")
        print(f"log: {out} ({os.path.getsize(out)} bytes, {time.time() - start:.0f} s)")
    else:
        sys.exit(f"unknown op {op}")


if __name__ == "__main__":
    main()
