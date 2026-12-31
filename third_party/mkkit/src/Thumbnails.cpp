#include "mkkit/Thumbnails.h"

#include "mkkit/KitText.h"

#include <mkcontract/Files.h>

#include <imgui_internal.h> // RegisterUserTexture

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>

namespace mkkit {
namespace {
constexpr std::size_t kMost = 400;
constexpr int kUploadsPerFrame = 8;
constexpr double kLookAgain = 2.0; // seconds between two looks at a file's time

std::filesystem::file_time_type timeOf(const std::string& file) {
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(mkcontract::pathOf(file), ec);
    return ec ? std::filesystem::file_time_type{} : t;
}
} // namespace

void shrink(Pixels& p, int size) {
    const int longer = std::max(p.width, p.height);
    if (longer <= size || size < 1) return;
    Pixels out;
    out.width = std::max(1, static_cast<int>(static_cast<long long>(p.width) * size / longer));
    out.height = std::max(1, static_cast<int>(static_cast<long long>(p.height) * size / longer));
    out.rgba.resize(static_cast<std::size_t>(out.width) * static_cast<std::size_t>(out.height) * 4);
    for (int y = 0; y < out.height; ++y) {
        const int y0 = static_cast<int>(static_cast<long long>(y) * p.height / out.height), y1 = std::max(y0 + 1, static_cast<int>(static_cast<long long>(y + 1) * p.height / out.height));
        for (int x = 0; x < out.width; ++x) {
            const int x0 = static_cast<int>(static_cast<long long>(x) * p.width / out.width), x1 = std::max(x0 + 1, static_cast<int>(static_cast<long long>(x + 1) * p.width / out.width));
            unsigned long long sum[4] = {}, count = 0;
            for (int sy = y0; sy < y1; ++sy)
                for (int sx = x0; sx < x1; ++sx) {
                    const unsigned char* s = &p.rgba[(static_cast<std::size_t>(sy) * static_cast<std::size_t>(p.width) + static_cast<std::size_t>(sx)) * 4];
                    for (int c = 0; c < 3; ++c) sum[c] += static_cast<unsigned long long>(s[c]) * s[3]; // clear pixels don't darken the edge
                    sum[3] += s[3];
                    ++count;
                }
            unsigned char* d = &out.rgba[(static_cast<std::size_t>(y) * static_cast<std::size_t>(out.width) + static_cast<std::size_t>(x)) * 4];
            for (int c = 0; c < 3; ++c) d[c] = static_cast<unsigned char>(sum[3] ? sum[c] / sum[3] : 0);
            d[3] = static_cast<unsigned char>(sum[3] / count);
        }
    }
    p = std::move(out);
}

struct Thumbnails::State {
    struct Entry {
        ImTextureData* texture = nullptr;
        std::filesystem::file_time_type time{};
        int used = 0;
        double looked = 0.0;
        bool waiting = false;
    };
    struct Done {
        std::string file;
        Pixels pixels;
        bool ok = false;
    };
    std::unordered_map<std::string, Entry> entries;
    std::vector<ImTextureData*> leaving; // the backend still has them
    int frame = -1, uploads = 0;

    std::mutex mutex;
    std::condition_variable wake, idle;
    int reading = 0;
    std::deque<std::string> wanted;
    std::vector<Done> done;
    std::thread worker;
    bool stop = false;

