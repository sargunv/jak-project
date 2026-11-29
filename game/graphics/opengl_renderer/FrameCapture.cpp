#include "FrameCapture.h"

#include <algorithm>
#include <cstring>

#include "common/dma/dma_chain_read.h"
#include "common/log/log.h"
#include "common/util/Assert.h"
#include "common/util/FileUtil.h"
#include "common/util/compress.h"

void FrameCapture::serialize(Serializer& ser) {
  u32 magic = kMagic;
  u32 version = kVersion;
  ser.from_ptr(&magic);
  ser.from_ptr(&version);
  if (ser.is_loading() && (magic != kMagic || version != kVersion)) {
    ASSERT_MSG(false, fmt::format("frame capture: bad magic {:x} or version {}", magic, version));
  }
  ser.from_ptr(&game);
  ser.from_ptr(&frame);
  ser.from_ptr(&dma_offset);
  ser.from_ptr(&offset_of_s7);
  ser.from_ptr(&pmode_alp);
  ser.from_string_vector(&loaded_levels);
  ser.from_string_vector(&active_levels);
  ser.from_string_vector(&used_levels);
  u64 count = memory.size();
  ser.from_ptr(&count);
  memory.resize(count);
  for (auto& range : memory) {
    ser.from_ptr(&range.addr);
    ser.from_pod_vector(&range.data);
  }
  vram.serialize(ser);
}

u32 FrameCapture::memory_size() const {
  u32 end = 0;
  for (auto& range : memory) {
    end = std::max(end, range.addr + (u32)range.data.size());
  }
  return end;
}

void FrameCapture::fill_memory(u8* dest) const {
  for (auto& range : memory) {
    memcpy(dest + range.addr, range.data.data(), range.data.size());
  }
}

void FrameCaptureRecorder::add_range(u32 addr, u32 size) {
  if (size) {
    m_ranges.emplace_back(addr, addr + size);
  }
}

void FrameCaptureRecorder::add_dma_chain(const u8* memory, u32 offset) {
  DmaFollower dma(memory, offset);
  while (!dma.ended()) {
    add_range(dma.current_tag_offset(), 16);
    auto transfer = dma.read_and_advance();
    add_range(transfer.data_offset, transfer.size_bytes);
  }
}

void FrameCaptureRecorder::add_goal_string(const u8* memory, u32 ptr) {
  if (!ptr) {
    return;
  }
  // a GOAL string: the allocated length, then the characters, ended with a 0
  u32 len = 0;
  while (len < 4096 && memory[ptr + 4 + len]) {
    len++;
  }
  add_range(ptr, 4 + len + 1);
}

void FrameCaptureRecorder::add_texture_page(const u8* memory, u32 page, u32 s7) {
  GoalTexturePage tpage;
  memcpy(&tpage, memory + page, sizeof(tpage));
  add_range(page, sizeof(GoalTexturePage) + 4 * std::max(0, tpage.length));
  add_goal_string(memory, tpage.name_ptr);
  for (int i = 0; i < tpage.length; i++) {
    u32 ptr;
    memcpy(&ptr, memory + page + sizeof(GoalTexturePage) + 4 * i, 4);
    if (ptr == s7) {
      continue;
    }
    add_range(ptr, sizeof(GoalTexture));
    GoalTexture tex;
    memcpy(&tex, memory + ptr, sizeof(tex));
    add_goal_string(memory, tex.name_ptr);
  }
}

std::vector<FrameCapture::MemoryRange> FrameCaptureRecorder::copy_ranges(const u8* memory) const {
  auto ranges = m_ranges;
  std::sort(ranges.begin(), ranges.end());
  std::vector<std::pair<u32, u32>> merged;
  for (auto& r : ranges) {
    // join ranges that touch or are close, so the capture doesn't hold many tiny pieces
    if (!merged.empty() && r.first <= merged.back().second + 64) {
      merged.back().second = std::max(merged.back().second, r.second);
    } else {
      merged.push_back(r);
    }
  }
  std::vector<FrameCapture::MemoryRange> result;
  for (auto& r : merged) {
    auto& out = result.emplace_back();
    out.addr = r.first;
    out.data.assign(memory + r.first, memory + r.second);
  }
  return result;
}

bool write_frame_capture(const std::string& path, FrameCapture& capture) {
  Serializer ser;
  capture.serialize(ser);
  auto [data, size] = ser.get_save_result();
  auto compressed = compression::compress_zstd(data, size);
  file_util::write_binary_file(path, compressed.data(), compressed.size());
  return true;
}

bool read_frame_capture(const std::string& path, FrameCapture* capture) {
  auto data = file_util::read_binary_file(path);
  if (data.empty()) {
    return false;
  }
  auto decompressed = compression::decompress_zstd(data.data(), data.size());
  Serializer ser(decompressed.data(), decompressed.size());
  capture->serialize(ser);
  return true;
}
