/*!
 * @file det_sound_jak1.cpp
 * goal2c: deterministic sound info for Jak 1, in deterministic mode (see goal2c_jak1.h). From
 * jak-vita (ISC), by Diego and contributors.
 *
 * The game reads *sound-iop-info* (the audio stream position "strpos", the stream id...), which
 * the IOP writes on its vblank. That depends on real time: the renderer's vsync triggers the
 * vblank, and strpos is what the sound card actually played. Cutscenes (ja-play-spooled-anim)
 * advance by strpos, so two runs drift apart once a cutscene plays.
 *
 * In deterministic mode the IOP doesn't copy its info to the EE; this file computes it at the end
 * of each frame from the game's own stream commands (RPC channel 5):
 *   - command 0 (play): strpos starts at 0 that frame and advances 1024/60 a frame (strpos is in
 *     1/1024 s), until the stream's length (VAG header in VAGWAD) or a command 1 (stop). With no
 *     stream: strpos -1 and str-id 1, as the IOP's StopVAG.
 *   - frame: +1 a frame. chinfo (voices playing): 0 (only a debug view reads it).
 * The audio still plays; only what the game sees of it changes.
 */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "common/common_types.h"
#include "common/log/log.h"
#include "common/util/FileUtil.h"

#include "game/common/str_rpc_types.h"
#include "game/kernel/common/kscheme.h"
#include "game/kernel/jak1/kscheme.h"
#include "game/overlord/common/fake_iso.h"
#include "game/overlord/common/srpc.h"
#include "game/overlord/jak1/iso.h"
#include "goal2c_jak1.h"

namespace jak1 {
extern u32 gFreeMem;
extern u32 gMemFreeAtStart;
}  // namespace jak1

namespace goal2c_runtime {
namespace {

struct DetStream {
  bool playing = false;
  u32 id = 1;
  u64 start_frame = 0;
  s64 duration = 0;  // in 1/1024 s; <= 0: unknown length (only a stop command ends it)
};
DetStream g_stream;
u64 g_det_frame = 0;

//! Length (1/1024 s) of the VAG stream of that directory entry, from its header in
//! VAGWAD.<language>. 0 if it can't be read.
s64 vag_duration(jak1::VagDirEntry* vag) {
  char wad[16];
  memcpy(wad, "VAGWAD  ", 8);
  strcpy(&wad[8], gLanguage);
  FileRecord* fr = jak1::isofs ? jak1::isofs->find_in(wad) : nullptr;
  if (!fr) {
    return 0;
  }
  const char* path = get_file_path(fr);
  FILE* f = path ? fopen(path, "rb") : nullptr;
  if (!f) {
    return 0;
  }
  u8 h[20];
  bool ok = fseek(f, (long)vag->offset * 2048, SEEK_SET) == 0 && fread(h, 1, 20, f) == 20 &&
            memcmp(h, "VAGp", 4) == 0;
  fclose(f);
  if (!ok) {
    return 0;
  }
  u32 size = (u32)h[12] << 24 | (u32)h[13] << 16 | (u32)h[14] << 8 | h[15];
  u32 rate = (u32)h[16] << 24 | (u32)h[17] << 16 | (u32)h[18] << 8 | h[19];
  if (rate == 0) {
    return 0;
  }
  // the same formula as the IOP's real clock (iso.cpp, UpdatePlayPos)
  return (s64)(4ULL * 0x1C00ULL * (size / 16) / rate);
}

//! Command name -> VAG directory entry (as RPC_PLAY in stream.cpp)
jak1::VagDirEntry* find_vag(const char* cmd_name) {
  char namebuf[16];
  if (cmd_name[0] == '$') {
    const char* name_part = &cmd_name[1];
    size_t name_len = strnlen(name_part, 47);
    if (name_len < 9) {
      memset(namebuf, ' ', 8);
      memcpy(namebuf, name_part, name_len);
    } else {
      memcpy(namebuf, name_part, 8);
    }
    for (int i = 0; i < 8; i++) {
      if (namebuf[i] >= 0x61 && namebuf[i] < 0x7b) {
        namebuf[i] -= 0x20;
      }
    }
  } else {
    file_util::ISONameFromAnimationName(namebuf, cmd_name);
  }
  namebuf[8] = 0;
  return jak1::FindVAGFile(namebuf);
}

}  // namespace

//! For diagnosis, GOAL2C_REAL_SOUND=1 keeps the IOP's real-time sound info.
bool det_sound_on() {
  static const bool on = deterministic_mode() && !std::getenv("GOAL2C_REAL_SOUND");
  return on;
}

void det_play_rpc(const void* send, int size) {
  if (!det_sound_on()) {
    return;
  }
  constexpr int kMsgSize = 0x40;  // PLAY_MSG_SIZE (stream.cpp)
  static_assert(sizeof(RPC_Play_Cmd_Jak1) == kMsgSize, "RPC_Play_Cmd_Jak1");
  for (int off = 0; off + kMsgSize <= size; off += kMsgSize) {
    RPC_Play_Cmd_Jak1 cmd;
    memcpy(&cmd, (const u8*)send + off, sizeof(cmd));
    cmd.name[47] = 0;
    if (cmd.result == 0) {  // play
      auto* vag = find_vag(cmd.name);
      g_stream.playing = true;
      g_stream.id = cmd.address;
      g_stream.start_frame = g_det_frame;
      g_stream.duration = vag ? vag_duration(vag) : 0;
      lg::debug("[det-sound] stream {} (id {}) {} ms", cmd.name, cmd.address,
                g_stream.duration * 1000 / 1024);
    } else if (cmd.result == 1) {  // stop
      g_stream.playing = false;
      g_stream.id = 1;
    }
  }
}

void det_sound_frame() {
  // (Jak 3: jak1::find_symbol_from_c doesn't know its symbol table)
  if (!det_sound_on() || g_game_version == GameVersion::Jak3) {
    return;
  }
  g_det_frame++;
  auto sym = jak1::find_symbol_from_c("*sound-iop-info*");
  u32 info = sym.offset ? *Ptr<u32>(sym.offset).c() : 0;
  if (!info || info == (u32)s7.offset) {
    return;
  }
  s32 strpos = -1;
  if (g_stream.playing) {
    s64 pos = (s64)((g_det_frame - g_stream.start_frame) * 1024 / 60);
    if (g_stream.duration > 0 && pos >= g_stream.duration) {
      g_stream.playing = false;  // the stream ended
      g_stream.id = 1;
    } else {
      strpos = (s32)pos;
    }
  }
  // sound-iop-info (basic): frame +16, strpos +20, str-id +24, freemem +28, chinfo +32 (48),
  // freemem2 +80 (field offsets; the object's address is its type tag's + 4)
  u8* p = Ptr<u8>(info - 4).c();
  u32 frame = (u32)g_det_frame;
  memcpy(p + 16, &frame, 4);
  memcpy(p + 20, &strpos, 4);
  memcpy(p + 24, &g_stream.id, 4);
  memcpy(p + 28, &jak1::gFreeMem, 4);
  memset(p + 32, 0, 48);
  memcpy(p + 80, &jak1::gMemFreeAtStart, 4);
}

void det_sound_reset() {
  g_stream = DetStream{};
  g_det_frame = 0;
}

}  // namespace goal2c_runtime