    void drop(ImTextureData* t) {
        if (!t) return;
        t->WantDestroyNextFrame = true; // the backend answers with Destroyed once the GPU is through with it
        leaving.push_back(t);
    }
};

Thumbnails::Thumbnails() : m(std::make_unique<State>()) {}

Thumbnails::~Thumbnails() {
    clear();
    ImGuiContext* context = ImGui::GetCurrentContext(); // may be gone already: an app object outlives runSdlApp
    for (ImTextureData* t : m->leaving) {
        const bool known = context && std::find(context->UserTextures.begin(), context->UserTextures.end(), t) != context->UserTextures.end();
        if (known && t->BackendUserData) continue; // the backend still needs it and frees its part when it shuts down
        if (known) ImGui::UnregisterUserTexture(t);
        IM_DELETE(t);
    }
}

void Thumbnails::clear() {
    if (m->worker.joinable()) {
        {
            std::lock_guard<std::mutex> lock(m->mutex);
            m->stop = true;
        }
        m->wake.notify_all();
        m->worker.join();
    }
    m->stop = false;
    m->wanted.clear();
    m->done.clear();
    for (auto& [file, e] : m->entries) m->drop(e.texture);
    m->entries.clear();
}

ImTextureRef Thumbnails::get(const std::string& file, ImVec2* pixels) {
    if (pixels) *pixels = {};
    if (!decode || file.empty()) return {};
    const int frame = ImGui::GetFrameCount();
    if (m->frame != frame) {
        m->frame = frame;
        m->uploads = 0;
        std::erase_if(m->leaving, [](ImTextureData* t) {
            if (t->Status != ImTextureStatus_Destroyed) return false;
            ImGui::UnregisterUserTexture(t);
            IM_DELETE(t);
            return true;
        });
        std::vector<State::Done> done;
        {
            std::unique_lock<std::mutex> lock(m->mutex);
            if (goldenRun()) m->idle.wait(lock, [&] { return m->wanted.empty() && m->reading == 0; });
            while (!m->done.empty() && m->uploads < kUploadsPerFrame) done.push_back(std::move(m->done.back())), m->done.pop_back(), ++m->uploads;
        }
        for (State::Done& d : done) {
            const auto found = m->entries.find(d.file);
            if (found == m->entries.end()) continue;
            found->second.waiting = false;
            m->drop(std::exchange(found->second.texture, nullptr));
            if (!d.ok) continue;
            ImTextureData* t = IM_NEW(ImTextureData)();
            t->Create(ImTextureFormat_RGBA32, d.pixels.width, d.pixels.height);
            std::memcpy(t->GetPixels(), d.pixels.rgba.data(), d.pixels.rgba.size());
            ImGui::RegisterUserTexture(t);
            found->second.texture = t;
        }
        if (m->entries.size() > kMost) { // the ones not seen for the longest
            std::vector<std::pair<int, std::string>> old;
            for (const auto& [name, e] : m->entries)
                if (!e.waiting && e.used < frame - 1) old.emplace_back(e.used, name);
            std::sort(old.begin(), old.end());
            for (std::size_t i = 0; i < old.size() && m->entries.size() > kMost; ++i) {
                m->drop(m->entries[old[i].second].texture);
                m->entries.erase(old[i].second);
            }
        }
    }
    State::Entry& e = m->entries[file];
    e.used = frame;
    const double now = ImGui::GetTime();
    if (!e.waiting && (e.looked == 0.0 || now - e.looked > kLookAgain)) {
        const auto time = timeOf(file);
        const bool first = e.looked == 0.0;
        e.looked = std::max(now, 1e-6);
        if (first || time != e.time) {
            e.time = time;
            e.waiting = true;
            {
                std::lock_guard<std::mutex> lock(m->mutex);
                m->wanted.push_back(file);
            }
            if (!m->worker.joinable())
                m->worker = std::thread([state = m.get(), read = decode, side = size] {
                    std::unique_lock<std::mutex> lock(state->mutex);
                    while (true) {
                        state->wake.wait(lock, [&] { return state->stop || !state->wanted.empty(); });
                        if (state->stop) return;
                        State::Done d;
                        d.file = std::move(state->wanted.back()); // the newest first: that is what is on screen now
                        state->wanted.pop_back();
                        ++state->reading;
                        lock.unlock();
                        d.ok = read(d.file, d.pixels) && d.pixels.width > 0 && d.pixels.height > 0 &&
                               d.pixels.rgba.size() == static_cast<std::size_t>(d.pixels.width) * static_cast<std::size_t>(d.pixels.height) * 4;
                        if (d.ok) shrink(d.pixels, side);
                        lock.lock();
                        state->done.push_back(std::move(d));
                        --state->reading;
                        state->idle.notify_all();
                    }
                });
            m->wake.notify_one();
        }
    }
    if (!e.texture) return {};
    if (pixels) *pixels = ImVec2(static_cast<float>(e.texture->Width), static_cast<float>(e.texture->Height));
    return e.texture->GetTexRef();
}

} // namespace mkkit
