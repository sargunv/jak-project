#pragma once

#include <cstdlib>

#include "common/common_types.h"

u32 crc32(const u8* data, size_t size);

#include <cstring>

#ifdef __aarch64__
#include <arm_acle.h>
// Computes CRC32C
inline u32 crc32(const u8* data, size_t size) {
  u32 result = 0xffffffff;
  while (size >= 4) {
    result = __crc32cw(result, *reinterpret_cast<const u32*>(data));
    data += 4;
    size -= 4;
  }
  while (size) {
    result = __crc32cb(result, *data);
    data++;
    size--;
  }
  return ~result;
}
#elif defined(__vita__)
// ARMv7 has no CRC32 instructions: CRC32C (Castagnoli, reflected 0x82f63b78) a byte at a time,
// with the same results as the instructions above
inline u32 crc32(const u8* data, size_t size) {
  static const auto table = [] {
    struct Table {
      u32 v[256];
    } t{};
    for (u32 i = 0; i < 256; i++) {
      u32 c = i;
      for (int k = 0; k < 8; k++) {
        c = (c & 1) ? (c >> 1) ^ 0x82f63b78u : c >> 1;
      }
      t.v[i] = c;
    }
    return t;
  }();
  u32 result = 0xffffffff;
  for (size_t i = 0; i < size; i++) {
    result = table.v[(result ^ data[i]) & 0xff] ^ (result >> 8);
  }
  return ~result;
}
#else
#include <immintrin.h>
// Computes CRC32C
inline u32 crc32(const u8* data, size_t size) {
  u32 result = 0xffffffff;
  while (size >= 4) {
    u32 x;
    memcpy(&x, data, 4);
    data += 4;
    size -= 4;
    result = _mm_crc32_u32(result, x);
  }
  while (size) {
    result = _mm_crc32_u8(result, *data);
    data++;
    size--;
  }
  return ~result;
}
#endif