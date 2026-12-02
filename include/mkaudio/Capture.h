#pragma once

// Microphone capture for voice chat: mono floats at 48 kHz in a ring buffer the game reads once per frame. A device is not needed for tests:
// CaptureDesc::noDevice makes inject() the microphone (a file as a fake microphone). Nothing is captured until open() is called, and
// close() stops the device: the game opens it only when the player turned voice on.
#include "mkaudio/Mixer.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace mkaudio {

struct CaptureDesc {
    bool noDevice = false;
    std::string device;                                            // input device name from Capture::devices(); empty = the default one
    std::function<void(LogLevel level, const std::string&)> log;  // writes nothing if absent
};

class Capture {
public:
    static constexpr uint32_t kSampleRate = 48000;

    Capture();
    ~Capture();
    Capture(const Capture&) = delete;
    Capture& operator=(const Capture&) = delete;

    // Names of the input devices (the settings screen's list). Empty when there is none or no audio system
    static std::vector<std::string> devices();

    bool open(const CaptureDesc& desc = {});  // false if no device could be started (the reason is logged)
    void close();
    bool ready() const;
    // Copies up to maxFrames captured frames into out (oldest first) and returns how many. A full ring drops the oldest audio
    uint32_t read(float* out, uint32_t maxFrames);
    uint32_t available() const;
    // noDevice only: puts frames into the ring as if the microphone had delivered them
    void inject(const float* pcm, uint32_t frames);

private:
    struct Impl;
    Impl* m = nullptr;
};

} // namespace mkaudio
