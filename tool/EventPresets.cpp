// Presets in App (App.h): their section in the Events panel, the Preset row of the event editor, what differs from the preset, and the summary of
// an event's parts (mkaudio/EventParts.h).
#include "App.h"
#include "AppShared.h"
#include "Strings.h"

#include <mkkit/Fonts.h>
#include <mkkit/Form.h>
#include <mkkit/List.h>
#include <mkkit/Style.h>

#include <imgui.h>

#include <algorithm>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace mkaudio::tool {
namespace form = mktool::form;

namespace {

// Everything an event holds, as text: the same text, the same event
std::string textOf(const EventDef& e) {
    EventFile one;
    one.events.push_back(e);
    return writeEvents(one);
}

// Whether the preset `name` is `ancestor` or made from it. A loop ends after every preset was seen
bool madeFrom(const EventFile& file, std::string name, const std::string& ancestor) {
    for (size_t i = 0; i <= file.presets.size() && !name.empty(); ++i) {
        if (name == ancestor) return true;
        const EventDef* p = findPreset(file, name);
        name = p ? p->base : std::string();
    }
    return false;
}

std::string freeName(const std::vector<EventDef>& taken, const std::string& wish) {
    const auto has = [&](const std::string& name) { return std::any_of(taken.begin(), taken.end(), [&](const EventDef& e) { return e.name == name; }); };
    if (!has(wish)) return wish;
    for (int n = 2;; ++n)
        if (std::string name = wish + "_" + std::to_string(n); !has(name)) return name;
}

// A message of changePreset or setBase in the tool's words, by its quoted names; one that isn't known here stays as it is
//   step: 'wood.volume' ignored: this event has no 'wood'
//   step: 'wood' of preset 'footstep' dropped: this event has its own 'wood'
std::string lostText(const std::string& message) {
    const size_t colon = message.find(": '");
    if (colon == std::string::npos) return message;
    const std::string who = message.substr(0, colon);
    std::vector<std::string> names;
    std::string words; // what is between them
    for (size_t at = colon + 2; at < message.size();) {
        const size_t open = message.find('\'', at), close = open == std::string::npos ? open : message.find('\'', open + 1);
        words += message.substr(at, open == std::string::npos ? open : open - at) + "'";
        if (close == std::string::npos) break;
        names.push_back(message.substr(open + 1, close - open - 1));
        at = close + 1;
    }
    if (names.size() == 2 && words == "' ignored: this event has no '") return trf("%s: %s (there is no %s any more)", who.c_str(), names[0].c_str(), names[1].c_str());
    if (names.size() == 3 && words == "' of preset ' dropped: this event has its own '")
        return trf("%s: %s of the preset %s (the event has a part with this name)", who.c_str(), names[0].c_str(), names[1].c_str());
    return message;
}

} // namespace

const char* containerText(Container c) {
    switch (c) {
    case Container::Random: return tr("random");
    case Container::Switch: return tr("switch");
    case Container::Blend: return tr("blend");
    case Container::Sequence: return tr("sequence");
    case Container::Shuffle: return tr("shuffle");
    case Container::Layer: return tr("all together");
    }
    return "";
}

int clipCount(const EventDef& e) {
    int count = 0;
    forEachClip(e, [&](const ClipRef&) { ++count; });
    return count;
}

const ClipRef* clipAt(const EventDef& e, size_t index) {
    if (!e.clips.empty()) return &e.clips[std::min(index, e.clips.size() - 1)];
    const ClipRef* first = nullptr;
    forEachClip(e, [&](const ClipRef& c) {
        if (!first) first = &c;
    });
    return first;
}

// ---------------------------------------------------------------- What differs from the preset

OwnFont::OwnFont(bool own) : m_on(own) {
    if (m_on) ImGui::PushFont(mkkit::fonts().semibold, 0.0f);
}
OwnFont::~OwnFont() {
    if (m_on) ImGui::PopFont();
}

