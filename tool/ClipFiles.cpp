// Clip files in App (App.h): the large waveform of the selected clip, files dropped on the window, and clips another program renders over.
#include "App.h"
#include "AppShared.h"
#include "DropFiles.h"
#include "Markers.h"
#include "Strings.h"
#include "Structure.h"

#include <mkkit/Controls.h>
#include <mkkit/Form.h>
#include <mkkit/Style.h>

#include <SDL3/SDL_events.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <utility>

namespace mkaudio::tool {
namespace form = mktool::form;

namespace {

constexpr uint32_t kFineMost = 8u << 20; // parts of a waveform: three minutes at 48 kHz, longer music is a little less close
constexpr size_t kFinesKept = 4;
constexpr size_t kAskFiles = 200;
constexpr uintmax_t kAskBytes = 500u << 20;

float rounded(double seconds) { return static_cast<float>(std::round(seconds * 100000.0) / 100000.0); }
bool close(double a, double b) { return std::fabs(a - b) < 0.0005; }

} // namespace

// ---------------------------------------------------------------- The waveform editor

// A clip file, closely. Null while it is read or when it can't be
const FineWave* App::fineWave(const std::string& path) {
    for (Fine& f : m_fines)
        if (f.wave.file == path) {
            f.used = m_time;
            return f.wave.ready() ? &f.wave : nullptr;
        }
    if (m_fineJob.valid() || path.empty()) return nullptr;
    m_fineJob = std::async(std::launch::async, [this, path] {
        FineWave w;
        std::vector<float> one;
        std::ifstream in(pathOf(path), std::ios::binary);
        const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const uint32_t rate = sampleRateOf(bytes);
        if (m_mixer.peaks(path, 1, one, w.seconds) && w.seconds > 0.0) {
            const auto parts = static_cast<uint32_t>(std::clamp(w.seconds * (rate ? rate : 8000), 1.0, static_cast<double>(kFineMost)));
            if (m_mixer.peaks(path, parts, w.peaks, w.seconds)) w.finish();
            readWavMarks(bytes, w.marks);
        }
        w.file = path;
        return w;
    });
    return nullptr;
}

void App::updateFines() {
    if (!m_fineJob.valid() || m_fineJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    FineWave w = m_fineJob.get();
    std::erase_if(m_fines, [&](const Fine& f) { return f.wave.file == w.file; });
    if (m_fines.size() >= kFinesKept) m_fines.erase(std::min_element(m_fines.begin(), m_fines.end(), [](const Fine& a, const Fine& b) { return a.used < b.used; }));
    m_fines.push_back({std::move(w), m_time});
}

// Of a waveform on the screen: the same file can be in the Event and the Music panel at once
WaveView& App::waveView(const std::string& path) {
    if (m_waveViews.size() > 64 && !m_waveViews.contains(path)) m_waveViews.clear();
    return m_waveViews[path];
}

// In place of the strip of the clip that is selected
void App::drawClipEditor(EventDef& e, const std::string& key, const std::string& clip, const PartInfo* now) {
    const std::string path = resolveClip(clip);
    const Wave* w = path.empty() ? nullptr : waveOf(path);
    if (!w) return;
    const FineWave* fine = fineWave(path);
    const NodeDef before = partCopy(e, key);
    NodeDef n = before;
    WaveShape shape{n.from, n.to, n.fadeIn, n.fadeOut, n.loopFrom, n.loopTo, n.loop, true};
    const bool alone = m_sound.kind == DeckKind::Clip && m_sound.name == path;
    const double length = fine ? fine->seconds : w->seconds, playhead = alone && m_sound.active ? m_sound.at : now ? now->seconds : -1.0;
    // The markers of the event, where they fall on this clip. They snap to the ends of what plays, to what is marked in the file and to the playhead
    const std::optional<ClipSpan> span = spanOf(e, before);
    const double plays = n.to > 0.0f ? std::min(static_cast<double>(n.to), length) : length;
    WaveMarks marked;
    if (span)
        for (const MarkerDef& m : e.markers) marked.items.push_back({m.name, span->inFile(static_cast<double>(m.at)), span->from, plays});
    marked.snap = [&](double at, double near) {
        double best = at;
        const auto look = [&](double t) {
            if (std::fabs(t - at) < near) near = std::fabs(t - at), best = t;
        };
        look(static_cast<double>(n.from));
        look(plays);
        if (playhead >= 0.0) look(playhead);
        if (fine)
            for (const WavMarks::Mark& m : fine->marks.marks) look(m.at);
        return best;
    };
    const WaveEdit edit = waveEditor(waveView(path), fine, w->peaks, length, shape, playhead, 96.0f, &marked);
    if (edit.marker >= 0) e.markers[static_cast<size_t>(edit.marker)].at = rounded(span->inEvent(marked.items[static_cast<size_t>(edit.marker)].at));
    if (edit.changed) {
        n.from = rounded(shape.from), n.to = rounded(shape.to), n.fadeIn = rounded(shape.fadeIn), n.fadeOut = rounded(shape.fadeOut);
        n.loopFrom = rounded(shape.loopFrom), n.loopTo = rounded(shape.loopTo);
    }
    if (edit.holding && m_sound.active) m_holdApply = true; // each step would cut into what plays: it hears the last one
    if (edit.pressed || (edit.dragged && !(alone && m_sound.active))) playClip(path, edit.at);
    else if (edit.dragged) seekDeck(m_sound, edit.at);
    if (ImGui::BeginPopupContextItem("##waveMenu")) {
        if (ImGui::MenuItem(iconFont ? (std::string(kIconPlay) + "  " + tr("Play from the start")).c_str() : tr("Play from the start"))) playClip(path, 0.0);
        m_shell.commands.menuItem("Stop", false, kIconStop);
        if (ImGui::MenuItem(tr("Loop"), nullptr, n.loop)) n.loop = !n.loop;
        if (ImGui::MenuItem(tr("Plays all of the file"), nullptr, false, n.from > 0.0f || n.to > 0.0f)) n.from = n.to = 0.0f;
        if (const double at = waveView(path).menuAt; ImGui::MenuItem(tr("Add a marker here"), nullptr, false, span && at >= span->from && at <= plays)) {
            const std::string name = freeId(e, "marker");
            e.markers.push_back({name, rounded(span->inEvent(at))});
            showMarker(presetShown() ? "preset" : "event", e.name, name, false);
        }
        ImGui::Separator();
        if (ImGui::MenuItem(tr("Show all of it"))) waveView(path).begin = waveView(path).end = 0.0;
        ImGui::EndPopup();
    }

    // ---- Below it: the seam, and what an audio editor wrote into the file
    const bool seam = m_trialSeam && m_trial && m_trial->name == e.name;
    bool row = false;
    if (n.loop) {
        const double end = n.loopTo > 0.0f ? n.loopTo : n.to > 0.0f ? n.to : w->seconds;
        ImGui::BeginDisabled(!m_audio || presetShown());
        if (ImGui::Button(seam ? tr("Stop") : tr("Play the seam"))) {
            if (seam) m_mixer.stop(m_sound.handle);
            else playSeam(e, n, end);
        }
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("%s", tr("From a second before the loop goes back. It keeps going while you move the points."));
        row = true;
        if (seam && !m_holdApply && !m_trial->nodes.empty()) {
            NodeDef& t = m_trial->nodes.front();
            t.from = n.from, t.to = n.to, t.loopFrom = n.loopFrom, t.loopTo = n.loopTo;
        }
    }
    if (fine && !presetShown()) {
        const WavMarks& marks = fine->marks;
        const bool loop = marks.loop && !(n.loop && close(n.loopFrom, marks.loopFrom) && (close(n.loopTo, marks.loopTo) || (n.loopTo == 0.0f && close(marks.loopTo, fine->seconds))));
        const bool markers = span && std::any_of(marks.marks.begin(), marks.marks.end(), [&](const WavMarks::Mark& m) {
            return std::none_of(e.markers.begin(), e.markers.end(), [&](const MarkerDef& d) { return d.name == m.name; });
        });
        if (loop || markers) {
            const char* text = loop && markers ? tr("Markers and loop in the file") : loop ? tr("Loop in the file") : tr("Markers in the file");
            const float width = ImGui::CalcTextSize(text).x + ImGui::CalcTextSize(tr("Copy into the event")).x + ImGui::GetStyle().ItemSpacing.x + ImGui::GetStyle().FramePadding.x * 2.0f;
            if (row) form::sameLineIfFits(width);
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", text);
            ImGui::SameLine();
            if (ImGui::Button(tr("Copy into the event"))) {
                if (loop) {
                    n.loop = true;
                    n.loopFrom = rounded(marks.loopFrom);
                    n.loopTo = close(marks.loopTo, fine->seconds) ? 0.0f : rounded(marks.loopTo);
                }
                if (markers) {
                    for (const WavMarks::Mark& m : marks.marks) {
                        if (m.at < n.from || (n.to > 0.0f && m.at > n.to) || std::any_of(e.markers.begin(), e.markers.end(), [&](const MarkerDef& d) { return d.name == m.name; })) continue;
                        e.markers.push_back({freeId(e, m.name), rounded(span->inEvent(m.at))});
                    }
                }
            }
        }
    }
    setPart(key, before, n);
}

// The clip alone with its loop, in the place of the event
void App::playSeam(const EventDef& e, const NodeDef& n, double end) {
    EventDef t;
    t.name = e.name;
    t.bus = e.bus;
    t.volume = e.volume;
    t.spatial = false;
    NodeDef c = n;
    c.in.clear(), c.when.clear();
    c.part = Part::Body;
    c.at = c.fadeIn = c.fadeOut = c.volumeRandom = c.pitchRandom = 0.0f;
    c.chance = 1.0f;
    c.loop = true;
    t.nodes = {c};
    if (m_sound.active) m_mixer.stop(m_sound.handle);
    m_sound = {};
    m_trial = std::move(t);
    m_trialSeam = true;
    m_holdApply = false;
    applyToMixer();
    playEvent(std::max(end - static_cast<double>(n.from) - 1.0, 0.0));
    m_sound.start = 0.0;
}

// The first stem of a music track: where the music loops
void App::drawMusicEditor(MusicDef& d, bool onDeck) {
    const std::string path = d.stems.empty() ? std::string() : resolveClip(d.stems.front().name);
    const Wave* w = path.empty() ? nullptr : waveOf(path);
    if (!w) return;
    const FineWave* fine = fineWave(path);
    WaveShape shape;
    shape.trims = false;
    shape.loop = d.loop;
    shape.loopFrom = d.loopStart, shape.loopTo = d.loopEnd;
    const double length = fine ? fine->seconds : w->seconds;
    WaveMarks marked;
    for (const MarkerDef& m : d.markers) marked.items.push_back({m.name, static_cast<double>(m.at), 0.0, length});
    marked.snap = [&](double at, double) { return nearestBeat(d, at); };
    WaveView& view = waveView("music " + path);
    const WaveEdit edit = waveEditor(view, fine, w->peaks, length, shape, onDeck && m_music.active && !m_music.waiting ? m_music.at : -1.0, 84.0f, &marked);
    if (edit.marker >= 0) d.markers[static_cast<size_t>(edit.marker)].at = rounded(marked.items[static_cast<size_t>(edit.marker)].at);
    if (edit.changed) d.loopStart = rounded(shape.loopFrom), d.loopEnd = rounded(shape.loopTo);
    if (edit.holding && m_music.active) m_holdApply = true;
    // Every move would open the files again: it goes there once, on release
    if (edit.released) {
        if (onDeck && m_music.active) seekDeck(m_music, edit.at);
        else playMusic(std::string(d.name), edit.at);
    }
    waveMenu([&] { playMusic(std::string(d.name), 0.0); }, false, [&] {
        if (!ImGui::MenuItem(tr("Add a marker here"))) return;
        const std::string name = freeMarker(d, "marker");
        d.markers.push_back({name, rounded(nearestBeat(d, view.menuAt))});
        showMarker("music", d.name, name, false);
    });
    bool row = false;
    if (d.loop) {
        const double end = d.loopEnd > 0.0f ? static_cast<double>(d.loopEnd) : w->seconds;
        ImGui::BeginDisabled(!m_audio);
        if (ImGui::Button(tr("Play the seam"))) playMusic(std::string(d.name), std::max(end - 1.0, 0.0));
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("%s", tr("From a second before the loop goes back"));
        row = true;
    }
    if (!fine) return;
    const WavMarks& marks = fine->marks;
    const bool loop = marks.loop && !(d.loop && close(d.loopStart, marks.loopFrom) && (close(d.loopEnd, marks.loopTo) || (d.loopEnd == 0.0f && close(marks.loopTo, fine->seconds))));
    const auto known = [&](const WavMarks::Mark& m) { return std::any_of(d.markers.begin(), d.markers.end(), [&](const MarkerDef& o) { return o.name == m.name; }); };
    const bool markers = !std::all_of(marks.marks.begin(), marks.marks.end(), known);
    if (!loop && !markers) return;
    const char* text = loop && markers ? tr("Markers and loop in the file") : loop ? tr("Loop in the file") : tr("Markers in the file");
    if (row) form::sameLineIfFits(ImGui::CalcTextSize(text).x + ImGui::CalcTextSize(tr("Copy into the track")).x + ImGui::GetStyle().FramePadding.x * 2.0f);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", text);
    ImGui::SameLine();
    if (ImGui::Button(tr("Copy into the track"))) {
        if (loop) {
            d.loop = true;
            d.loopStart = rounded(marks.loopFrom);
            d.loopEnd = close(marks.loopTo, fine->seconds) ? 0.0f : rounded(marks.loopTo);
        }
        for (const WavMarks::Mark& m : marks.marks)
            if (!known(m)) d.markers.push_back({freeMarker(d, m.name), rounded(m.at)});
    }
}

// ---------------------------------------------------------------- Dropped files

void App::onEvent(const SDL_Event& event) {
    switch (event.type) {
    case SDL_EVENT_DROP_BEGIN: m_dropping.clear(); break;
    case SDL_EVENT_DROP_FILE:
        if (event.drop.data) m_dropping.emplace_back(event.drop.data);
        break;
    case SDL_EVENT_DROP_POSITION: ImGui::GetIO().AddMousePosEvent(event.drop.x, event.drop.y); break; // the mouse is another program's meanwhile
    case SDL_EVENT_DROP_COMPLETE:
        if (m_dropping.empty()) break;
        m_dropped = std::exchange(m_dropping, {});
        m_dropFrames = 2; // the panel under the mouse is known after the next frame
        break;
    default: break;
    }
}

App::DropPlace App::dropPlace() const {
    const auto over = [](const char* name) {
        const ImGuiWindow* w = ImGui::FindWindowByName(name);
        return w && w->WasActive && !w->Hidden && (!w->DockIsActive || w->DockTabIsVisible) && w->Rect().Contains(ImGui::GetIO().MousePos);
    };
    if (over("###Music")) return DropPlace::Music;
    if (over("###Event") && eventSelected() && !presetShown() && m_also.empty() && !showsA()) return DropPlace::Event;
    return DropPlace::List;
}

void App::updateDrops() {
    if (m_dropped.empty()) return;
    if (m_dropFrames > 0 && --m_dropFrames > 0) return;
    if (m_project.empty()) {
        // A project folder on the start screen
        const std::string first = m_dropped.front();
        m_dropped.clear();
        std::error_code ec;
        if (std::filesystem::is_directory(pathOf(first), ec)) requestProject(first);
        return;
    }
    Drop drop;
    drop.place = dropPlace();
    if (drop.place == DropPlace::List && m_hoveredRow >= 0 && m_hoveredRow < static_cast<int>(m_file.events.size())) {
        const EventDef& e = m_file.events[static_cast<size_t>(m_hoveredRow)];
        drop.folder = e.folder;
        drop.bus = e.bus;
    } else if (drop.place == DropPlace::List && m_hoveredFolder) {
        drop.folder = *m_hoveredFolder;
    }
    std::string others;
    int othersCount = 0;
    for (const std::string& file : std::exchange(m_dropped, {})) {
        const std::filesystem::path p = pathOf(file);
        std::error_code ec;
        if (std::filesystem::is_regular_file(p, ec) && isClipFile(p)) {
            drop.files.push_back(file);
            const auto size = std::filesystem::file_size(p, ec);
            if (!ec) drop.bytes += size;
        } else if (++othersCount <= 4) {
            others += (others.empty() ? "" : ", ") + utf8Of(p.filename());
        }
    }
    if (othersCount) m_notices.warn(trf("Only .wav and .ogg files can be added: left out %s", (others + (othersCount > 4 ? ", ..." : "")).c_str()));
    if (drop.files.empty()) return;
    if (drop.files.size() > kAskFiles || drop.bytes > kAskBytes) m_dropAsked = std::move(drop);
    else takeDrop(drop);
}

void App::drawDropDialog() {
    if (!m_dropAsked) return;
    const std::string title = std::string(tr("Add many files?")) + "###dropAsk";
    if (!ImGui::IsPopupOpen("###dropAsk")) ImGui::OpenPopup("###dropAsk");
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::TextUnformatted(trf("%d files, %.0f MB. Files from outside are copied to assets/sounds.", static_cast<int>(m_dropAsked->files.size()), static_cast<double>(m_dropAsked->bytes) / 1048576.0).c_str());
    const bool yes = ImGui::Button(tr("Add them")) || mkkit::confirmPressed();
    ImGui::SameLine();
    const bool no = ImGui::Button(tr("Cancel")) || mkkit::cancelPressed();
    if (yes || no) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    if (!yes && !no) return;
    const Drop drop = std::move(*m_dropAsked);
    m_dropAsked.reset();
    if (yes) takeDrop(drop);
}

void App::takeDrop(const Drop& drop) {
    std::map<std::string, std::string> names; // of the dropped files, relative to assets/
    std::vector<std::string> given;
    int copied = 0, failed = 0;
    for (const std::string& file : drop.files) {
        std::string path = file;
        std::replace(path.begin(), path.end(), '\\', '/');
        const Imported in = importFile(pathOf(file), pathOf(assetsDir()));
        if (in.name.empty()) {
            ++failed;
            continue;
        }
        copied += in.copied;
        names[path] = in.name;
        given.push_back(path);
    }
    if (failed) notify(trf("%d file(s) could not be copied to assets/sounds", failed), true);
    if (given.empty()) return;
    if (copied) scanClips();
    const std::vector<ClipGroup> groups = groupClips(given);
    std::string done;
    if (drop.place == DropPlace::Event) {
        EventDef& e = m_file.events[static_cast<size_t>(m_selected)];
        const std::string holder = addHolder(e);
        std::vector<std::string> added;
        for (const ClipGroup& g : groups)
            for (const std::string& file : g.files) added.push_back(addClip(e, holder, names[file]));
        m_partPicks = std::move(added);
        done = trf("Added %d clip(s) to %s", static_cast<int>(given.size()), e.name.c_str());
    } else if (drop.place == DropPlace::Music) {
        MusicDef d;
        d.name = groups.front().name;
        const std::string wish = d.name;
        for (int i = 2; std::any_of(m_file.music.begin(), m_file.music.end(), [&](const MusicDef& o) { return o.name == d.name; }); ++i) d.name = wish + "_" + std::to_string(i);
        for (const std::string& file : given) d.stems.push_back({names[file], {}});
        done = trf("Made the music track %s", d.name.c_str());
        m_file.music.push_back(std::move(d));
        m_musicSelected = static_cast<int>(m_file.music.size()) - 1;
    } else {
        std::vector<std::string> made;
        for (const ClipGroup& g : groups) {
            EventDef e;
            e.name = g.name;
            for (int i = 2; std::any_of(m_file.events.begin(), m_file.events.end(), [&](const EventDef& o) { return o.name == e.name; }); ++i) e.name = g.name + "_" + std::to_string(i);
            e.folder = drop.folder;
            if (!drop.bus.empty()) e.bus = drop.bus;
            for (const std::string& file : g.files) e.clips.push_back({names[file], {}});
            made.push_back(e.name);
            m_file.events.push_back(std::move(e));
        }
        select(made.back());
        made.pop_back();
        done = trf("Made %d event(s)", static_cast<int>(made.size()) + 1);
        m_also = std::move(made);
    }
    if (copied) done += "\n" + trf("Copied %d file(s) to assets/sounds. Undo leaves the copies there.", copied);
    notify(std::move(done));
}

// ---------------------------------------------------------------- Clips rendered over

// The mixer decodes the whole file, also one it doesn't have open: a file cut off in the middle isn't taken
bool App::reread(const std::string& path) {
    if (m_audio) return m_mixer.reloadClip(path);
    if (!m_clipReader) {
        Desc d;
        d.noDevice = true;
        m_clipReader = std::make_unique<Mixer>();
        m_clipReader->init(d);
    }
    return m_clipReader->reloadClip(path);
}

void App::watchClips() {
    if (m_watchAt >= m_watched.size()) {
        if (m_time < m_watchNext) return;
        m_watchNext = m_time + 0.25;
        m_watchAt = 0;
        m_watched.clear();
        const auto add = [&](const ClipRef& c) { m_watched.push_back(c.name); };
        forEachFile(m_file, add);
        std::sort(m_watched.begin(), m_watched.end());
        m_watched.erase(std::unique(m_watched.begin(), m_watched.end()), m_watched.end());
        const auto unused = [this](const auto& s) { return !std::binary_search(m_watched.begin(), m_watched.end(), s.first); };
        std::erase_if(m_clipStates, unused);
        std::erase_if(m_unreadable, unused);
    }
    std::vector<std::string> again; // to tell the games about
    for (size_t looked = 0; m_watchAt < m_watched.size() && looked < 200; ++m_watchAt, ++looked) {
        const std::string& name = m_watched[m_watchAt];
        const std::filesystem::path p = pathOf(m_project) / "assets" / pathOf(name);
        std::error_code ec, es;
        const auto time = std::filesystem::last_write_time(p, ec);
        const uintmax_t size = std::filesystem::file_size(p, es);
        const bool there = !ec && !es;
        const auto [at, fresh] = m_clipStates.try_emplace(name);
        ClipState& s = at->second;
        if (fresh) {
            s = {.time = time, .size = size, .there = there};
            continue;
        }
        if (!there) { // another program may be putting a new one in its place
            if (s.there) s.there = false, s.since = -1.0;
            continue;
        }
        if (time != s.time || size != s.size || !s.there) { // still being written, perhaps
            s = {.time = time, .size = size, .there = true, .since = m_time, .first = s.since >= 0.0 ? s.first : m_time};
            continue;
        }
        if (s.since < 0.0 || m_time - s.since < 0.5) continue;
        const std::string path = utf8Of(p);
        if (!reread(path)) {
            if (m_time - s.first < 10.0) {
                s.since = m_time;
                continue;
            }
            mkkit::Notices& notice = m_unreadable[name];
            notice.clear();
            notice.add(trf("%s changed, but it can't be read", name.c_str()), true);
            s.since = -1.0;
            continue;
        }
        s.since = -1.0;
        m_unreadable.erase(name);
        if (const auto w = m_waves.find(path); w != m_waves.end() && !w->second.queued) w->second.checked = 0.0;
        std::erase_if(m_fines, [&](const Fine& f) { return f.wave.file == path; });
        again.push_back(name);
    }
    if (again.empty()) return;
    m_appliedText.clear(); // one that was missing plays now
    reloadInGames(again);
    notify(again.size() == 1 ? trf("%s was rendered again: this is the new one", again.front().c_str()) : trf("%d clips were rendered again: these are the new ones", static_cast<int>(again.size())));
}

} // namespace mkaudio::tool
