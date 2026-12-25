// Markers in App (App.h): their lists in the Event and the Music panel, adding one at the playhead, the Callbacks list of the Preview panel, which
// shows what the game would be told, and the header of names for game code.
#include "App.h"
#include "AppShared.h"
#include "Markers.h"
#include "Strings.h"

#include "mkaudio/Names.h"

#include <mkkit/Controls.h>
#include <mkkit/Form.h>
#include <mkkit/Style.h>

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace mkaudio::tool {
namespace form = mktool::form;

namespace {

constexpr size_t kCallbacks = 20;
constexpr const char* kHeaderFile = "headers.txt"; // in the user's folder: where the header of names of a project was written

float shortTime(double seconds) { return static_cast<float>(std::round(std::max(seconds, 0.0) * 1000.0) / 1000.0); }

const char* noticeText(NoticeKind k) {
    switch (k) {
    case NoticeKind::MusicStarted:
    case NoticeKind::Started: return tr("Started");
    case NoticeKind::MusicEnded:
    case NoticeKind::Ended: return tr("Ended");
    case NoticeKind::MusicMarker:
    case NoticeKind::Marker: return tr("Marker");
    case NoticeKind::MusicSection: return tr("Section");
    case NoticeKind::MusicBar: return tr("Bar");
    case NoticeKind::MusicBeat: return tr("Beat");
    }
    return "";
}

const char* reasonText(EndReason r) {
    switch (r) {
    case EndReason::Finished: return tr("Finished");
    case EndReason::Stopped: return tr("Stopped");
    case EndReason::Cut: return tr("Cut");
    case EndReason::Dropped: return tr("Dropped");
    }
    return "";
}

} // namespace

// ---------------------------------------------------------------- The playhead

// Where a marker of the event goes, in the seconds markers count
double App::playheadOf(const EventDef& e) const {
    if (presetShown()) return 0.0; // the deck is about the event
    const double at = m_sound.active && !m_sound.waiting ? m_sound.at : m_sound.start;
    if (m_sound.kind == DeckKind::Event) return m_sound.name == e.name ? at : 0.0;
    if (m_sound.kind != DeckKind::Clip) return 0.0;
    // One clip alone: where that is in the event
    std::optional<ClipSpan> found;
    const auto look = [&](const NodeDef& n) {
        if (!found && !n.clip.name.empty() && resolveClip(n.clip.name) == m_sound.name) found = spanOf(e, n);
    };
    const auto plain = [&](const std::vector<ClipRef>& clips, const std::string& in) {
        for (const ClipRef& c : clips) {
            NodeDef n;
            n.in = in;
            n.clip = c;
            look(n);
        }
    };
    plain(e.clips, {});
    for (const NodeDef& n : e.nodes) {
        if (n.kind == NodeKind::Clip) look(n);
        plain(n.clips, n.id);
    }
    return found ? found->inEvent(at) : 0.0;
}

double App::playheadOf(const MusicDef& d) const {
    if (m_music.name != d.name) return 0.0;
    return m_music.active && !m_music.waiting ? m_music.at : m_music.start;
}

bool App::canAddMarker() const {
    if (m_project.empty()) return false;
    if (m_musicFocused && m_musicSelected >= 0 && m_musicSelected < static_cast<int>(m_file.music.size())) return true;
    return eventSelected() && !presetShown() && !showsA() && m_also.empty();
}

// Exactly where it is, also in music: what is heard there may lie between two beats. A drag snaps it
void App::addMarkerAtPlayhead() {
    if (!canAddMarker()) return;
    std::string owner, name;
    double at = 0.0;
    if (m_musicFocused && m_musicSelected >= 0 && m_musicSelected < static_cast<int>(m_file.music.size())) {
        MusicDef& d = m_file.music[static_cast<size_t>(m_musicSelected)];
        owner = d.name, at = playheadOf(d), name = freeMarker(d, "marker");
        d.markers.push_back({name, shortTime(at)});
        showMarker("music", owner, name, false);
    } else {
        EventDef& e = m_file.events[static_cast<size_t>(m_selected)];
        owner = e.name, at = playheadOf(e), name = freeId(e, "marker");
        e.markers.push_back({name, shortTime(at)});
        showMarker("event", owner, name, false);
    }
    notify(trf("Added %s to %s at %.2f s", name.c_str(), owner.c_str(), at));
}

// ---------------------------------------------------------------- The lists

// Its row lights up for a moment. scroll: it also comes into view
void App::showMarker(const std::string& kind, const std::string& owner, const std::string& name, bool scroll) {
    m_markerShown = {.owner = kind + "/" + owner, .name = name, .until = m_time + 1.5, .open = true, .scroll = scroll};
}

// The section with its rows. Returns whether "Add marker" was pressed
bool App::drawMarkerSection(std::vector<MarkerDef>& markers, const std::vector<MarkerDef>* base, bool mixed, const std::string& owner,
                            const std::function<std::string(const std::string&)>& freeName) {
    const auto lit = [&](const std::string& name) { return m_markerShown.owner == owner && m_markerShown.name == name && m_time < m_markerShown.until; };
    if (m_markerShown.owner == owner && std::exchange(m_markerShown.open, false)) { // foldSection's own state (mkkit/Form.h)
        ImGui::PushID("fold");
        ImGui::GetStateStorage()->SetBool(ImGui::GetID(tr("Markers")), true);
        ImGui::PopID();
    }
    const bool ownAll = base && differs(&EventDef::markers, markers, *base);
    std::string summary;
    const std::vector<int> sorted = byTime(markers);
    for (const int i : sorted) summary += (summary.empty() ? "" : ", ") + markers[static_cast<size_t>(i)].name;
    bool shown = false;
    {
        const OwnFont font(ownAll);
        shown = form::foldSection(tr("Markers"), summary.empty() ? tr("none") : summary.c_str());
    }
    if (backMenu("markers", ownAll)) {
        markers = *base;
        return false;
    }
    if (!shown) return false;

    // While a value is dragged or typed the rows keep their places
    MarkerRows& rows = m_markerRows[owner.rfind("music/", 0) == 0 ? 1 : 0];
    if (rows.owner != owner || rows.order.size() != markers.size() || !ImGui::IsAnyItemActive()) rows = {owner, sorted};

    ImGui::PushID("markerRows");
    if (mixed) {
        ImGui::TextDisabled("%s", tr("(mixed)"));
        ImGui::SetItemTooltip("%s", trf("Shown as in %s. A change goes to each of them that has the same one.", owner.substr(owner.find('/') + 1).c_str()).c_str());
    }
    if (markers.empty()) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("%s", tr("A named time. The game is told when the sound passes it (audio.listen)."));
        ImGui::PopTextWrapPos();
    }
    const float d = form::dpi(), gap = ImGui::GetStyle().ItemSpacing.x, square = ImGui::GetFrameHeight();
    int removed = -1;
    for (const int i : rows.order) {
        MarkerDef& m = markers[static_cast<size_t>(i)];
        const MarkerDef* const was = named(base, m.name);
        ImGui::PushID(i);
        const ImVec2 min = ImGui::GetCursorScreenPos();
        const float width = std::min(ImGui::GetContentRegionAvail().x, 420.0f * d), time = std::min(110.0f * d, width * 0.35f);
        {
            const OwnFont font(base && (!was || was->at != m.at));
            ImGui::SetNextItemWidth(std::max(width - time - square - gap * 2.0f, 40.0f * d));
            partName(m.name, [&](const std::string& n) { return freeName(n) == n; }, owner.rfind("music/", 0) == 0);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(time);
            if (ImGui::DragFloat("##at", &m.at, 0.005f, 0.0f, 3600.0f, "%.3f s", ImGuiSliderFlags_AlwaysClamp)) dragged(m.at, 1.0f);
        }
        if (backMenu("at", was && was->at != m.at)) m.at = was->at;
        ImGui::SameLine();
        if (iconButton(kIconRemove, tr("Remove"))) removed = i;
        if (lit(m.name)) {
            ImGui::GetWindowDrawList()->AddRect(ImVec2(min.x - 2.0f * d, min.y - 2.0f * d), ImVec2(min.x + width + 2.0f * d, min.y + square + 2.0f * d), ImGui::GetColorU32(mkkit::accent()), 4.0f * d, 0,
                                                1.5f * d);
            if (std::exchange(m_markerShown.scroll, false)) ImGui::SetScrollHereY(0.5f);
        }
        ImGui::PopID();
    }
    if (removed >= 0) markers.erase(markers.begin() + removed);
    const bool add = ImGui::Button(tr("Add marker"));
    const std::string key = m_shell.commands.shortcutOf("Add marker at the playhead");
    ImGui::SetItemTooltip("%s", (tr("At the playhead") + (key.empty() ? std::string() : " (" + key + ")")).c_str());
    ImGui::PopID();
    return add;
}