// After an item that is bold: its menu. True when the preset's value is asked for
bool App::backMenu(const char* id, bool own, bool anyButton) {
    if (!own) return false;
    const std::string popup = std::string("back##") + id;
    if (ImGui::IsItemHovered() && (ImGui::IsMouseReleased(ImGuiMouseButton_Right) || (anyButton && ImGui::IsMouseReleased(ImGuiMouseButton_Left))))
        ImGui::OpenPopup(popup.c_str());
    if (!ImGui::BeginPopup(popup.c_str())) return false;
    const bool back = ImGui::MenuItem(tr("Back to the preset"));
    ImGui::EndPopup();
    return back;
}

float App::settingLabel(const char* name, const char* tooltip, bool own, bool& back) {
    if (!own) return form::label(name, tooltip);
    const std::string about = (tooltip ? std::string(tooltip) + "\n" : std::string()) + trf("Not as in the preset %s. A click here can take it back.", m_base->name.c_str());
    float width = 0.0f;
    {
        const OwnFont font(true);
        ImGui::PushStyleColor(ImGuiCol_TextDisabled, mkkit::textStrong()); // the color of names
        width = form::label(name, about.c_str());
        ImGui::PopStyleColor();
    }
    back = backMenu(name, true, true);
    ImGui::SetNextItemWidth(width); // the menu took it
    return width;
}

// ---------------------------------------------------------------- Editing

bool App::presetShown() const { return m_presetSelected >= 0 && m_presetSelected < static_cast<int>(m_file.presets.size()); }

void App::selectEvent(int index) {
    m_selected = index;
    m_presetSelected = -1;
}

void App::selectPreset(int index) {
    m_presetSelected = index;
    if (!presetShown()) return;
    m_presetsOpen = true;
    // The preview plays the selected event: one the preset changes, if there is one
    const std::string& name = m_file.presets[static_cast<size_t>(index)].name;
    const auto follows = [&](const EventDef& e) { return madeFrom(m_file, e.base, name); };
    if (eventSelected() && follows(m_file.events[static_cast<size_t>(m_selected)])) return;
    const auto first = std::find_if(m_file.events.begin(), m_file.events.end(), follows);
    if (first != m_file.events.end()) m_selected = static_cast<int>(first - m_file.events.begin());
}

const EventDef* App::baseOf(const EventDef& e, bool preset) const {
    if (e.base.empty() || (preset && madeFrom(m_file, e.base, e.name))) return nullptr;
    return findPreset(m_file, e.base);
}

// Draws an event or preset in the editor. A preset is drawn as a copy, and what changed in it reaches everything made from it
void App::editPreset(const std::function<void(EventDef&)>& draw) {
    const std::string name = m_file.presets[static_cast<size_t>(m_presetSelected)].name;
    EventDef edited = m_file.presets[static_cast<size_t>(m_presetSelected)];
    m_base = baseOf(edited, true);
    const std::string before = edited.name + textOf(edited);
    draw(edited);
    if (edited.name + textOf(edited) == before) return;
    // A drag starts from the same events each frame: an event with 0.8 of its own keeps it while the preset's value moves over 0.8
    if (!m_presetEdit) {
        m_presetEdit = PresetEdit{m_file.presets, m_file.events, name, {}, {}};
        EventFile same = m_file; // what doesn't fit already isn't news
        changePreset(same, name, EventDef(m_file.presets[static_cast<size_t>(m_presetSelected)]), &m_presetEdit->known);
    }
    EventFile next;
    next.presets = m_presetEdit->presets;
    next.events = m_presetEdit->events;
    std::vector<std::string> lost;
    if (!changePreset(next, m_presetEdit->name, edited, &lost)) {
        if (!ImGui::IsAnyItemActive()) notify(trf("Cannot change the preset %s", name.c_str()), true);
        return;
    }
    m_file.presets = std::move(next.presets);
    m_file.events = std::move(next.events);
    std::erase_if(lost, [this](const std::string& text) { return std::find(m_presetEdit->known.begin(), m_presetEdit->known.end(), text) != m_presetEdit->known.end(); });
    m_presetEdit->lost = std::move(lost);
}

void App::settlePreset() {
    if (!m_presetEdit || ImGui::IsAnyItemActive()) return;
    sayLost(m_presetEdit->lost);
    m_presetEdit.reset();
}

