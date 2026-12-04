// Whole-file audio decoding (WAV/MP3/FLAC via miniaudio) to interleaved float. No device needed.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace gamic {

struct DecodedAudio
{
    std::vector<float> samples; // interleaved
    uint64_t frames = 0;
    uint32_t channels = 0;
    uint32_t sample_rate = 0;
};

bool decode_audio_file(const std::string& path, DecodedAudio& out, std::string* error);

} // namespace gamic
