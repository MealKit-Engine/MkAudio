#include "mkaudio/Capture.h"

#include "MiniaudioConfig.h"
#include "miniaudio.h"

#include <algorithm>
#include <atomic>
#include <cstring>

namespace mkaudio {

namespace {
constexpr uint32_t kRing = 1u << 16; // 65536 frames, about 1.4 s
}

struct Capture::Impl {
    ma_context context;
    ma_device device;
    bool contextOk = false;
    bool deviceOk = false;
    bool open = false;
    std::vector<float> ring = std::vector<float>(kRing, 0.0f);
    std::atomic<uint64_t> write{0};
    std::atomic<uint64_t> readPos{0};

    void put(const float* pcm, uint32_t frames) {
        uint64_t w = write.load(std::memory_order_relaxed);
        for (uint32_t i = 0; i < frames; ++i) ring[(w + i) % kRing] = pcm[i];
        w += frames;
        write.store(w, std::memory_order_release);
        // The reader fell behind: drop the oldest audio rather than play it late
        const uint64_t r = readPos.load(std::memory_order_relaxed);
        if (w - r > kRing) readPos.store(w - kRing, std::memory_order_relaxed);
    }
    static void callback(ma_device* dev, void*, const void* input, ma_uint32 frames) {
        if (input) static_cast<Impl*>(dev->pUserData)->put(static_cast<const float*>(input), frames);
    }
};

Capture::Capture() : m(new Impl()) {}
Capture::~Capture() {
    close();
    delete m;
}

std::vector<std::string> Capture::devices() {
    std::vector<std::string> names;
    ma_context context;
    const ma_context_config contextSettings = contextConfig(false);
    if (ma_context_init(nullptr, 0, &contextSettings, &context) != MA_SUCCESS) return names;
    ma_device_info* playback = nullptr;
    ma_device_info* capture = nullptr;
    ma_uint32 playbackCount = 0, captureCount = 0;
    if (ma_context_get_devices(&context, &playback, &playbackCount, &capture, &captureCount) == MA_SUCCESS)
        for (ma_uint32 i = 0; i < captureCount; ++i) names.emplace_back(capture[i].name);
    ma_context_uninit(&context);
    return names;
}

bool Capture::open(const CaptureDesc& desc) {
    close();
    m->write = 0;
    m->readPos = 0;
    if (desc.noDevice) {
        m->open = true;
        return true;
    }
    auto warn = [&](const std::string& text) {
        if (desc.log) desc.log(LogLevel::Warn, text);
    };
    const ma_context_config contextSettings = contextConfig(true);
    if (ma_context_init(nullptr, 0, &contextSettings, &m->context) != MA_SUCCESS) {
        warn("no audio system for the microphone");
        return false;
    }
    m->contextOk = true;
    ma_device_config config = ma_device_config_init(ma_device_type_capture);
    config.capture.format = ma_format_f32;
    config.capture.channels = 1;
    config.sampleRate = kSampleRate;
    config.dataCallback = Impl::callback;
    config.pUserData = m;
    ma_device_id id{};
    if (!desc.device.empty()) {
        ma_device_info* playback = nullptr;
        ma_device_info* capture = nullptr;
        ma_uint32 playbackCount = 0, captureCount = 0;
        if (ma_context_get_devices(&m->context, &playback, &playbackCount, &capture, &captureCount) == MA_SUCCESS) {
            for (ma_uint32 i = 0; i < captureCount; ++i)
                if (desc.device == capture[i].name) {
                    id = capture[i].id;
                    config.capture.pDeviceID = &id;
                }
        }
        if (!config.capture.pDeviceID) warn("input device not found, using the default: " + desc.device);
    }
    if (ma_device_init(&m->context, &config, &m->device) != MA_SUCCESS) {
        warn("cannot open the microphone");
        close();
        return false;
    }
    m->deviceOk = true;
    if (ma_device_start(&m->device) != MA_SUCCESS) {
        warn("cannot start the microphone");
        close();
        return false;
    }
    m->open = true;
    return true;
}

void Capture::close() {
    if (m->deviceOk) ma_device_uninit(&m->device);
    if (m->contextOk) ma_context_uninit(&m->context);
    m->deviceOk = m->contextOk = m->open = false;
}

bool Capture::ready() const { return m->open; }

uint32_t Capture::available() const {
    return static_cast<uint32_t>(m->write.load(std::memory_order_acquire) - m->readPos.load(std::memory_order_relaxed));
}

uint32_t Capture::read(float* out, uint32_t maxFrames) {
    const uint32_t n = std::min(available(), maxFrames);
    const uint64_t r = m->readPos.load(std::memory_order_relaxed);
    for (uint32_t i = 0; i < n; ++i) out[i] = m->ring[(r + i) % kRing];
    m->readPos.store(r + n, std::memory_order_relaxed);
    return n;
}

void Capture::inject(const float* pcm, uint32_t frames) {
    if (m->open && pcm) m->put(pcm, frames);
}

} // namespace mkaudio