void App::sayLost(const std::vector<std::string>& lost) {
    if (lost.empty()) return;
    constexpr size_t kShown = 4;
    std::string text = tr("These don't fit together with the preset and are gone. Undo brings them back.");
    for (size_t i = 0; i < std::min(lost.size(), kShown); ++i) text += "\n" + lostText(lost[i]);
    if (lost.size() > kShown) text += "\n" + trf("and %d more", static_cast<int>(lost.size() - kShown));
    m_notices.warn(std::move(text));
}

void App::newPreset() {
    EventDef p;
    p.name = freeName(m_file.presets, "preset");
    m_file.presets.push_back(std::move(p));
    selectPreset(static_cast<int>(m_file.presets.size()) - 1);
}

void App::duplicatePreset() {
    if (!presetShown()) return;
    EventDef p = m_file.presets[static_cast<size_t>(m_presetSelected)];
    p.name = freeName(m_file.presets, p.name + "_copy");
    m_file.presets.insert(m_file.presets.begin() + m_presetSelected + 1, std::move(p));
    selectPreset(m_presetSelected + 1);
}

// What was made from it keeps its values, and goes on from the preset this one was made from
void App::deletePreset() {
    if (!presetShown()) return;
    const EventDef gone = m_file.presets[static_cast<size_t>(m_presetSelected)];
    const std::string base = baseOf(gone, true) ? gone.base : std::string();
    int kept = 0;
    for (EventDef& e : m_file.events)
        if (e.base == gone.name) {
            e.base = base;
            ++kept;
        }
    for (EventDef& p : m_file.presets)
        if (p.base == gone.name) p.base = base;
    m_file.presets.erase(m_file.presets.begin() + m_presetSelected);
    m_presetSelected = -1;
    if (kept) notify(trf("Deleted the preset %s. %d event(s) made from it keep their values.", gone.name.c_str(), kept));
}

// The settings of the event without what it plays: clips, parts and subtitle stay its own
void App::makePreset() {
    if (!eventSelected()) return;
    EventDef& e = m_file.events[static_cast<size_t>(m_selected)];
    const EventDef* base = baseOf(e, false);
    const EventDef from = base ? *base : EventDef{};
    EventDef p = e;
    p.name = freeName(m_file.presets, e.name);
    p.base = base ? base->name : std::string();
    p.clips = from.clips;
    p.weights = from.weights;
    p.nodes = from.nodes;
    p.markers = from.markers;
    p.length = from.length;
    p.loopStart = from.loopStart;
    p.subtitle = from.subtitle;
    if (std::any_of(p.curves.begin(), p.curves.end(), [](const CurveDef& c) { return c.target.find('.') != std::string::npos; })) p.curves = from.curves; // of its parts
    e.base = p.name;
    notify(trf("Made the preset %s. Other events can use it now.", p.name.c_str()));
    m_file.presets.push_back(std::move(p));
    m_presetsOpen = true;
}

void App::newEventFrom(const std::string& preset) {
    EventDef e;
    e.name = freeName(m_file.events, preset);
    setBase(m_file, e, preset);
    m_file.events.push_back(std::move(e));
    selectEvent(static_cast<int>(m_file.events.size()) - 1);
}

