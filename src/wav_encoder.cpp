#include "wav_encoder.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>

namespace {

void write_u16(std::ofstream& out, uint16_t value)
{
    const uint8_t bytes[2] = {
        static_cast<uint8_t>(value & 0xFF),
        static_cast<uint8_t>((value >> 8) & 0xFF)};
    out.write(reinterpret_cast<const char*>(bytes), 2);
}

void write_u32(std::ofstream& out, uint32_t value)
{
    const uint8_t bytes[4] = {
        static_cast<uint8_t>(value & 0xFF),
        static_cast<uint8_t>((value >> 8) & 0xFF),
        static_cast<uint8_t>((value >> 16) & 0xFF),
        static_cast<uint8_t>((value >> 24) & 0xFF)};
    out.write(reinterpret_cast<const char*>(bytes), 4);
}

} // namespace

bool WavEncoder::write(const std::string& path, uint32_t sample_rate,
                       const std::vector<AudioFrame>& frames)
{
    std::ofstream out(path, std::ios::binary);
    if (!out)
    {
        return false;
    }

    const uint32_t data_size = static_cast<uint32_t>(frames.size()) * 4;

    // 44-byte canonical PCM header, 16-bit stereo
    out.write("RIFF", 4);
    write_u32(out, 36 + data_size);
    out.write("WAVE", 4);
    out.write("fmt ", 4);
    write_u32(out, 16);
    write_u16(out, 1); // PCM
    write_u16(out, 2); // stereo
    write_u32(out, sample_rate);
    write_u32(out, sample_rate * 4); // byte rate
    write_u16(out, 4);               // block align
    write_u16(out, 16);              // bits per sample
    out.write("data", 4);
    write_u32(out, data_size);

    // Convert and write in fixed-size chunks to avoid a full interleaved copy
    constexpr size_t chunk_frames = 4096;
    std::array<int16_t, chunk_frames * 2> pcm{};
    for (size_t offset = 0; offset < frames.size(); offset += chunk_frames)
    {
        const size_t count = std::min(chunk_frames, frames.size() - offset);
        for (size_t i = 0; i < count; ++i)
        {
            const AudioFrame& frame = frames[offset + i];
            const float left = std::clamp(frame.left, -1.0f, 1.0f);
            const float right = std::clamp(frame.right, -1.0f, 1.0f);
            pcm[i * 2] = static_cast<int16_t>(std::lroundf(left * 32767.0f));
            pcm[i * 2 + 1] = static_cast<int16_t>(std::lroundf(right * 32767.0f));
        }
        out.write(reinterpret_cast<const char*>(pcm.data()),
                  static_cast<std::streamsize>(count * 4));
        if (!out)
        {
            return false;
        }
    }

    return out.good();
}
