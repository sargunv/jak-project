#!/usr/bin/env bash
# Installs a VPK in Vita3K, runs it without a human and collects what it left behind.
#
#   vita3k-run.sh <vpk> [--out DIR] [--timeout SECONDS] [--log UX0_PATH]...
#                       [--screenshot-at SECONDS]... [--screenshot-frames N,N...]
#                       [--screenshot-when UX0_PATH:TEXT] [--screenshot-trigger FILE]
#                       [--config 'key: value']...
#
# Vita3K runs with its SDL frontend, which quits when the app exits. If the app is still running
# after --timeout seconds (default 60), Vita3K is stopped. Then DIR (default
# out/vita/run/<title id>) holds:
#   vita3k.log           Vita3K's log, which includes what the app printed to stdout
#   errors.txt           its error and critical lines
#   <name>               each --log file, copied from the emulated memory card (ux0:data/...)
#   screenshot-*.png     the window, --screenshot-at seconds after Vita3K started, or at the
#                        --screenshot-frames'th frames Vita3K presented (not the app's frames)
#                        or once the app's file UX0_PATH holds TEXT (--screenshot-when, e.g.
#                        ux0:data/opengoal/replay.log:"frame drawn"), which needs no guess at
#                        how long the app takes to start, or each time a script creates FILE
#                        (--screenshot-trigger; the file is deleted once the shot is taken)
#   screenshot.png       the last of those
#
# Screenshots come from a Vulkan layer (vita/tools/vk-screenshot) that Vita3K loads through the
# Vulkan loader, so they need no screen recording permission and work with the window hidden.
#
# Vita3K keeps its state in $VITA3K_HOME/home (through CFFIXED_USER_HOME, which macOS honors for
# the home folder), so it never touches a Vita3K you use yourself. The memory card is
# $VITA3K_HOME/home/Library/Application Support/Vita3K/Vita3K/fs/ux0. OG_VITA3K_STATE names another
# folder instead, for two runs at once (the game runtime uses $VITA3K_HOME/home-runtime).
# OG_VITA3K_LLDB=1 runs Vita3K under lldb, for a backtrace of a crash in Vita3K (stdout.txt).
#
# Exits 0 when the app exited with code 0 by itself, wrote every --log file and every screenshot
# asked for while it ran was saved.
set -euo pipefail

: "${VITA3K_HOME:?set VITA3K_HOME (mise sets it)}"
exe="$VITA3K_HOME/Vita3K.app/Contents/MacOS/Vita3K"
vk="$VITA3K_HOME/vulkan"
[[ -x $exe && -f $vk/libVkLayer_opengoal_screenshot.dylib ]] || {
  echo "error: Vita3K isn't set up in $VITA3K_HOME; run mise run vita:setup" >&2
  exit 1
}

vpk=
out=
timeout=60
logs=()
shots_at=()
configs=()
shot_frames=
shot_when=
shot_trigger=
while (($#)); do
  case $1 in
    --out) out=$2; shift 2 ;;
    --timeout) timeout=$2; shift 2 ;;
    --log) logs+=("$2"); shift 2 ;;
    --screenshot-at) shots_at+=("$2"); shift 2 ;;
    --screenshot-frames) shot_frames=$2; shift 2 ;;
    --screenshot-when) shot_when=$2; shift 2 ;;
    --screenshot-trigger) shot_trigger=$2; shift 2 ;;
    --config) configs+=("$2"); shift 2 ;;
    -*) echo "error: unknown option $1" >&2; exit 2 ;;
    *) vpk=$1; shift ;;
  esac
done
[[ -f $vpk ]] || { echo "error: no VPK at '$vpk'" >&2; exit 2; }
vpk=$(cd "$(dirname "$vpk")" && pwd)/$(basename "$vpk")