// The "Preset" row under the name
void App::drawPresetRow(EventDef& e, bool preset) {
    if (preset) {
        std::vector<int> users;
        for (int i = 0; i < static_cast<int>(m_file.events.size()); ++i)
            if (madeFrom(m_file, m_file.events[static_cast<size_t>(i)].base, m_file.presets[static_cast<size_t>(m_presetSelected)].name)) users.push_back(i);
        form::label(tr("Used by"), tr("A change here reaches these events, except where they have a value of their own"));
        ImGui::BeginDisabled(users.empty());
        if (ImGui::BeginCombo("##users", trf("%d event(s)", static_cast<int>(users.size())).c_str())) {
            for (const int i : users)
                if (ImGui::Selectable(m_file.events[static_cast<size_t>(i)].name.c_str())) m_after = [this, i] { selectEvent(i); };
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
    }
    const bool unknown = !e.base.empty() && !findPreset(m_file, e.base), loop = preset && !unknown && !e.base.empty() && !m_base;
    form::label(preset ? tr("Made from") : tr("Preset"), tr("Values it starts from. What you change here stays its own (bold), the rest follows the preset."));
    if (ImGui::BeginCombo("##base", e.base.empty() ? tr("none") : unknown ? trf("%s (missing)", e.base.c_str()).c_str() : e.base.c_str())) {
        std::optional<std::string> pick;
        if (ImGui::Selectable(tr("none"), e.base.empty())) pick = std::string();
        ImGui::SetItemTooltip("%s", tr("The values stay as they are"));
        for (const EventDef& p : m_file.presets) {
            if (preset && madeFrom(m_file, p.name, m_file.presets[static_cast<size_t>(m_presetSelected)].name)) continue; // it can't be made from itself
            if (ImGui::Selectable((p.name + "##preset").c_str(), e.base == p.name)) pick = p.name;
        }
        if (!preset || m_base) ImGui::Separator();
        if (!preset && ImGui::Selectable(tr("Make a preset from this event"))) m_after = [this] { makePreset(); };
        if (m_base && ImGui::Selectable((trf("Show the preset %s", e.base.c_str()) + "##show").c_str()))
            m_after = [this, index = static_cast<int>(m_base - m_file.presets.data())] { selectPreset(index); };
        ImGui::EndCombo();
        if (pick && *pick != e.base) {
            std::vector<std::string> lost;
            setBase(m_file, e, *pick, &lost);
            sayLost(lost);
            m_base = baseOf(e, preset);
        }
    }
    if (unknown || loop) {
        form::label("");
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(mkkit::warning(), "%s", trf(issueText(unknown ? Issue::UnknownPreset : Issue::PresetLoop), e.base.c_str()).c_str());
        ImGui::PopTextWrapPos();
    }
}

// The presets above the events in the Events panel, closed until one is looked at
void App::drawPresetList() {
    const int total = static_cast<int>(m_file.presets.size());
    if (!form::foldSection(tr("Presets"), total ? std::to_string(total).c_str() : tr("none"), m_presetsOpen)) {
        ImGui::Separator();
        return;
    }
    if (iconButton(kIconAdd, tr("New preset"), false, tr("Values several events share, e.g. the distance of every footstep"))) newPreset();
    ImGui::SameLine();
    ImGui::BeginDisabled(!presetShown());
    if (iconButton(kIconCopy, tr("Duplicate preset"))) duplicatePreset();
    ImGui::SameLine();
    if (iconButton(kIconRemove, tr("Delete preset"), false, tr("Events made from it keep their values"))) deletePreset();
    ImGui::EndDisabled();
    for (int i = 0; i < static_cast<int>(m_file.presets.size()); ++i) {
        const EventDef& p = m_file.presets[static_cast<size_t>(i)];
        if (m_filter[0] && p.name.find(m_filter) == std::string::npos) continue;
        const int users = static_cast<int>(std::count_if(m_file.events.begin(), m_file.events.end(), [&](const EventDef& e) { return madeFrom(m_file, e.base, p.name); }));
        const bool lost = !p.base.empty() && !baseOf(p, true);
        ImGui::PushID(i);
        const mkkit::ListRowResult row = mkkit::listRow({.id = "preset",
                                                         .name = p.name,
                                                         .detail = trf("%d event(s)", users) + (p.base.empty() ? std::string() : ", " + trf("made from %s", p.base.c_str())),
                                                         .state = lost ? std::string(tr("check its preset")) : std::string(),
                                                         .stateColor = mkkit::warning(),
                                                         .picture = {},
                                                         .selected = i == m_presetSelected});
        bool changed = false;
        if (row.clicked) selectPreset(i);
        if (ImGui::BeginPopupContextItem("##presetMenu")) {
            if (m_presetSelected != i) selectPreset(i);
            const std::string name = p.name;
            const auto item = [this](const char* glyph, const char* text) { return ImGui::MenuItem(iconFont ? (std::string(glyph) + "  " + text).c_str() : text); };
            if (item(kIconAdd, tr("New event from this preset"))) {
                newEventFrom(name);
                m_shell.dock.show("Event");
            }
            ImGui::Separator();
            if (item(kIconCopy, tr("Duplicate preset"))) duplicatePreset(), changed = true;
            if (item(kIconRemove, tr("Delete preset"))) deletePreset(), changed = true;
            ImGui::EndPopup();
        }
        ImGui::PopID();
        if (changed) break; // the list changed under us
    }
    ImGui::Separator();
}

// ---------------------------------------------------------------- Parts

// The groups, tracks and clips an event is made of, inside each other, to read and to hear
void App::drawParts(const EventDef& e) {
    std::vector<std::vector<size_t>> children(e.nodes.size() + 1); // 0: the event itself, and parts whose group is missing
    std::unordered_map<std::string_view, size_t> holders;
    for (size_t i = 0; i < e.nodes.size(); ++i)
        if (e.nodes[i].kind != NodeKind::Clip) holders.emplace(e.nodes[i].id, i + 1);
    for (size_t i = 0; i < e.nodes.size(); ++i) {
        const auto at = holders.find(e.nodes[i].in);
        children[at == holders.end() ? 0 : at->second].push_back(i);
    }
    std::vector<bool> drawn(e.nodes.size(), false);
    const float step = 20.0f * form::dpi();
    const auto clipRow = [&](const std::string& name, const std::string& detail, float indent) {
        const bool missing = resolveClip(name).empty();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent);
        clipButton(name);
        ImGui::SameLine();
        if (missing) ImGui::PushStyleColor(ImGuiCol_Text, mkkit::danger());
        form::fitText(((missing ? trf("%s (missing)", name.c_str()) : name) + detail).c_str(), ImGui::GetContentRegionAvail().x);
        if (missing) ImGui::PopStyleColor();
    };
    const std::function<void(size_t, int)> row = [&](size_t index, int depth) {
        if (drawn[index]) return;
        drawn[index] = true;
        const NodeDef& n = e.nodes[index];
        const float indent = static_cast<float>(std::min(depth, static_cast<int>(kMaxNesting))) * step;
        std::string detail;
        const auto add = [&](const std::string& text) { detail += (detail.empty() ? "  " : ", ") + text; };
        if (n.kind == NodeKind::Group) add(containerText(n.container));
        if (n.part == Part::Start) add(tr("at the start"));
        if (n.part == Part::End) add(tr("when it stops"));
        if (!n.when.empty()) add(trf("at %s", n.when.c_str()));
        if (n.at > 0.0f) add(trf("from %.2f s", static_cast<double>(n.at)));
        ImGui::PushID(static_cast<int>(index));
        if (n.kind == NodeKind::Clip) {
            clipRow(n.clip.name, detail, indent);
        } else {
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent);
            form::fitText(((n.kind == NodeKind::Track ? trf("Track %s", n.id.c_str()) : n.id) + detail).c_str(), ImGui::GetContentRegionAvail().x);
            for (size_t i = 0; i < n.clips.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                clipRow(n.clips[i].name, {}, indent + step);
                ImGui::PopID();
            }
        }
        ImGui::PopID();
        for (const size_t child : children[index + 1]) row(child, depth + 1);
    };
    for (const size_t i : children[0]) row(i, 0);
    for (size_t i = 0; i < e.nodes.size(); ++i) row(i, 0); // those inside each other in a circle

    std::string rest;
    const auto count = [&](size_t n, const char* text) {
        if (n) rest += (rest.empty() ? "" : ", ") + trf(text, static_cast<int>(n));
    };
    count(e.params.size(), trn("%d parameter(s)"));
    count(e.modulators.size(), trn("%d modulator(s)"));
    count(e.curves.size(), trn("%d curve(s)"));
    count(e.markers.size(), trn("%d marker(s)"));
    if (e.nodes.empty() && rest.empty()) return;
    if (!rest.empty()) form::labelText(tr("Also has"), rest.c_str());
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", tr("Parts are only shown here. Change them in sounds.events; what you edit in this window leaves them as they are."));
    ImGui::PopTextWrapPos();
}

} // namespace mkaudio::tool
