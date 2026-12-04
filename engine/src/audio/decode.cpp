#include "audio/decode.h"

#include <miniaudio.h>

namespace gamic {

bool decode_audio_file(const std::string& path, DecodedAudio& out, std::string* error)
{
    ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, 0, 0); // native channels + rate
    ma_decoder dec;
    if (ma_decoder_init_file(path.c_str(), &cfg, &dec) != MA_SUCCESS)
    {
        if (error)
        {
            *error = "cannot decode \"" + path + "\" (missing, or not WAV/MP3/FLAC)";
        }
        return false;
    }
    out = {};
    out.channels = dec.outputChannels;
    out.sample_rate = dec.outputSampleRate;
    constexpr ma_uint64 kChunk = 65536;
    std::vector<float> chunk(kChunk * out.channels);
    for (;;)
    {
        ma_uint64 got = 0;
        ma_result r = ma_decoder_read_pcm_frames(&dec, chunk.data(), kChunk, &got);
        out.samples.insert(out.samples.end(), chunk.begin(),
                           chunk.begin() + static_cast<long>(got * out.channels));
        out.frames += got;
        if (r != MA_SUCCESS || got < kChunk)
        {
            break;
        }
    }
    ma_decoder_uninit(&dec);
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
