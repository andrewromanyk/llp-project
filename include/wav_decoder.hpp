
#pragma once

#include "events.hpp"

#include <cstdint>
#include <string>
#include <vector>

struct WavData {
  uint32_t sample_rate = 0;
  uint16_t channels = 0;
  std::vector<AudioFrame> frames;
};

class WavDecoder {
public:
  static bool load(const std::string &path, WavData &output);
  static uint16_t read_u16(const std::vector<uint8_t> &bytes, size_t offset) {
    uint16_t result = 0;

    for (size_t i = 0; i < 2; ++i) {
      result |= static_cast<uint16_t>(bytes[offset + i]) << (i * 8);
    }

    return result;
  }

  static uint32_t read_u32(const std::vector<uint8_t> &bytes, size_t offset) {
    uint32_t result = 0;

    for (size_t i = 0; i < 4; ++i) {
      result |= static_cast<uint32_t>(bytes[offset + i]) << (i * 8);
    }

    return result;
  }

  static bool chunk_is(const std::vector<uint8_t> &bytes, size_t offset,
                       const char *name) {
    return bytes[offset] == static_cast<uint8_t>(name[0]) &&
           bytes[offset + 1] == static_cast<uint8_t>(name[1]) &&
           bytes[offset + 2] == static_cast<uint8_t>(name[2]) &&
           bytes[offset + 3] == static_cast<uint8_t>(name[3]);
  }
};
