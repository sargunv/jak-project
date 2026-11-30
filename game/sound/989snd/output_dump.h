#pragma once

/*!
 * @file output_dump.h
 * A tap on the sound mixer's output, off unless --audio-dump turns it on: what the mixer makes goes
 * to a WAV file (48 kHz, 16-bit stereo), and each sound it starts to a text file next to it, so two
 * platforms' audio at the same place in the game can be compared (docs/vita/README.md, "Audio").
 * The WAV is what the mixer made, not what the device played: an underrun doesn't show in it.
 */

#include <string>

#include "common/common_types.h"

#include "game/sound/common/sound_types.h"

namespace snd {

//! Start dumping: <wav_path>, and <wav_path minus .wav>.events.txt. Stops after max_seconds of
//! audio (0: no limit). Call before the sound system starts.
void set_output_dump(const std::string& wav_path, int max_seconds);

//! Whether a dump is on (so callers skip work otherwise).
bool output_dump_enabled();

//! The mixer made these samples (called with the mixer's lock held).
void output_dump_samples(const s16Output* samples, int count);

//! Something happened at the current sample, such as a sound starting.
void output_dump_event(const std::string& what);

//! A bank was loaded: from now on it's "b<n>", n counting loads from 0 (Jak 1's banks have no
//! names). Logs "load b<n> <bytes>".
void output_dump_bank_loaded(const void* bank, size_t bytes);

//! "b<n>" for a loaded bank, "b?" for one loaded before the dump started.
std::string output_dump_bank(const void* bank);

}  // namespace snd
