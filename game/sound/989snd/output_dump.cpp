#include "output_dump.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <vector>

#include "common/log/log.h"

#include "fmt/format.h"

namespace snd {
namespace {

constexpr int kRate = 48000;

struct Dump {
  std::string wav_path;
  std::string events_path;
  u64 max_samples = 0;
  u64 samples = 0;
  FILE* wav = nullptr;
  FILE* events = nullptr;
  std::vector<s16Output> pending;
  std::map<const void*, int> banks;
  int bank_loads = 0;
  bool done = false;
};

Dump* g_dump = nullptr;

void put_u32(u8* p, u32 v) {
  memcpy(p, &v, 4);
}

void put_u16(u8* p, u16 v) {
  memcpy(p, &v, 2);
}

//! The header for `samples` stereo frames. Rewritten at each flush, so a run that's killed still
//! leaves a WAV that says how long it is.
void write_header(FILE* f, u64 samples) {
  u8 h[44];
  const u32 data_bytes = (u32)(samples * 4);
  memcpy(h, "RIFF", 4);
  put_u32(h + 4, 36 + data_bytes);
  memcpy(h + 8, "WAVEfmt ", 8);
  put_u32(h + 16, 16);
  put_u16(h + 20, 1);  // PCM
  put_u16(h + 22, 2);  // stereo
  put_u32(h + 24, kRate);
  put_u32(h + 28, kRate * 4);
  put_u16(h + 32, 4);
  put_u16(h + 34, 16);
  memcpy(h + 36, "data", 4);
  put_u32(h + 40, data_bytes);
  fseek(f, 0, SEEK_SET);
  fwrite(h, 1, sizeof(h), f);
  fseek(f, 0, SEEK_END);
}

void flush(Dump* d) {
  if (!d->wav || d->pending.empty()) {
    return;
  }
  fwrite(d->pending.data(), sizeof(s16Output), d->pending.size(), d->wav);
  d->pending.clear();
  write_header(d->wav, d->samples);
  fflush(d->wav);
  if (d->events) {
    fflush(d->events);
  }
}

void finish(Dump* d) {
  flush(d);
  if (d->wav) {
    fclose(d->wav);
    d->wav = nullptr;
  }
  if (d->events) {
    fclose(d->events);
    d->events = nullptr;
  }
  d->done = true;
  lg::info("audio dump: {} s in {}", d->samples / kRate, d->wav_path);
}

}  // namespace

void set_output_dump(const std::string& wav_path, int max_seconds) {
  if (wav_path.empty()) {
    return;
  }
  auto* d = new Dump();
  d->wav_path = wav_path;
  auto stem = wav_path;
  if (stem.size() > 4 && stem.compare(stem.size() - 4, 4, ".wav") == 0) {
    stem.resize(stem.size() - 4);
  }
  d->events_path = stem + ".events.txt";
  d->max_samples = max_seconds > 0 ? (u64)max_seconds * kRate : 0;
  d->wav = fopen(wav_path.c_str(), "wb");
  if (!d->wav) {
    lg::error("audio dump: can't write {}", wav_path);
    delete d;
    return;
  }
  write_header(d->wav, 0);
  d->events = fopen(d->events_path.c_str(), "wb");
  d->pending.reserve(kRate);
  g_dump = d;
  lg::info("audio dump: mixer output to {} ({} s at most), sounds to {}", wav_path, max_seconds,
           d->events_path);
}

bool output_dump_enabled() {
  return g_dump && !g_dump->done;
}

void output_dump_samples(const s16Output* samples, int count) {
  Dump* d = g_dump;
  if (!d || d->done) {
    return;
  }
  for (int i = 0; i < count; i++) {
    d->pending.push_back(samples[i]);
    d->samples++;
    if (d->max_samples && d->samples >= d->max_samples) {
      finish(d);
      return;
    }
  }
  if (d->pending.size() >= kRate) {  // about once a second
    flush(d);
  }
}

void output_dump_event(const std::string& what) {
  Dump* d = g_dump;
  if (!d || d->done || !d->events) {
    return;
  }
  fprintf(d->events, "%.3f %s\n", (double)d->samples / kRate, what.c_str());
}

void output_dump_bank_loaded(const void* bank, size_t bytes) {
  Dump* d = g_dump;
  if (!d || d->done) {
    return;
  }
  d->banks[bank] = d->bank_loads++;
  output_dump_event(fmt::format("load {} {}", output_dump_bank(bank), bytes));
}

std::string output_dump_bank(const void* bank) {
  Dump* d = g_dump;
  if (!d) {
    return "b?";
  }
  auto it = d->banks.find(bank);
  return it == d->banks.end() ? "b?" : fmt::format("b{}", it->second);
}

}  // namespace snd
