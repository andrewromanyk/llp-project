
#include "wav_decoder.hpp"

#include <cstdint>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>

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

  if (format_type != 1) {
    std::cerr << "Only uncompressed PCM WAV is supported.\n";
    return false;
  }

  if (channels != 1 && channels != 2) {
    std::cerr << "Only mono and stereo WAV files are supported.\n";
    return false;
  }

  if (bits_per_sample != 16) {
    std::cerr << "Only 16-bit WAV files are supported.\n";
    return false;
  }

  if (sample_rate == 0 || block_align != channels * 2) {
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

    const int16_t left_sample =
        static_cast<int16_t>(read_u16(bytes, sample_offset));

    int16_t right_sample = left_sample;

    if (channels == 2) {
      right_sample = static_cast<int16_t>(read_u16(bytes, sample_offset + 2));
    }

    AudioFrame frame;
    frame.left = static_cast<float>(left_sample) / 32768.0f;
    frame.right = static_cast<float>(right_sample) / 32768.0f;

    output.frames.push_back(frame);
  }

  return true;
}
