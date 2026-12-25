#pragma once

#include <cstdint>

namespace mkaudio {

// More kinds of clip files than WAV and Ogg Vorbis, for Desc::decoders. Whoever makes one is compiled with the same miniaudio.h: see Opus.h
struct Decoders {
    void* backends = nullptr; // an array of ma_decoding_backend_vtable*, as ma_decoder_config takes it. It lives as long as the program
    uint32_t count = 0;
};

} // namespace mkaudio