void App::drawEventMarkers(EventDef& e) {
    const bool mixed = std::any_of(m_others.begin(), m_others.end(), [&](const EventDef* o) { return differs(&EventDef::markers, e.markers, o->markers); });
    if (!drawMarkerSection(e.markers, m_base ? &m_base->markers : nullptr, mixed, (presetShown() ? "preset/" : "event/") + e.name, [&](const std::string& wish) { return freeId(e, wish); })) return;
    const std::string name = freeId(e, "marker");
    e.markers.push_back({name, shortTime(playheadOf(e))});
    showMarker(presetShown() ? "preset" : "event", e.name, name, false);
}

void App::drawMusicMarkers(size_t index) {
    MusicDef& d = m_file.music[index];
    const std::vector<MarkerDef> before = d.markers;
    const bool add = drawMarkerSection(d.markers, nullptr, false, "music/" + d.name, [&](const std::string& wish) { return freeMarker(d, wish); });
    if (before.size() == d.markers.size())
        for (size_t i = 0; i < before.size(); ++i)
            if (before[i].name != d.markers[i].name) renameMarker(m_file.music, index, before[i].name, std::string(d.markers[i].name)); // jumps and transitions name it
    if (!add) return;
    const std::string name = freeMarker(d, "marker");
    d.markers.push_back({name, shortTime(playheadOf(d))});
    showMarker("music", d.name, name, false);
}

