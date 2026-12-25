#pragma once

// Ogg Vorbis out of memory. miniaudio's own way to read a stream of it doesn't know its length and seeks by decoding all from the start; with all bytes there
// stb_vorbis knows the length exactly and jumps
#include "mkaudio/Decoders.h"

#include "MiniaudioConfig.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace mkaudio {

// Its user data: finds the bytes of a file that a decoder has open, if they are in memory anyway. Null: it reads them. Called on any thread
struct DecoderFiles {
    std::function<std::shared_ptr<const std::vector<uint8_t>>(const ma_decoder&)> bytes;
};
extern ma_decoding_backend_vtable g_vorbisDecoder; // for ma_decoder_config::ppCustomBackendVTables. It leaves what isn't a whole Ogg Vorbis to others

// The program's own (Desc::decoders) for a decoder outside of the mixer
inline void useDecoders(ma_decoder_config& config, const Decoders* decoders) {
    if (!decoders) return;
    config.ppCustomBackendVTables = static_cast<ma_decoding_backend_vtable**>(decoders->backends);
    config.customBackendCount = decoders->count;
}

} // namespace mkaudio
