
#include "wav_decoder.hpp"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>

namespace {

// Converts one little-endian sample to a normalized float in [-1, 1).
float read_sample(const std::vector<uint8_t> &bytes, size_t offset,
                  uint16_t bits_per_sample, bool is_float) {
  if (bits_per_sample == 16) {
    return static_cast<float>(static_cast<int16_t>(
               WavDecoder::read_u16(bytes, offset))) /
           32768.0f;
  }

  if (bits_per_sample == 24) {
    uint32_t value = static_cast<uint32_t>(bytes[offset]) |
                     static_cast<uint32_t>(bytes[offset + 1]) << 8 |
                     static_cast<uint32_t>(bytes[offset + 2]) << 16;

    // Sign-extend the 24-bit two's complement value.
    if (value & 0x800000u) {
      value |= 0xFF000000u;
    }

    return static_cast<float>(static_cast<int32_t>(value)) / 8388608.0f;
  }

  const uint32_t raw = WavDecoder::read_u32(bytes, offset);

  if (is_float) {
    float sample = 0.0f;
    std::memcpy(&sample, &raw, sizeof(sample));
    return sample;
  }

  return static_cast<float>(static_cast<int32_t>(raw)) / 2147483648.0f;
}

} // namespace

bool WavDecoder::load(const std::string &path, WavData &output) {
  output = {};

  std::ifstream file(path, std::ios::binary);

  if (!file) {
    std::cerr << "Could not open WAV file: " << path << '\n';
    return false;
  }

  std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)),
                             std::istreambuf_iterator<char>());

  if (bytes.size() < 12 || !chunk_is(bytes, 0, "RIFF") ||
      !chunk_is(bytes, 8, "WAVE")) {
    std::cerr << "Invalid RIFF/WAVE file.\n";
    return false;
  }

  bool found_fmt = false;
  bool found_data = false;

  uint16_t format_type = 0;
  uint16_t channels = 0;
  uint16_t bits_per_sample = 0;
  uint16_t block_align = 0;
  uint32_t sample_rate = 0;

  size_t data_offset = 0;
  size_t data_size = 0;

  size_t offset = 12;

  while (offset + 8 <= bytes.size()) {
    const uint32_t chunk_size = read_u32(bytes, offset + 4);
    const size_t chunk_data = offset + 8;

    if (chunk_size > bytes.size() - chunk_data) {
      std::cerr << "Invalid WAV chunk size.\n";
      return false;
    }

    if (chunk_is(bytes, offset, "fmt ")) {
      if (chunk_size < 16) {
        std::cerr << "Invalid WAV format chunk.\n";
        return false;
      }

      format_type = read_u16(bytes, chunk_data);
      channels = read_u16(bytes, chunk_data + 2);
      sample_rate = read_u32(bytes, chunk_data + 4);
      block_align = read_u16(bytes, chunk_data + 12);
      bits_per_sample = read_u16(bytes, chunk_data + 14);

      // WAVE_FORMAT_EXTENSIBLE stores the actual format code
      // in the first field of the SubFormat GUID.
      if (format_type == 0xFFFE && chunk_size >= 40) {
        format_type = read_u16(bytes, chunk_data + 24);
      }

      found_fmt = true;
    } else if (chunk_is(bytes, offset, "data")) {
      data_offset = chunk_data;
      data_size = chunk_size;
      found_data = true;
    }

    const size_t padded_size =
        static_cast<size_t>(chunk_size) + (chunk_size % 2);

    if (padded_size > bytes.size() - chunk_data) {
      break;
    }

    offset = chunk_data + padded_size;
  }

  if (!found_fmt || !found_data) {
    std::cerr << "WAV file is missing fmt or data chunk.\n";
    return false;
  }

  if (format_type != 1 && format_type != 3) {
    std::cerr << "Only uncompressed PCM WAV is supported.\n";
    return false;
  }

  const bool is_float = format_type == 3;

  if (channels != 1 && channels != 2) {
    std::cerr << "Only mono and stereo WAV files are supported.\n";
    return false;
  }

  if (bits_per_sample != 16 && bits_per_sample != 24 &&
      bits_per_sample != 32) {
    std::cerr << "Only 16, 24 or 32-bit WAV files are supported.\n";
    return false;
  }

  const size_t bytes_per_sample = bits_per_sample / 8;

  if (sample_rate == 0 ||
      block_align != channels * bytes_per_sample) {
    std::cerr << "Invalid WAV sample rate or block alignment.\n";
    return false;
  }

  if (data_size % block_align != 0) {
    std::cerr << "WAV data contains an incomplete audio frame.\n";
    return false;
  }

  const size_t frame_count = data_size / block_align;

  output.sample_rate = sample_rate;
  output.channels = channels;
  output.frames.reserve(frame_count);

  for (size_t i = 0; i < frame_count; ++i) {
    const size_t sample_offset = data_offset + i * block_align;

    AudioFrame frame;
    frame.left = read_sample(bytes, sample_offset, bits_per_sample, is_float);

    if (channels == 2) {
      frame.right = read_sample(bytes, sample_offset + bytes_per_sample,
                                bits_per_sample, is_float);
    } else {
      frame.right = frame.left;
    }

    output.frames.push_back(frame);
  }

  return true;
}
