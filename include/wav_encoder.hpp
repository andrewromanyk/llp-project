#pragma once

#include "events.hpp"

#include <cstdint>
#include <string>
#include <vector>

// Writes decoded PCM frames as an uncompressed 16-bit stereo WAV file.
class WavEncoder {
public:
    static bool write(const std::string& path, uint32_t sample_rate,
                      const std::vector<AudioFrame>& frames);
};
