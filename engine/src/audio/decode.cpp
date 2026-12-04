// Whole-file audio decoding through miniaudio.
#include "audio/decode.h"

#include <miniaudio.h>

namespace gamic {

bool decode_audio_file(const std::string& path, DecodedAudio& out, std::string* error)
{
    ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 0, 0); // the file's channels and rate
    ma_decoder decoder;
    if (ma_decoder_init_file(path.c_str(), &config, &decoder) != MA_SUCCESS)
    {
        if (error)
        {
            *error = "cannot decode \"" + path + "\" (missing, or not WAV/MP3/FLAC)";
        }
        return false;
    }
    out = {};
    out.channels = decoder.outputChannels;
    out.sample_rate = decoder.outputSampleRate;
    constexpr ma_uint64 kChunkFrames = 65536;
    std::vector<float> chunk(kChunkFrames * out.channels);
    for (;;)
    {
        ma_uint64 read = 0;
        const ma_result result = ma_decoder_read_pcm_frames(&decoder, chunk.data(), kChunkFrames, &read);
        out.samples.insert(out.samples.end(), chunk.begin(),
                           chunk.begin() + static_cast<long>(read * out.channels));
        out.frames += read;
        if (result != MA_SUCCESS || read < kChunkFrames)
        {
            break;
        }
    }
    ma_decoder_uninit(&decoder);
    if (out.frames == 0)
    {
        if (error)
        {
            *error = "\"" + path + "\" decoded to 0 samples";
        }
        return false;
    }
    return true;
}

} // namespace gamic
