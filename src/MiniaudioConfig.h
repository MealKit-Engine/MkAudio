#pragma once

// miniaudio configuration (included only inside mkaudio. Named so it doesn't collide with miniaudio.h). The implementation is the single MiniaudioImpl.cpp.
// Decoders: WAV (sound effects, decoded into memory) and Ogg Vorbis (music streaming, stb_vorbis). MP3/FLAC/encoding/generators are excluded.
// One device backend per platform (Windows WASAPI, macOS Core Audio, browser Web Audio, Android AAudio with OpenSL ES for
// Android 8.0, Linux PulseAudio/ALSA).
#define MA_NO_FLAC
#define MA_NO_MP3
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_ENABLE_ONLY_SPECIFIC_BACKENDS
#if defined(_WIN32)
#define MA_ENABLE_WASAPI
#elif defined(__EMSCRIPTEN__)
#define MA_ENABLE_WEBAUDIO // browser: Web Audio (starts after the first click or key press on the page)
#elif defined(__APPLE__)
#define MA_ENABLE_COREAUDIO
#elif defined(__ANDROID__)
#define MA_ENABLE_AAUDIO
#define MA_ENABLE_OPENSL
#else
#define MA_ENABLE_PULSEAUDIO
#define MA_ENABLE_ALSA
#endif

#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"
#include "miniaudio.h"
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

namespace mkaudio {

// iOS: one audio session for the whole program. miniaudio would make it a recording one (and end it when any context goes), which takes
// Bluetooth headphones down to call quality: only the microphone does that, and nobody ends the session
inline ma_context_config contextConfig([[maybe_unused]] bool microphone) {
    ma_context_config config = ma_context_config_init();
#if defined(__APPLE__) && TARGET_OS_IPHONE
    if (!microphone) config.coreaudio.sessionCategory = ma_ios_session_category_none; // as the program set it
    else config.coreaudio.sessionCategoryOptions = ma_ios_session_category_option_allow_bluetooth_a2dp;
    config.coreaudio.noAudioSessionDeactivate = MA_TRUE;
#endif
    return config;
}

} // namespace mkaudio
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