// ---------------------------------------------------------------- Callbacks

// What a listener of the game hears, the newest first. It listens only while the section is open and in sight
void App::drawCallbacks() {
    if (!form::foldSection(tr("Callbacks"), tr("off")) || ImGui::GetCurrentWindow()->SkipItems) return;
    m_callbacksShown = true;
    mkkit::checkbox(tr("Beats and bars"), &m_callbackBeats);
    if (m_callbacks.empty()) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("%s", tr("Play something: what the game would be told comes here."));
        ImGui::PopTextWrapPos();
    }
    if (m_callbacks.empty() || !ImGui::BeginTable("##callbacks", 3, ImGuiTableFlags_SizingStretchProp)) return;
    ImGui::TableSetupColumn("kind", ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableSetupColumn("what", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("when", ImGuiTableColumnFlags_WidthFixed);
    for (const auto& [time, n] : m_callbacks) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(noticeText(n.kind));
        ImGui::TableNextColumn();
        std::string text = n.name.empty() ? std::string(tr("clip alone")) : n.name.substr(0, n.name.find(kCopyMark)); // playFile has no name; a soundboard row may play a copy
        if (n.kind == NoticeKind::Marker || n.kind == NoticeKind::MusicMarker || n.kind == NoticeKind::MusicSection) text += ": " + n.marker;
        if (n.kind == NoticeKind::Ended || n.kind == NoticeKind::MusicEnded) text += ": " + std::string(reasonText(n.reason));
        if (n.kind == NoticeKind::MusicBar || n.kind == NoticeKind::MusicBeat) text += ": " + std::to_string(n.bar + 1) + (n.kind == NoticeKind::MusicBeat ? "." + std::to_string(n.beat + 1) : std::string());
        form::fitText(text.c_str(), ImGui::GetContentRegionAvail().x);
        ImGui::TableNextColumn();
        ImGui::TextDisabled("%s", trf("%.1f s ago", std::max(m_time - time, 0.0)).c_str());
    }
    ImGui::EndTable();
}

void App::updateCallbacks() {
    uint32_t kinds = 0;
    if (std::exchange(m_callbacksShown, false) && m_audio) {
        for (const NoticeKind k : {NoticeKind::MusicEnded, NoticeKind::MusicStarted, NoticeKind::MusicSection, NoticeKind::MusicMarker, NoticeKind::Started, NoticeKind::Marker, NoticeKind::Ended}) kinds |= noticeBit(k);
        if (m_callbackBeats) kinds |= noticeBit(NoticeKind::MusicBar) | noticeBit(NoticeKind::MusicBeat);
    }
    if (kinds == m_callbackKinds) return;
    stopCallbacks();
    if (!kinds) {
        m_callbacks.clear();
        return;
    }
    m_callbackKinds = kinds;
    m_callbackListener = m_mixer.listen(kinds, std::string_view(), [this](const Notice& n) {
        m_callbacks.emplace_front(m_time, n);
        if (m_callbacks.size() > kCallbacks) m_callbacks.pop_back();
    });
}

// The listener holds this App: it goes before that does (App::shutdown)
void App::stopCallbacks() {
    if (m_callbackKinds) m_mixer.unlisten(m_callbackListener);
    m_callbackKinds = m_callbackListener = 0;
}

// ---------------------------------------------------------------- The header of names

void App::headerDialog() {
    if (m_project.empty()) return;
    std::string start;
    if (!m_userDir.empty())
        if (const auto lines = kept(kHeaderFile))
            for (const std::string& line : *lines)
                if (line.rfind("file ", 0) == 0) start = line.substr(5);
    if (start.empty()) start = utf8Of(pathOf(m_project) / "mealkit_sounds.h");
    static const SDL_DialogFileFilter filters[] = {{"C++", "h;hpp"}};
    SDL_ShowSaveFileDialog(
        [](void* user, const char* const* files, int) {
            if (!files || !files[0]) return;
            App& app = *static_cast<App*>(user);
            std::lock_guard<std::mutex> lock(app.m_pendingMutex);
            app.m_pendingHeader = files[0];
        },
        this, static_cast<SDL_Window*>(window), filters, 1, start.c_str());
}

void App::writeNames(const std::string& path) {
    std::filesystem::path target = pathOf(path);
    if (!target.has_extension()) target += ".h";
    const std::string name = utf8Of(target);
    if (!writeHeader(target, namesHeader(m_file))) {
        notify(trf("Cannot write %s", name.c_str()), true);
        return;
    }
    notify(dirty() ? trf("Wrote %s, with the names of unsaved edits too", name.c_str()) : trf("Wrote %s", name.c_str()));
    if (!m_userDir.empty()) keep(kHeaderFile, {"file " + name});
}

} // namespace mkaudio::tool
