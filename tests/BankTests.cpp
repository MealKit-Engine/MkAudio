// Banks that load beside the game (BankLoads.cpp), and what mixing costs (Mixer::setProfiling)
#include "TestKit.h"

#include <algorithm>
#include <atomic>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace mkaudio;

namespace {

const std::string kA = "mkaudio_b_a.wav", kB = "mkaudio_b_b.wav", kC = "mkaudio_b_c.wav", kBroken = "mkaudio_b_broken.wav";

std::vector<EventDef> twoBanks() {
    std::vector<EventDef> out = {event("a", kA), event("b", kB), event("c", kC), event("other", kC)};
    for (size_t i = 0; i < 3; ++i) out[i].bank = "level";
    out[3].bank = "more";
    return out;
}
// What the events sound like, one after another
std::vector<float> sound(Mixer& m) {
    std::vector<float> all;
    for (const char* name : {"a", "b", "c"}) {
        m.play2D(name);
        const std::vector<float> one = renderLeft(m, 0.4);
        all.insert(all.end(), one.begin(), one.end());
        m.stopAll();
    }
    return all;
}

uint64_t bytesOf(const std::vector<EventDef>& events) { // of "level", with what needs no bank
    Quiet q;
    q.mixer.setEvents(events);
    q.mixer.loadBank("level");
    q.mixer.update(0.0);
    return q.mixer.stats().clipBytes;
}

struct Jobs { // those of one mixer
    enum class How { Slices, Threads, ByHand } how;
    std::vector<std::function<void()>> waiting;
    std::vector<std::thread> threads;
    std::atomic<int> reads{0}, elsewhere{0};
    std::vector<std::string> log;
    std::unique_ptr<Mixer> mixer = std::make_unique<Mixer>();
    explicit Jobs(How h, bool pack = false, bool threadSafe = false, float budgetMs = 0.0f) : how(h) { // budget 0: one slice each time
        Desc desc;
        desc.noDevice = true;
        desc.seed = 5;
        desc.loadBudgetMs = budgetMs;
        desc.log = [this](LogLevel, const std::string& text) { log.push_back(text); };
        if (how == How::Threads) desc.runJob = [this](std::function<void()> job) { threads.emplace_back(std::move(job)); };
        if (how == How::ByHand) desc.runJob = [this](std::function<void()> job) { waiting.push_back(std::move(job)); };
        const std::thread::id here = std::this_thread::get_id();
        if (pack)
            desc.readFile = [this, here](const std::string& path, std::vector<uint8_t>& out) {
                ++reads;
                if (std::this_thread::get_id() != here) ++elsewhere;
                std::ifstream in(path, std::ios::binary);
                if (!in) return false;
                out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
                return true;
            };
        desc.readFileThreadSafe = threadSafe;
        CHECK(mixer->init(desc));
    }
    ~Jobs() {
        mixer.reset(); // waits for what runs
        for (std::thread& t : threads) t.join();
        for (auto& job : waiting) job(); // too late: nothing
    }
    bool wait(const char* bank) { // until it is loaded. The bar only goes forward
        float last = 0.0f;
        for (int i = 0; i < 5000 && !mixer->bankLoaded(bank); ++i) {
            for (auto& job : std::exchange(waiting, {})) job();
            mixer->update(0.001);
            const float now = mixer->bankProgress(bank);
            CHECK(now >= last && now <= 1.0f);
            last = now;
            if (how == How::Threads) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return mixer->bankLoaded(bank) && mixer->bankProgress(bank) == 1.0f;
    }
};

void testSame() { // as loadBank
    Quiet q;
    q.mixer.setEvents(twoBanks());
    q.mixer.loadBank("level");
    const std::vector<float> want = sound(q.mixer);
    const uint64_t bytes = q.mixer.stats().clipBytes;
    for (const Jobs::How how : {Jobs::How::Slices, Jobs::How::Threads, Jobs::How::ByHand})
        for (const int files : {0, 1, 2}) { // the disk, a pack, one that other threads may read
            Jobs j(how, files > 0, files == 2);
            Mixer& m = *j.mixer;
            m.setEvents(twoBanks());
            CHECK(m.bankProgress("level") == 0.0f);
            m.loadBankAsync("level");
            m.loadBankAsync("level"); // one load
            CHECK(!m.bankLoaded("level") && m.bankProgress("level") < 1.0f);
            CHECK(j.wait("level") && m.stats().clipBytes == bytes && sound(m) == want && j.log.empty() && !m.bankLoaded("more"));
            if (files > 0) CHECK(j.reads == 3 && j.elsewhere == (how == Jobs::How::Threads && files == 2 ? 3 : 0));
            m.play2D("a"); // freed after the last sound with it
            renderLeft(m, 0.05);
            m.unloadBank("level");
            CHECK(m.bankProgress("level") == 0.0f);
            m.update(0.0);
            CHECK(m.stats().clipBytes == 0 && peakOf(renderLeft(m, 0.1), 0.0, 0.1) > 0.3f);
        }
}

void testSlices() { // no more than one each time
    Jobs j(Jobs::How::Slices);
    Mixer& m = *j.mixer;
    m.setEvents(twoBanks());
    m.loadBankAsync("more"); // 19200 frames
    for (int i = 1; i < 4; ++i) {
        m.update(0.01);
        CHECK(closeTo(m.bankProgress("more"), 4096.0 * i / 19200.0, 1e-4) && !m.bankLoaded("more"));
    }
    int updates = 3;
    for (; updates < 20 && !m.bankLoaded("more"); ++updates) m.update(0.01);
    CHECK(updates == 5 || updates == 6);

    Jobs all(Jobs::How::Slices, true, false, 60000.0f); // with time left it goes on, to the next files too
    all.mixer->setEvents(twoBanks());
    all.mixer->loadBankAsync("level");
    all.mixer->update(0.01);
    CHECK(all.mixer->bankLoaded("level") && all.reads == 3);
}

void testMeanwhile() {
    { // it plays from the disk, without a warning
        Jobs j(Jobs::How::ByHand);
        Mixer& m = *j.mixer;
        m.setEvents(twoBanks());
        m.loadBankAsync("level");
        m.play2D("a");
        const std::vector<float> s = steady(0.07, [&](std::chrono::milliseconds wait) {
            m.stopAll();
            m.play2D("a");
            std::vector<float> all = renderLeft(m, 0.3, [](int) {}, wait);
            while (!all.empty() && all.back() == 0.0f) all.pop_back(); // it is over before
            return all;
        });
        CHECK(peakOf(s, 0.0, 0.3) > 0.3f && j.log.empty() && j.waiting.size() == 2); // two jobs at a time
        CHECK(j.wait("level"));
    }
    { // the same bank at once after all: the jobs come too late
        Jobs j(Jobs::How::ByHand);
        Mixer& m = *j.mixer;
        m.setEvents(twoBanks());
        m.loadBankAsync("level");
        m.update(0.01);
        m.loadBank("level");
        CHECK(m.bankLoaded("level") && m.bankProgress("level") == 1.0f && j.waiting.size() == 2);
        m.update(0.01);
        CHECK(m.stats().clipBytes == bytesOf(twoBanks()));
    }
    { // other events: the bar gets to its end all the same
        Jobs j(Jobs::How::ByHand);
        Mixer& m = *j.mixer;
        m.setEvents(twoBanks());
        m.loadBankAsync("level");
        m.update(0.01);
        std::vector<EventDef> other = twoBanks();
        other[0].clips[0].file = kC;
        other[1].bank.clear();
        m.setEvents(other);
        CHECK(!m.bankLoaded("level") && j.wait("level"));
        CHECK(m.stats().clipBytes == bytesOf(other));
        other.resize(2);
        m.setEvents(other); // the bank stays loaded
        CHECK(m.bankLoaded("level"));
    }
    { // given up, and nothing to do
        Jobs j(Jobs::How::Slices);
        Mixer& m = *j.mixer;
        m.setEvents(twoBanks());
        m.loadBankAsync("level");
        for (int i = 0; i < 4; ++i) m.update(0.01);
        CHECK(m.bankProgress("level") > 0.0f);
        m.unloadBank("level");
        m.update(0.01);
        CHECK(!m.bankLoaded("level") && m.bankProgress("level") == 0.0f && m.stats().clipBytes == 0);
        m.loadBankAsync("nobody has it");
        CHECK(m.bankLoaded("nobody has it"));
    }
    { // files that can't be read: a warning each, and it ends
        std::ofstream(kBroken, std::ios::binary) << "RIFF, but no more";
        for (const Jobs::How how : {Jobs::How::Slices, Jobs::How::Threads}) {
            Jobs j(how);
            std::vector<EventDef> bad = twoBanks();
            bad[0].clips[0].file = kBroken;
            bad[1].clips[0].file = "mkaudio_b_nowhere.wav";
            j.mixer->setEvents(bad);
            j.mixer->loadBankAsync("level");
            CHECK(j.wait("level") && j.log.size() == 2 && j.mixer->stats().clipBytes == 19200u * 4u);
        }
        std::remove(kBroken.c_str());
    }
}

void testRough() { // everything in the middle of it
    for (int i = 0; i < 200; ++i) {
        Jobs j(Jobs::How::Threads, i % 3 > 0, i % 3 == 2);
        Mixer& m = *j.mixer;
        m.setEvents(twoBanks());
        m.loadBankAsync("level");
        m.loadBankAsync("more");
        for (int k = 0; k < i % 5; ++k) frame(m);
        m.play2D("b");
        switch (i % 4) {
        case 0: m.unloadBank("level"); break;
        case 1: m.setEvents({twoBanks()[2]}); break;
        case 2: m.shutdown(); break;
        default: m.loadBank("more"); break;
        }
        if (i % 7 == 0) frame(m);
    }
    CHECK(true);
}

void testProfiling() {
    std::vector<float> out[2];
    for (const bool on : {false, true}) {
        Quiet q;
        Mixer& m = q.mixer;
        BusDef wet, dry;
        wet.name = "wet";
        wet.reverb = wet.limiter = true;
        wet.eqLow = 3.0f;
        dry.name = "dry";
        dry.effects = {EffectDef{}};
        dry.effects[0].id = "e";
        m.setBuses({wet, dry});
        ReverbParams hall;
        hall.wet = 0.5f;
        m.setReverb(hall, 0.0f);
        EventDef a = event("a", kC), b = event("b", kC);
        a.loop = b.loop = true;
        a.bus = "wet";
        b.bus = "dry";
        m.setEvents({a, b});
        m.play2D("a");
        m.play2D("b");
        m.setProfiling(on);
        out[on ? 1 : 0] = renderLeft(m, 0.3);
        const CpuInfo early = m.cpu(); // before the first second is over
        const std::vector<float> more = renderLeft(m, 1.5);
        out[on ? 1 : 0].insert(out[on ? 1 : 0].end(), more.begin(), more.end());
        const CpuInfo c = m.cpu();
        if (!on) {
            CHECK(c.load == 0.0f && c.voicesUs == 0.0f && c.buses.empty());
            continue;
        }
        CHECK(early.load > 0.0f && c.load > 0.0f && c.loadMax >= c.load && c.voicesUs > 0.0f);
        const auto of = [&](const char* name) {
            for (const BusCpu& bus : c.buses)
                if (bus.name == name) return bus;
            CHECK(!"no such bus");
            return BusCpu{};
        };
        CHECK(of("wet").reverbUs > 0.0f && of("wet").eqUs > 0.0f && of("wet").limiterUs > 0.0f && of("wet").effectsUs == 0.0f && of("wet").maxUs >= of("wet").reverbUs);
        CHECK(of("dry").reverbUs == 0.0f && of("dry").effectsUs > 0.0f && of("dry").eqUs == 0.0f && of("dry").echoUs == 0.0f && of("dry").filterUs == 0.0f && of("dry").compressorUs == 0.0f);
        m.setProfiling(false);
        CHECK(m.cpu().buses.empty() && m.cpu().load == 0.0f);
        m.setProfiling(true);
        CHECK(m.cpu().load == 0.0f); // nothing of before
    }
    CHECK(out[0] == out[1]);
}

void testProfilingReopened() { // off again in the next one, and nothing left of before
    Mixer m;
    Desc desc;
    desc.noDevice = true;
    CHECK(m.init(desc));
    m.setProfiling(true);
    renderLeft(m, 0.2);
    CHECK(m.cpu().load > 0.0f);
    m.shutdown();
    CHECK(m.init(desc));
    renderLeft(m, 0.2);
    CHECK(m.cpu().load == 0.0f && m.cpu().buses.empty());
    m.setProfiling(true);
    CHECK(m.cpu().load == 0.0f && m.cpu().loadMax == 0.0f && m.cpu().overruns == 0);
}

void testHeardAndGlobals() {
    Quiet q;
    EventDef a = event("a", kC);
    q.mixer.setEvents({a});
    std::vector<float> got;
    q.mixer.heard(got);
    CHECK(got.empty());
    q.mixer.play2D("a");
    const std::vector<float> left = renderLeft(q.mixer, 0.2);
    q.mixer.heard(got);
    CHECK(got == left);
    q.mixer.heard(got);
    CHECK(got.empty());
    std::vector<std::pair<std::string, float>> params{{"old", 1.0f}};
    q.mixer.setGlobalParam("wind", 0.5f);
    q.mixer.setGlobalParam("ground", "wood");
    q.mixer.globalParams(params);
    CHECK(params.size() == 1 && params[0].first == "wind" && params[0].second == 0.5f);
}

} // namespace

// Called by main() of MixerTests.cpp
void bankTests() {
    CHECK(writeWav(kA, 0.1, 440.0) && writeWav(kB, 0.2, 660.0, 44100) && writeWav(kC, 0.4, 330.0));
    testSame();
    testSlices();
    testMeanwhile();
    testRough();
    testProfiling();
    testProfilingReopened();
    testHeardAndGlobals();
    for (const std::string& f : {kA, kB, kC}) std::remove(f.c_str());
}