title=$(unzip -p "$vpk" sce_sys/param.sfo | LC_ALL=C strings | grep -E -m1 '^[A-Z]{4}[0-9]{5}$') || {
  echo "error: no title ID in $vpk's param.sfo" >&2
  exit 1
}
out=${out:-out/vita/run/$title}
mkdir -p "$out"
out=$(cd "$out" && pwd)
rm -f "$out"/*

# OG_VITA3K_STATE: another state folder, so runs of different apps at once don't share
# Vita3K's log and memory card
home="${OG_VITA3K_STATE:-$VITA3K_HOME/home}"
base="$home/Library/Application Support/Vita3K/Vita3K"
fs="$base/fs"
mkdir -p "$base"

# ux0:data/x -> $fs/ux0/data/x
host_path() {
  local p=$1
  echo "$fs/${p%%:*}/${p#*:}"
}

# Vita3K fills in every key left out, then rewrites the file. These are the ones that matter here.
{
  printf '%s\n' --- "discord-rich-presence: false" "check-for-updates-mode: 0" "log-level: 2"
  # --config: more keys, such as 'texture-cache: false'
  for c in ${configs[@]+"${configs[@]}"}; do
    printf '%s\n' "$c"
  done
  echo ...
} >"$base/config.yml"

# A fresh install and no files left from the last run.
rm -rf "$fs/ux0/app/$title"
for p in ${logs[@]+"${logs[@]}"}; do
  rm -f "$(host_path "$p")"
done
rm -f "$base/vita3k.log"

# OG_VITA3K_LLDB=1: Vita3K runs under lldb, which prints every thread's backtrace in stdout.txt
# when Vita3K crashes. Vita3K handles its own memory faults (guest memory, write tracking), so lldb
# lets them through; it stops on the SIGTRAP Vita3K raises for a fault it can't handle.
lldb_run() {
  local exe=$1
  shift
  # (DYLD_ variables don't reach lldb, a protected binary, so it sets them for Vita3K)
  lldb --batch \
    -o "settings set platform.plugin.darwin.ignored-exceptions EXC_BAD_ACCESS" \
    -o "settings set target.env-vars DYLD_FALLBACK_LIBRARY_PATH=$vk:/usr/lib" \
    -o "process handle SIGSEGV SIGBUS -p true -s false -n false" \
    -o run -o "bt all" -o "kill" -k "bt all" -k quit -- "$exe" "$@"
}

shots=$(mktemp -d)
trigger="$shots/trigger"
# --screenshot-trigger: the script that creates the file is the layer's trigger
[[ -n $shot_trigger ]] && trigger=$shot_trigger && rm -f "$trigger"
echo "Running $title ($vpk) in Vita3K, for at most ${timeout}s"
# SDL and Vita3K both load "libvulkan", which they find in $vk ahead of Vita3K's own MoltenVK.
CFFIXED_USER_HOME="$home" \
  SDL_VULKAN_LIBRARY="$vk/libvulkan.1.dylib" \
  DYLD_FALLBACK_LIBRARY_PATH="$vk:/usr/lib" \
  VK_DRIVER_FILES="$vk/MoltenVK_icd.json" \
  VK_LAYER_PATH="$vk" \
  VK_INSTANCE_LAYERS=VK_LAYER_OPENGOAL_screenshot \
  OG_VK_SCREENSHOT_DIR="$shots" \
  OG_VK_SCREENSHOT_TRIGGER="$trigger" \
  OG_VK_SCREENSHOT_FRAMES="$shot_frames" \
  ${OG_VITA3K_LLDB:+lldb_run} "$exe" --frontend sdl "$vpk" >"$out/stdout.txt" 2>&1 &
pid=$!
start=$SECONDS
timed_out=0
# SIGTERM (a script that's done early): stop this run's Vita3K and collect its results as on a
# timeout. Scripts used to pkill every Vita3K of their VPK, which also stopped other runs of the
# same VPK, with nothing in their logs but "Shutting down game".
stop_asked=0
trap 'stop_asked=1' TERM
pending=(${shots_at[@]+"${shots_at[@]}"})
fired=0
while kill -0 $pid 2>/dev/null; do
  elapsed=$((SECONDS - start))
  if ((elapsed >= timeout)); then
    timed_out=1
    break
  fi
  ((stop_asked)) && break
  # --screenshot-when: due once the app's file holds the text
  if [[ -n $shot_when ]]; then
    when_file=$(host_path "${shot_when%%:*}:$(cut -d: -f2 <<<"$shot_when")")
    if [[ -f $when_file ]] && grep -qF -- "${shot_when#*:*:}" "$when_file"; then
      pending=(0 ${pending[@]+"${pending[@]}"})
      shot_when=
    fi
  fi
  # Ask the layer for a screenshot when one is due and the last one was taken.
  if ((${#pending[@]})) && ((elapsed >= pending[0])) && [[ ! -e $trigger ]]; then
    touch "$trigger"
    fired=$((fired + 1))
    pending=(${pending[@]+"${pending[@]:1}"})
  fi
  sleep 0.1
done
if ((timed_out || stop_asked)); then
  ((timed_out)) && echo "Still running after ${timeout}s, stopping Vita3K"
  kill -TERM $pid 2>/dev/null || true
  for _ in 1 2 3 4 5 6 7 8 9 10; do
    kill -0 $pid 2>/dev/null || break
    sleep 0.5
  done
  kill -KILL $pid 2>/dev/null || true
fi
wait $pid 2>/dev/null || true

[[ -f "$base/vita3k.log" ]] && cp "$base/vita3k.log" "$out/vita3k.log"
grep -E '\|(E|C)\|' "$out/vita3k.log" >"$out/errors.txt" 2>/dev/null || true

status=0
for p in ${logs[@]+"${logs[@]}"}; do
  src=$(host_path "$p")
  if [[ -s $src ]]; then
    cp "$src" "$out/$(basename "$p")"
    echo "=== $p"
    cat "$src"
  else
    echo "FAIL: the app didn't write $p"
    status=1
  fi
done

saved=0
for bmp in $(ls "$shots"/screenshot-*.bmp 2>/dev/null | sort -t- -k2 -n); do
  png="$out/$(basename "${bmp%.bmp}").png"
  sips -s format png "$bmp" --out "$png" >/dev/null
  cp "$png" "$out/screenshot.png"
  saved=$((saved + 1))
done
rm -rf "$shots"
# Screenshots due after the app exited don't count.
wanted=$fired
[[ -n $shot_frames ]] && wanted=$((wanted + $(tr ',' '\n' <<<"$shot_frames" | grep -c .)))
if ((wanted)); then
  echo "Screenshots: $saved of $wanted saved${saved:+, the last as $out/screenshot.png}"
  ((saved == wanted)) || { [[ -n $shot_trigger ]] && ((saved >= wanted)); } || status=1
fi

exit_line=$(grep -m1 'The app exited with code' "$out/vita3k.log" 2>/dev/null || true)
echo "Vita3K: ${exit_line:-no exit recorded}"
echo "Vita3K errors: $(wc -l <"$out/errors.txt" | tr -d ' ') lines in $out/errors.txt"
if ((timed_out)); then
  echo "FAIL: timed out"
  status=1
elif [[ $exit_line != *"with code 0"* ]]; then
  echo "FAIL: the app didn't exit with code 0"
  status=1
fi
echo "Results in $out"
exit $status
