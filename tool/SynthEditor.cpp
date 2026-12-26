// Sounds without a file in App (App.h): wind, engines and the clicks of a menu, as parts of an event. What needs no drawing is in SynthEdit.h.
#include "App.h"
#include "AppShared.h"
#include "EffectEditor.h"
#include "Strings.h"
#include "SynthEdit.h"

#include <mkkit/Controls.h>
#include <mkkit/Form.h>
#include <mkkit/Style.h>

#include <SDL3/SDL_timer.h>
#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace mkaudio::tool {
namespace form = mktool::form;

namespace {

constexpr uint32_t kRate = 48000;
constexpr size_t kFileFrames = 8 * kRate, kSeam = kRate / 2, kBegin = kRate / 10; // of an endless kind in a file. begin: it fades in there, left out

// The names of SynthEdit.h, for the translation
[[maybe_unused]] constexpr const char* kWords[] = {
    trn("Light wind"), trn("Storm"), trn("Small engine"), trn("Lorry"), trn("Click"), trn("Confirm"), trn("Error"), trn("Hover"),
};

const char* kindText(SynthKind k) { return k == SynthKind::Wind ? tr("Wind") : k == SynthKind::Engine ? tr("Engine") : tr("UI sound"); }

const char* shapeText(int shape) {
    switch (static_cast<SynthShape>(shape)) {
    case SynthShape::Sine: return tr("sine");
    case SynthShape::Triangle: return tr("triangle");
    case SynthShape::Square: return tr("square");
    case SynthShape::Noise: return tr("noise");
    }
    return "";
}

struct Words {
    const char* key;
    const char* name;
    const char* about; // nullptr: the name says it
};
constexpr Words kKeys[] = {
    {"strength", trn("Strength"), nullptr},
    {"tone", trn("Tone"), trn("How high the wind sounds")},
    {"width", trn("Width"), trn("Down: a whistle. Up: a rush")},
    {"gust", trn("Gusts"), trn("How much it swells and fades by itself")},
    {"gustRate", trn("Gust rate"), nullptr},
    {"howl", trn("Howl"), trn("A second, higher voice that comes with the gusts")},
    {"rpm", trn("Revs"), trn("Turns of the engine in a minute. Connect it to a parameter, and the game sets it")},
    {"idle", trn("Idle"), trn("Below these revs it gets quieter, until it stands still at 0")},
    {"cylinders", trn("Cylinders"), nullptr},
    {"load", trn("Engine load"), trn("How hard it works: rolling, or climbing a hill")},
    {"rough", trn("Roughness"), trn("How different its cylinders are")},
    {"noise", trn("Noise"), trn("Intake and exhaust")},
    {"body", trn("Body"), trn("Where its case rings: low for a lorry, high for a moped")},
    {"shape", trn("Shape"), nullptr},
    {"freq", trn("Frequency"), nullptr},
    {"to", trn("End frequency"), trn("It slides to here. Off: it stays")},
    {"length", trn("Length"), nullptr},
    {"attack", trn("Attack"), nullptr},
    {"decay", trn("Decay"), nullptr},
    {"click", trn("Click"), trn("A short noise at the start")},
    {"bright", trn("Brightness"), nullptr},
};

EffectKey sliderKey(const SynthKey& k) { return {k.name, k.min, k.max, k.def, k.log, k.unit}; }

} // namespace

const char* synthKeyText(std::string_view key) {
    for (const Words& w : kKeys)
        if (key == w.key) return tr(w.name);
    return "";
}

std::string synthText(const SynthDef& def) { return def.other.empty() ? kindText(def.kind) : trf("%s (unknown)", def.other.c_str()); }

// ---------------------------------------------------------------- Seeing and hearing it

// Its waveform, made on a worker. While a value is dragged the one before is shown. part: names the row it is for
const App::Wave* App::synthWave(const std::string& part, const SynthDef& def) {
    if (!def.other.empty()) return nullptr;
    const uint32_t seed = def.seed ? def.seed : m_synthSeed;
    const std::string look = synthLook(def, seed);
    if (const auto at = m_synthWaves.find(look); at != m_synthWaves.end()) {
        at->second.checked = m_time;
        m_synthShown[part] = look;
        return &at->second;
    }
    if (std::none_of(m_synthWanted.begin(), m_synthWanted.end(), [&](const SynthJob& j) { return j.look == look; })) {
        std::erase_if(m_synthWanted, [&](const SynthJob& j) { return j.part == part; }); // dragged on since
        m_synthWanted.push_back({part, look, def, seed, {}});
    }
    const auto shown = m_synthShown.find(part);
    const auto old = shown == m_synthShown.end() ? m_synthWaves.end() : m_synthWaves.find(shown->second);
    if (old == m_synthWaves.end()) return nullptr;
    old->second.checked = m_time;
    return &old->second;
}

// By the name a playing part has: "synth:<id>" or a clip
const App::Wave* App::soundWave(const EventDef& e, const std::string& name) {
    for (const NodeDef& n : e.nodes)
        if (isSynth(&n) && name == synthClip(n.id)) return synthWave(e.name + "/" + n.id, n.synth);
    return wave(name);
}

// ---- Files made only to be heard. On Windows one that is still open can't be deleted, and the mixer closes it a moment after the stop
void App::discard(std::string& file) {
    if (!file.empty()) m_discarded.push_back(std::exchange(file, std::string()));
    std::erase_if(m_discarded, [](const std::string& f) {
        std::error_code ec;
        std::filesystem::remove(pathOf(f), ec);
        return !ec;
    });
}
void App::clearHeard() const { // what a crash left. Another MkAudio may play the new ones
    std::error_code ec;
    const auto old = std::filesystem::file_time_type::clock::now() - std::chrono::hours(24);
    std::vector<std::filesystem::path> gone;
    for (std::filesystem::directory_iterator it(pathOf(m_userDir), ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code error;
        const auto written = it->last_write_time(error);
        if (!error && written < old && heardFile(utf8Of(it->path().filename()))) gone.push_back(it->path());
    }
    for (const std::filesystem::path& p : gone) std::filesystem::remove(p, ec);
}

void App::updateSynths() {
    if (m_synthJob.valid()) {
        if (m_synthJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        SynthJob done = m_synthJob.get();
        done.wave.checked = m_time;
        m_synthWaves[done.look] = std::move(done.wave);
        std::erase_if(m_synthWanted, [&](const SynthJob& j) { return j.look == done.look; });
        while (m_synthWaves.size() > 512) m_synthWaves.erase(std::min_element(m_synthWaves.begin(), m_synthWaves.end(), [](const auto& a, const auto& b) { return a.second.checked < b.second.checked; }));
    }
    if (m_synthWanted.empty()) return;
    m_synthJob = std::async(std::launch::async, [job = m_synthWanted.front()]() mutable {
        const std::vector<float> samples = renderSynth(job.def, job.seed, shownSeconds(job.def), kRate);
        job.wave.peaks = peaksOf(samples, kWaveBins);
        job.wave.seconds = static_cast<double>(samples.size()) / kRate;
        return std::move(job);
    });
}

// Alone, without the volume, pitch and curves of the event. The mixer plays files, so it gets one
void App::playSynth(const SynthDef& def, double from) {
    if (!m_audio || m_userDir.empty() || !def.other.empty()) return;
    const uint32_t seed = def.seed ? def.seed : m_synthSeed;
    const std::string look = synthLook(def, seed);
    if (look != m_synthHeard || m_synthFile.empty()) {
        if (!m_synthFile.empty() && m_sound.active && m_sound.kind == DeckKind::Clip && m_sound.name == m_synthFile) m_mixer.stop(m_sound.handle);
        discard(m_synthFile);
        m_synthFile = utf8Of(pathOf(m_userDir) / ("synth-" + std::to_string(SDL_GetPerformanceCounter()) + ".wav")); // a new name: the mixer keeps what it has read
        Rendered sound;
        sound.sampleRate = kRate;
        sound.channels = 1;
        sound.samples = renderSynth(def, seed, shownSeconds(def), kRate);
        if (!writeWhole(pathOf(m_synthFile), writeWav(sound))) {
            notify(trf("Cannot write %s", m_synthFile.c_str()), true);
            m_synthFile.clear();
            return;
        }
        m_synthHeard = look;
    }
    playClip(m_synthFile, from);
}

bool App::synthPlays(const SynthDef& def) const {
    return m_sound.active && m_sound.kind == DeckKind::Clip && !m_synthFile.empty() && m_sound.name == m_synthFile && m_synthHeard == synthLook(def, def.seed ? def.seed : m_synthSeed);
}

void App::synthButton(const SynthDef& def) {
    const bool plays = synthPlays(def);
    ImGui::BeginDisabled(!m_audio || m_userDir.empty() || !def.other.empty());
    if (iconButton(plays ? kIconStop : kIconPlay, plays ? tr("Stop") : tr("Hear this sound alone"))) {
        if (plays) stopAll();
        else playSynth(def, 0.0);
    }
    ImGui::EndDisabled();
}

// now: where it is in the playing event, or null
void App::synthStrip(const std::string& part, const SynthDef& def, float height, const PartInfo* now) {
    const Wave* w = synthWave(part, def);
    if (!w) return;
    const bool alone = synthPlays(def);
    double seconds = 0.0;
    const WavePick pick = waveStrip(w, height, alone ? m_sound.at : now && now->seconds < w->seconds ? now->seconds : -1.0, 0.0, seconds);
    if (pick == WavePick::Dragged && alone) seekDeck(m_sound, seconds);
    else if (pick == WavePick::Pressed) playSynth(def, seconds);
}

// ---------------------------------------------------------------- Adding one

// Items of a menu that is open. True when one was picked
bool App::synthMenu(SynthDef& picked, std::string& wish) {
    bool any = false;
    for (const SynthKind k : {SynthKind::Wind, SynthKind::Engine, SynthKind::Ui})
        if (ImGui::MenuItem(kindText(k))) picked = defaultSynth(k), wish = synthName(k), any = true;
    ImGui::Separator();
    for (const SynthStart& s : synthStarts())
        if (ImGui::MenuItem(tr(s.name))) picked = synthOf(s), wish = s.id, any = true;
    return any;
}

void App::addSynthTo(const std::string& holder, const SynthDef& def, const std::string& wish) {
    m_partOp = [this, holder, def, wish](EventDef& event) {
        const std::string id = addSynth(event, holder, def, wish);
        m_partPicks = {id};
        m_partOpen = id; // its values are what there is to do next
    };
}

// ---------------------------------------------------------------- Its values

// n: a copy that drawPartSettings writes back. Curves and parameters go through m_partOp
void App::drawSynth(const EventDef& e, NodeDef& n, const NodeDef* base) {
    const float gap = ImGui::GetStyle().ItemSpacing.x, square = ImGui::GetFrameHeight();
    const SynthDef* old = base && isSynth(base) && base->synth.kind == n.synth.kind && base->synth.other == n.synth.other ? &base->synth : nullptr;
    const std::string id = n.id;
    form::label(tr("Kind"));
    if (ImGui::BeginCombo("##kind", synthText(n.synth).c_str())) {
        for (const SynthKind k : {SynthKind::Wind, SynthKind::Engine, SynthKind::Ui})
            if (ImGui::Selectable(kindText(k), n.synth.other.empty() && k == n.synth.kind)) {
                n.synth = withKind(n.synth, k);
                m_partOp = [id, k](EventDef& event) { dropDeadCurves(event, id, k); };
            }
        ImGui::EndCombo();
    }
    if (!n.synth.other.empty()) {
        ImGui::TextWrapped("%s", tr("A newer MkAudio made this sound. It is silent here, and stays in the file as it is."));
        return;
    }
    const bool endless = synthEndless(n.synth.kind);
    if (endless && !e.loop) {
        form::label("");
        ImGui::PushStyleColor(ImGuiCol_Text, mkkit::warning());
        form::fitText(trf("Ends after %.1f s: Loop of the event is off", synthSeconds(n.synth)).c_str(), ImGui::GetContentRegionAvail().x);
        ImGui::PopStyleColor();
    }
    const std::span<const SynthKey> keys = synthKeys(n.synth.kind);
    for (size_t i = 0; i < keys.size(); ++i) {
        const SynthKey& k = keys[i];
        const std::string_view name = k.name;
        if (name == "length" && endless && e.loop) continue;
        const auto words = std::find_if(std::begin(kKeys), std::end(kKeys), [&](const Words& w) { return name == w.key; });
        float& v = n.synth.values[i];
        ImGui::PushID(k.name);
        bool back = false;
        const float width = settingLabel(words == std::end(kKeys) ? k.name : tr(words->name), words == std::end(kKeys) || !words->about ? nullptr : tr(words->about), old && v != old->values[i], back);
        if (back) v = old->values[i];
        const CurveDef* curve = k.curve ? curveTo(e, id + "." + k.name) : nullptr;
        if (name == "shape") {
            if (ImGui::BeginCombo("##value", shapeText(static_cast<int>(v)))) {
                for (int s = 0; s < 4; ++s)
                    if (ImGui::Selectable(shapeText(s), s == static_cast<int>(v))) v = static_cast<float>(s);
                ImGui::EndCombo();
            }
        } else if (name == "cylinders") {
            int count = static_cast<int>(std::lround(v));
            if (form::slider("##value", &count, static_cast<int>(k.min), static_cast<int>(k.max), "%d", ImGuiSliderFlags_AlwaysClamp)) v = static_cast<float>(count);
        } else if (curve) { // it replaces the value
            ImGui::AlignTextToFramePadding();
            form::fitText(trf("moved by %s", curve->from.c_str()).c_str(), width, ImGuiCol_TextDisabled);
            ImGui::SetItemTooltip("%s", tr("The curve is in Parameters below"));
        } else {
            if (k.curve) ImGui::SetNextItemWidth(std::max(width - square - gap, 40.0f));
            keySlider("##value", sliderKey(k), v);
            if (k.curve) {
                ImGui::SameLine();
                if (iconButton(kIconAdd, tr("Move it with a parameter"))) ImGui::OpenPopup("##connect");
                if (ImGui::BeginPopup("##connect")) {
                    const auto connect = [&](const std::string& param) { m_partOp = [id, key = std::string(k.name), param](EventDef& event) { connectKey(event, id, key, param); }; };
                    for (const ParamDef& p : e.params)
                        if (ImGui::MenuItem(p.name.c_str())) connect(p.name);
                    if (!e.params.empty()) ImGui::Separator();
                    if (ImGui::MenuItem(tr("New parameter"))) connect({});
                    ImGui::EndPopup();
                }
            }
        }
        ImGui::PopID();
    }

    // ---- The chance in it
    bool back = false;
    settingLabel(tr("Variation"), tr("Wind and noise come from chance. Another each time, or always the same one"), old && n.synth.seed != old->seed, back);
    if (back) n.synth.seed = old->seed;
    ImGui::AlignTextToFramePadding();
    if (n.synth.seed) {
        ImGui::TextUnformatted(trf("always no. %u", static_cast<unsigned>(n.synth.seed)).c_str());
        ImGui::SameLine();
        if (ImGui::Button(tr("Another each time"))) n.synth.seed = 0;
    } else {
        ImGui::TextUnformatted(tr("another each time"));
        ImGui::SetItemTooltip("%s", tr("The waveform is one example"));
        form::sameLineIfFits(110.0f * form::dpi());
        if (ImGui::Button(tr("New variation"))) {
            m_synthSeed = m_synthSeed * 1664525u + 1013904223u;
            m_synthSeed = std::max(m_synthSeed % 100000u, 1u); // a short number in the file
            playSynth(n.synth, 0.0);
        }
        form::sameLineIfFits(110.0f * form::dpi());
        if (ImGui::Button(tr("Keep this one"))) n.synth.seed = m_synthSeed;
        ImGui::SetItemTooltip("%s", tr("It always sounds like the waveform then"));
    }
    if (n.synth.kind == SynthKind::Engine) drawPedal(e, n);

    form::label("");
    if (ImGui::Button(tr("Render to WAV..."))) {
        m_synthOut = {presetShown() ? std::string() : e.name, id, n.synth, id + ".wav"};
        askFile(FileAsk::RenderSynth);
    }
    ImGui::SetItemTooltip("%s", endless ? tr("About 8 seconds of it without its curves, as a loop, to edit in another program") : tr("As a file, to edit in another program"));
}

// Revs that rise while the button is held, through the parameters the game will set
void App::drawPedal(const EventDef& e, const NodeDef& n) {
    if (presetShown() || !eventSelected() || m_file.events[static_cast<size_t>(m_selected)].name != e.name) return;
    const CurveDef *revs = curveTo(e, n.id + ".rpm"), *load = curveTo(e, n.id + ".load");
    const ParamDef *rpm = revs ? findParam(e, revs->from) : nullptr, *gas = load ? findParam(e, load->from) : nullptr;
    if (revs && !movedByParam(e, *revs)) return; // moves by itself
    form::label(tr("Try it"));
    if (!rpm || rpm->max <= rpm->min) {
        if (ImGui::Button(tr("Add a gas pedal"))) m_partOp = [id = n.id](EventDef& event) { connectPedal(event, id); };
        ImGui::SetItemTooltip("%s", tr("Makes the parameters rpm and gas that move revs and load. The game sets them, and here a pedal does"));
        return;
    }
    ImGui::BeginDisabled(!m_audio);
    ImGui::Button(tr("Gas pedal"));
    const bool held = ImGui::IsItemActive();
    const bool pressed = ImGui::IsItemActivated();
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", tr("Hold it down: the revs rise, and fall when you let go"));
    const float range = rpm->max - rpm->min, idle = std::clamp((synthValue(n.synth, "idle") - rpm->min) / range, 0.0f, 1.0f);
    const bool playing = m_sound.active && m_sound.kind == DeckKind::Event && m_sound.name == e.name;
    if (m_pedalFor != e.name + "/" + n.id) {
        m_pedalFor = e.name + "/" + n.id;
        m_revs = idle;
        m_pedalOn = false;
    }
    if (pressed && !playing) m_revs = idle;
    m_pedalOn = held || (m_pedalOn && playing && m_revs > idle + 0.005f); // then the values are the user's again
    if (!m_pedalOn) return;
    m_revs = revsAfter(m_revs, held, idle, ImGui::GetIO().DeltaTime);
    if (m_previewFor != m_selected) {
        m_previewFor = m_selected;
        m_params.clear();
    }
    const auto give = [&](const ParamDef& p, float value) {
        m_params[p.name] = value;
        if (playing) m_mixer.setParam(m_sound.handle, p.name, value);
    };
    give(*rpm, rpm->min + m_revs * range);
    if (gas && gas != rpm) give(*gas, held ? gas->max : gas->min);
    if (pressed && !playing) playEvent(0.0);
    ImGui::SameLine();
    ImGui::Text("%.0f rpm", static_cast<double>(rpm->min + m_revs * range));
}

// ---------------------------------------------------------------- A file of it

void App::tookSynth(const std::string& path) {
    if (m_synthOut.file.empty()) return; // the dialog was opened for another project
    const SynthDef& def = m_synthOut.def;
    std::filesystem::path target = pathOf(path);
    if (!target.has_extension()) target += ".wav";
    Rendered sound;
    sound.sampleRate = kRate;
    sound.channels = 1;
    const uint32_t seed = def.seed ? def.seed : m_synthSeed;
    if (synthEndless(def.kind)) {
        const size_t frames = kBegin + loopFrames(def, kFileFrames, kRate) + kSeam;
        std::vector<float> all = renderSynth(def, seed, static_cast<float>(frames + 1) / static_cast<float>(kRate), kRate);
        all.resize(frames);
        all.erase(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(kBegin));
        sound.samples = seamless(all, kSeam, def.kind == SynthKind::Engine);
    }
    else sound.samples = renderSynth(def, seed, 0.0f, kRate);
    if (!writeWhole(target, writeWav(sound))) {
        notify(trf("Cannot write %s", utf8Of(target).c_str()), true);
        return;
    }
    notify(trf("Wrote %s", utf8Of(target).c_str()));
    scanClips();
    const std::string inside = utf8Text(target.lexically_normal().lexically_relative(pathOf(assetsDir()).lexically_normal()));
    if (m_synthOut.event.empty() || inside.empty() || inside.starts_with("..")) return; // of a preset, or outside of the project
    m_synthOut.file = inside;
    m_synthAsk = true;
}

void App::drawSynthDialog() {
    if (!m_synthAsk) return;
    const std::string title = std::string(tr("Play the file instead?")) + "###synthAsk";
    if (!ImGui::IsPopupOpen("###synthAsk")) ImGui::OpenPopup("###synthAsk");
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::TextUnformatted(trf("%s can play %s in place of %s.", m_synthOut.event.c_str(), m_synthOut.file.c_str(), m_synthOut.id.c_str()).c_str());
    ImGui::TextDisabled("%s", tr("Its values and the curves on them go. Undo brings them back."));
    const bool yes = ImGui::Button(tr("Use the file"));
    ImGui::SameLine();
    const bool no = ImGui::Button(tr("Keep it as it is")) || mkkit::cancelPressed();
    if (yes || no) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    if (!yes && !no) return;
    m_synthAsk = false;
    const int at = indexOf(m_file.events, m_synthOut.event);
    if (yes && at >= 0) synthToClip(m_file.events[static_cast<size_t>(at)], m_synthOut.id, m_synthOut.file);
}

} // namespace mkaudio::tool
