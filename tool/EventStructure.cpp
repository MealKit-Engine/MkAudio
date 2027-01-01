// What an event plays in App (App.h): the Clips section of the event editor, a tree of clips, groups and tracks that can be dragged.
// The changes themselves are in Structure.h. They run once the tree is drawn (m_partOp), since they move what is being drawn.
#include "App.h"
#include "EffectEditor.h"
#include "AppShared.h"
#include "Strings.h"
#include "Structure.h"
#include "SynthEdit.h"

#include <mkkit/Controls.h>
#include <mkkit/Form.h>
#include <mkkit/Style.h>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>

namespace mkaudio::tool {
namespace form = mktool::form;
using mkkit::checkbox;

namespace {

constexpr const char* kPayload = "audio-part";
constexpr Container kContainers[] = {Container::Random, Container::Shuffle, Container::Sequence, Container::Switch, Container::Blend, Container::Layer};

const char* containerAbout(Container c) {
    switch (c) {
    case Container::Random: return tr("one clip at random, never the same twice");
    case Container::Switch: return tr("the parameter picks clip 0, 1, 2...");
    case Container::Blend: return tr("all clips crossfaded along the parameter");
    case Container::Sequence: return tr("the clips in order, one each time it plays");
    case Container::Shuffle: return tr("every clip once in random order, then again");
    case Container::Layer: return tr("every clip at the same time");
    }
    return "";
}

bool containerCombo(Container& c) {
    const Container before = c;
    if (ImGui::BeginCombo("##container", containerText(c))) {
        for (const Container o : kContainers) {
            if (ImGui::Selectable(containerText(o), o == c)) c = o;
            ImGui::SetItemTooltip("%s", containerAbout(o));
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("%s", containerAbout(c));
    return c != before;
}

const char* partText(Part p) { return p == Part::Start ? tr("at the start, before the rest") : p == Part::End ? tr("when the game stops it") : tr("while it plays"); }

bool picksByParam(Container c) { return c == Container::Switch || c == Container::Blend; }

std::string fileOf(const std::string& path) { return path.substr(path.find_last_of('/') == std::string::npos ? 0 : path.find_last_of('/') + 1); }

// 0..1 as percent
bool percent(const char* id, float& v) {
    float p = v * 100.0f;
    if (!form::slider(id, &p, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp)) return false;
    v = p / 100.0f;
    return true;
}

} // namespace

// ---------------------------------------------------------------- What is selected

// Selected and open parts by key: they follow when a plain list becomes parts
std::vector<std::string*> App::heldParts() {
    std::vector<std::string*> keys{&m_partOpen};
    for (std::string& key : m_partPicks) keys.push_back(&key);
    return keys;
}

bool App::partPicked(const std::string& key) const { return std::find(m_partPicks.begin(), m_partPicks.end(), key) != m_partPicks.end(); }

void App::pickPart(const std::string& key, bool add) {
    if (!add) m_partPicks = {key};
    else if (partPicked(key)) std::erase(m_partPicks, key);
    else m_partPicks.push_back(key);
}

// Parts of another event or preset mean nothing here
void App::checkParts(const EventDef& e) {
    const int shown = presetShown() ? -2 - m_presetSelected : m_selected;
    if (std::exchange(m_partsFor, shown) != shown) {
        m_partPicks.clear();
        m_partOpen.clear();
    }
    std::erase_if(m_partPicks, [&](const std::string& key) { return !hasPart(e, key); });
}

void App::runPartOp(EventDef& e) {
    const auto op = std::exchange(m_partOp, nullptr);
    if (!op) return;
    const bool before = comesRound(e);
    op(e);
    if (!before && keepLoops(e)) notify(tr("Each clip loops by itself now, so the event sounds as before. With Loop on, all of it comes round together."));
}

// Delete takes the selected parts away, in the panel that has the focus
void App::deletePartsKey() {
    if (!m_partPicks.empty() && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::IsAnyItemActive() && !ImGui::GetIO().WantTextInput &&
        !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup) && ImGui::IsKeyPressed(ImGuiKey_Delete, false))
        m_partOp = [this](EventDef& e) { removeParts(e, m_partPicks); };
}

void App::removeParts(EventDef& e, std::vector<std::string> keys) {
    std::sort(keys.begin(), keys.end(), [&](const std::string& a, const std::string& b) { return indexOf(e, a) > indexOf(e, b); }); // plain clips are named by their place
    for (const std::string& key : keys)
        if (hasPart(e, key)) removePart(e, key);
    m_partPicks.clear();
    if (!hasPart(e, m_partOpen) || m_partOpen.find('/') != std::string::npos) m_partOpen.clear();
}

void App::moveParts(EventDef& e, std::vector<std::string> keys, const std::string& holder, size_t index, Part part) {
    std::sort(keys.begin(), keys.end(), [&](const std::string& a, const std::string& b) {
        const std::string ha = holderOf(e, a), hb = holderOf(e, b);
        return ha != hb ? ha < hb : indexOf(e, a) < indexOf(e, b);
    });
    std::vector<std::string*> keep = heldParts();
    std::vector<std::string> lists; // that became parts only to be moved
    if (keys.size() > 1) {
        for (std::string& key : keys) keep.push_back(&key);
        for (std::string& key : keys) {
            const PartKey k = parseKey(key);
            if (k.id.empty() && std::find(lists.begin(), lists.end(), k.holder) == lists.end()) lists.push_back(k.holder);
            key = nodeOf(e, key, keep);
        }
    }
    std::vector<std::string> moved;
    for (const std::string& key : keys) {
        const bool plain = key.find('/') != std::string::npos;
        const std::string now = movePart(e, key, holder, index, part, keep);
        if (now.empty()) continue;
        if (m_partOpen == key) m_partOpen = now;
        else if (plain && m_partOpen.find('/') != std::string::npos) m_partOpen.clear(); // its place may mean another clip
        index = indexOf(e, now) + 1;
        moved.push_back(now);
    }
    if (!lists.empty() && part == Part::Body && m_partOpen.empty()) { // plain lists again where nothing needs parts
        lists.push_back(holder);
        for (const std::string& list : lists)
            if (list.empty() || findNode(e, list)) compactClips(e, list);
        std::erase_if(moved, [&](const std::string& key) { return !hasPart(e, key); });
    }
    m_partPicks = std::move(moved);
}

// Where a new clip goes: into the selected group or track, beside the selected clip, else the event, or its last track
std::string App::addHolder(const EventDef& e) const {
    if (m_partPicks.size() == 1) {
        const PartKey k = parseKey(m_partPicks.front());
        const NodeDef* n = k.id.empty() ? nullptr : findNode(e, k.id);
        return n && holdsParts(n->kind) ? n->id : holderOf(e, m_partPicks.front());
    }
    std::string track;
    for (const NodeDef& n : e.nodes)
        if (n.kind == NodeKind::Track) track = n.id;
    return track;
}

// The clip of the playing sound that is this part (node: a clip part, or the holder of a plain clip); null: it doesn't play now
const PartInfo* App::partNow(const EventDef& e, const std::string& node, const std::string& clip) const {
    if (presetShown() || !m_sound.active || m_sound.kind != DeckKind::Event || m_sound.name != e.name) return nullptr;
    const auto at = std::find_if(m_parts.begin(), m_parts.end(), [&](const PartInfo& p) { return !p.waiting && p.node == node && p.clip == clip; });
    return at == m_parts.end() ? nullptr : &*at;
}

bool App::partPlays(const EventDef& e, const std::string& id) const {
    if (presetShown() || !m_sound.active || m_sound.kind != DeckKind::Event || m_sound.name != e.name) return false;
    return std::any_of(m_parts.begin(), m_parts.end(), [&](const PartInfo& p) { return !p.waiting && !p.node.empty() && isInside(e, p.node, id); });
}

// ---------------------------------------------------------------- The section

void App::drawClips(EventDef& e) {
    checkParts(e);
    deletePartsKey();
    {
        const auto same = [](const ClipRef& a, const ClipRef& b) { return a.name == b.name; };
        const bool ownClips = m_base && (e.weights != m_base->weights || !std::equal(e.clips.begin(), e.clips.end(), m_base->clips.begin(), m_base->clips.end(), same) ||
                                         differs(&EventDef::nodes, e.nodes, m_base->nodes));
        {
            const OwnFont font(ownClips);
            ImGui::BeginGroup();
            form::section(tr("Clips"));
            ImGui::EndGroup();
        }
        if (backMenu("clips", ownClips, true)) {
            e.clips = m_base->clips;
            e.weights = m_base->weights;
            e.nodes = m_base->nodes;
        }
    }
    const std::vector<size_t> root = childNodes(e, {});
    size_t body = e.clips.size();
    bool ends = false;
    for (const size_t i : root) {
        const NodeDef& n = e.nodes[i];
        if (n.part != Part::Body) ends = true;
        else if (n.kind != NodeKind::Track) ++body;
    }
    if (body > 1 || e.container != Container::Random || own(e, &EventDef::container)) { // with one clip there is nothing to choose
        setting(e, tr("Container"), nullptr, &EventDef::container);
        containerCombo(e.container);
        if (picksByParam(e.container)) drawDriver(e, nullptr);
        if (e.container == Container::Random && body > 1) {
            setting(e, tr("Don't repeat"), tr("Random: this many of the last clips aren't picked again"), &EventDef::avoid);
            int avoid = static_cast<int>(e.avoid);
            if (form::slider("##avoid", &avoid, 0, std::max(static_cast<int>(body) - 1, 1), avoid > 0 ? tr("the last %d") : tr("may repeat"))) e.avoid = static_cast<uint32_t>(avoid);
        }
    }

    ImGui::PushID("parts");
    const auto rows = [&](Part part) {
        if (part == Part::Body)
            for (size_t i = 0; i < e.clips.size(); ++i) drawPart(e, plainKey({}, i), 0);
        for (const size_t i : root)
            if (e.nodes[i].part == part) drawPart(e, e.nodes[i].id, 0);
    };
    if (ends) {
        for (const Part part : {Part::Start, Part::Body, Part::End}) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", part == Part::Start ? tr("Start") : part == Part::End ? tr("End") : tr("Sustain"));
            ImGui::SetItemTooltip("%s", partText(part));
            dropPart(e, {}, e.clips.size() + root.size(), part, ImGui::GetItemRectMax().y);
            rows(part);
        }
    } else {
        rows(Part::Body);
    }
    ImGui::PopID();

    // ---- Add
    ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x, form::kValueWidth * form::dpi()));
    m_offerImport = !presetShown() && m_also.empty(); // only here: a file imported from outside goes to the selected event
    if (const std::string file = clipCombo("##addclip", tr("+ Add clip from assets/")); !file.empty())
        m_partOp = [this, file](EventDef& event) { m_partPicks = {addClip(event, addHolder(event), file)}; };
    m_offerImport = false;
    dropPart(e, {}, e.clips.size() + root.size(), Part::Body, ImGui::GetItemRectMin().y);
    if (ImGui::Button(tr("Add event"))) ImGui::OpenPopup("##addEvent");
    ImGui::SetItemTooltip("%s", tr("Another event where a clip would be: one of several events at random, or one at its time on the timeline"));
    if (ImGui::BeginPopup("##addEvent")) {
        for (const EventDef& o : m_file.events)
            if (o.name != e.name && ImGui::Selectable(o.name.c_str()))
                m_partOp = [this, file = std::string(kEventClip) + o.name](EventDef& event) { m_partPicks = {addClip(event, addHolder(event), file)}; };
        ImGui::EndPopup();
    }
    form::sameLineIfFits(ImGui::CalcTextSize(tr("Sound without a file")).x + ImGui::GetStyle().FramePadding.x * 2.0f);
    if (ImGui::Button(tr("Sound without a file"))) ImGui::OpenPopup("##addSynth");
    ImGui::SetItemTooltip("%s", tr("Wind, engines and the clicks of a menu, made while they play. Parameters can move them"));
    if (ImGui::BeginPopup("##addSynth")) {
        SynthDef picked;
        std::string wish;
        if (synthMenu(picked, wish)) addSynthTo(addHolder(e), picked, wish);
        ImGui::EndPopup();
    }
    form::sameLineIfFits(ImGui::CalcTextSize(tr("Add group")).x + ImGui::GetStyle().FramePadding.x * 2.0f);
    if (ImGui::Button(tr("Add group"))) m_partOp = [this](EventDef& event) {
        const std::string near = m_partPicks.size() == 1 ? holderOf(event, m_partPicks.front()) : addHolder(event);
        m_partOpen = addGroup(event, depthOf(event, near) < kMaxNesting ? near : std::string(), NodeKind::Group, "group");
        m_partPicks = {m_partOpen};
    };
    ImGui::SetItemTooltip("%s", tr("Clips that are picked from by themselves, e.g. a random one of the wood steps inside a switch. Drag clips into it."));
    const auto button = [](const char* text) {
        form::sameLineIfFits(ImGui::CalcTextSize(text).x + ImGui::GetStyle().FramePadding.x * 2.0f);
        return ImGui::Button(text);
    };
    if (m_partPicks.size() > 1) {
        ImGui::BeginDisabled(!canGroup(e, m_partPicks));
        if (button(tr("Group these"))) groupPicks();
        ImGui::EndDisabled();
    }
    if (!hasTimeline(e)) {
        if (button(tr("Use a timeline"))) {
            m_partOp = [this](EventDef& event) {
                useTimeline(event);
                m_partPicks.clear();
                m_partOpen.clear();
            };
            m_shell.dock.show("Timeline");
        }
        ImGui::SetItemTooltip("%s", tr("Clips at times on tracks, side by side. What plays now goes onto the first track and sounds the same."));
    } else if (!m_timelineShown) {
        if (button(tr("Show the timeline"))) m_shell.dock.show("Timeline");
    }
    runPartOp(e);
}

void App::groupPicks() {
    m_partOp = [this](EventDef& e) {
        const std::string group = groupParts(e, m_partPicks);
        if (group.empty()) return;
        m_partPicks = {group};
        m_partOpen = group;
    };
}

// Lets a dragged part fall on the item just drawn: it goes before the index-th of that holder. y: where the line shows
void App::dropPart(const EventDef& e, const std::string& holder, size_t index, Part part, float y, bool inside) {
    const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    if (!ImGui::BeginDragDropTarget()) return;
    if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kPayload, ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
        const std::string key(static_cast<const char*>(p->Data), static_cast<size_t>(p->DataSize));
        const std::vector<std::string> keys = partPicked(key) ? m_partPicks : std::vector<std::string>{key};
        if (std::all_of(keys.begin(), keys.end(), [&](const std::string& k) { return canMove(e, k, holder); })) {
            const float right = std::max(max.x, min.x + ImGui::GetContentRegionAvail().x), d = form::dpi();
            ImDrawList* draw = ImGui::GetWindowDrawList();
            if (inside) draw->AddRect(min, ImVec2(right, max.y), ImGui::GetColorU32(mkkit::accent()), 4.0f * d, 0, 2.0f * d);
            else draw->AddRectFilled(ImVec2(min.x, y - d), ImVec2(right, y + d), ImGui::GetColorU32(mkkit::accent()));
            if (p->IsDelivery()) m_partOp = [this, keys, holder, index, part](EventDef& event) { moveParts(event, keys, holder, index, part); };
        }
    }
    ImGui::EndDragDropTarget();
}

// ---------------------------------------------------------------- Rows

// One part: what it is on a line, the waveform of a clip or what is inside a group below it
void App::drawPart(EventDef& e, const std::string& key, int depth) {
    const PartKey k = parseKey(key);
    const NodeDef* n = k.id.empty() ? nullptr : findNode(e, k.id);
    if ((k.id.empty() && k.index >= plainCount(e, k.holder)) || (!k.id.empty() && !n) || depth > static_cast<int>(kMaxNesting) + 1) return;
    const std::string clip = n ? n->clip.name : (*plainClips(e, k.holder))[k.index].name, holder = holderOf(e, key);
    const bool isClip = !n || n->kind == NodeKind::Clip, synth = isSynth(n), leaf = isClip || synth, event = isClip && clip.starts_with(kEventClip), // another event in the place of a file
               missing = (isClip && !event && resolveClip(clip).empty()) || (event && std::none_of(m_file.events.begin(), m_file.events.end(), [&](const EventDef& o) { return o.name == clip.substr(kEventClip.size()); })) || (synth && !n->synth.other.empty());
    const Part part = n ? n->part : Part::Body;
    const Container in = containerOf(e, holder);
    const size_t place = indexOf(e, key), siblings = plainCount(e, holder) + childNodes(e, holder).size();
    const float d = form::dpi(), gap = ImGui::GetStyle().ItemSpacing.x, square = ImGui::GetFrameHeight();
    const float step = std::min(16.0f * d, ImGui::GetContentRegionAvail().x * 0.05f);
    ImGui::PushID(static_cast<int>(place)); // by place: a clip that gets its first setting becomes a part, and the drag that did it goes on
    if (depth) ImGui::Indent(step);

    // ---- Hear it, or open and close it
    ImGuiStorage& store = *ImGui::GetStateStorage();
    const ImGuiID foldId = ImGui::GetID("closed");
    bool closed = store.GetBool(foldId);
    if (event) {
        ImGui::Dummy(ImVec2(square, square));
    } else if (isClip) {
        clipButton(clip);
    } else if (synth) {
        synthButton(n->synth);
    } else {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##fold", ImVec2(square, square))) store.SetBool(foldId, closed = !closed);
        ImGui::RenderArrow(ImGui::GetWindowDrawList(), ImVec2(at.x + (square - ImGui::GetFontSize()) * 0.5f, at.y + (square - ImGui::GetFontSize()) * 0.5f),
                           ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_Text : ImGuiCol_TextDisabled), closed ? ImGuiDir_Right : ImGuiDir_Down);
    }
    ImGui::SameLine();

    // ---- Name, and in dim text what isn't as usual
    std::string name = event ? trf(missing ? "Event: %s (missing)" : "Event: %s", clip.substr(kEventClip.size()).c_str()) : isClip ? missing ? trf("%s (missing)", clip.c_str()) : depth ? fileOf(clip) : clip : n->id, detail;
    const auto add = [&](const std::string& text) { detail += (detail.empty() ? "" : ", ") + text; };
    const std::string when = n ? n->when : std::string();
    if (part == Part::Body && in == Container::Switch) name = (when.empty() ? std::to_string(place) : when) + "  " + name;
    else if (part == Part::Body && in == Container::Blend && !when.empty()) name = when + "  " + name;
    if (n) {
        if (synth) add(synthText(n->synth));
        if (n->kind == NodeKind::Group) add(containerText(n->container));
        if (n->kind == NodeKind::Track) add(tr("track"));
        if (usesAt(e, *n) && n->at > 0.0f) add(trf("from %.2f s", static_cast<double>(n->at)));
        if (n->chance != 1.0f && n->kind != NodeKind::Track) add(mkkit::format("%.0f%%", static_cast<double>(n->chance) * 100.0));
        if (n->volume != 1.0f) add(volumeText(n->volume));
        if (n->loop) add(tr("loops"));
    }
    size_t others = plainCount(e, holder); // to choose from
    for (const size_t i : childNodes(e, holder)) others += e.nodes[i].part == Part::Body && e.nodes[i].kind != NodeKind::Track;
    const bool weighted = in == Container::Random && others > 1 && part == Part::Body && !isTrack(e, holder) && (!n || n->kind != NodeKind::Track);
    const float weightWidth = 64.0f * d, avail = ImGui::GetContentRegionAvail().x;
    const bool weightHere = weighted && avail > 260.0f * d, removeHere = avail > 150.0f * d; // else in the settings, and in the menu
    const float actions = (square + gap) * ((leaf ? 1.0f : 2.0f) + (removeHere ? 1.0f : 0.0f)) + (weightHere ? weightWidth + gap : 0.0f);
    const float width = std::max(avail - actions, 20.0f * d);
    const ImVec2 min = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("##row", ImVec2(width, square))) pickPart(key, ImGui::GetIO().KeyCtrl);
    const ImVec2 max = ImGui::GetItemRectMax();
    const bool plays = synth ? partNow(e, n->id, synthClip(n->id)) != nullptr : isClip ? partNow(e, n ? n->id : holder, clip) != nullptr : partPlays(e, n->id);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (partPicked(key)) draw->AddRectFilled(min, max, ImGui::GetColorU32(ImGuiCol_Header), 4.0f * d);
    else if (ImGui::IsItemHovered()) draw->AddRectFilled(min, max, ImGui::GetColorU32(ImGuiCol_HeaderHovered), 4.0f * d);
    if (plays) mkkit::selectionBar(min, max);
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) m_partOpen = m_partOpen == key ? std::string() : key;
    const NodeDef* base = n && m_base ? findNode(*m_base, n->id) : nullptr;
    {
        const OwnFont font(m_base && n && (!base || differs(&EventDef::nodes, {*n}, {*base})));
        const float text = min.x + 5.0f * d, y = min.y + ImGui::GetStyle().FramePadding.y, nameWidth = ImGui::CalcTextSize(name.c_str()).x;
        ImGui::PushStyleColor(ImGuiCol_Text, missing ? mkkit::danger() : ImGui::GetStyleColorVec4(ImGuiCol_Text));
        ImGui::RenderTextEllipsis(draw, ImVec2(text, y), max, max.x, name.c_str(), nullptr, nullptr);
        ImGui::PopStyleColor();
        const float left = text + nameWidth + gap;
        if (!detail.empty() && left < max.x - 12.0f * d) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::RenderTextEllipsis(draw, ImVec2(left, y), max, max.x, detail.c_str(), nullptr, nullptr);
            ImGui::PopStyleColor();
        }
        if (text + nameWidth + (detail.empty() ? 0.0f : gap + ImGui::CalcTextSize(detail.c_str()).x) > max.x || (isClip && depth))
            ImGui::SetItemTooltip("%s", ((isClip ? clip : name) + (detail.empty() ? "" : "\n" + detail)).c_str());
    }
    if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoHoldToOpenOthers)) {
        ImGui::SetDragDropPayload(kPayload, key.data(), key.size());
        const bool many = partPicked(key) && m_partPicks.size() > 1;
        ImGui::TextUnformatted(many ? trf("%d parts", static_cast<int>(m_partPicks.size())).c_str() : name.c_str());
        ImGui::EndDragDropSource();
    }
    // Upper part of the row: before it. Lower: after it. A group takes in the middle, and all of its lower part while it is open
    const float at = (ImGui::GetIO().MousePos.y - min.y) / std::max(max.y - min.y, 1.0f);
    if (!leaf && at > 0.25f && (at < 0.75f || !closed)) dropPart(e, n->id, plainCount(e, n->id) + childNodes(e, n->id).size(), Part::Body, max.y, true);
    else if (at < 0.5f) dropPart(e, holder, place, part, min.y);
    else dropPart(e, holder, place + 1, part, max.y);
    drawPartMenu(e, key);

    // ---- Actions at the right end
    if (weightHere) {
        std::vector<float>& weights = plainWeights(e, holder);
        float weight = n ? n->weight : k.index < weights.size() ? weights[k.index] : 1.0f;
        ImGui::SameLine();
        ImGui::SetNextItemWidth(weightWidth);
        if (ImGui::DragFloat("##weight", &weight, 0.01f, 0.0f, 100.0f, "x %.2f", ImGuiSliderFlags_AlwaysClamp)) {
            if (n) {
                findNode(e, k.id)->weight = weight;
            } else {
                weights.resize(plainCount(e, holder), 1.0f);
                weights[k.index] = weight;
            }
        }
        ImGui::SetItemTooltip("%s", tr("How often this clip is picked, next to the others (0 = never)"));
    }
    if (!leaf) {
        ImGui::SameLine();
        if (iconButton(kIconAdd, tr("Add a clip here"))) ImGui::OpenPopup("##addHere");
        if (ImGui::BeginPopup("##addHere")) {
            if (ImGui::BeginMenu(tr("Sound without a file"))) {
                SynthDef picked;
                std::string wish;
                if (synthMenu(picked, wish)) addSynthTo(n->id, picked, wish);
                ImGui::EndMenu();
            }
            if (const std::string file = clipList(); !file.empty()) {
                m_partOp = [this, file, id = n->id](EventDef& event) { m_partPicks = {addClip(event, id, file)}; };
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }
    ImGui::SameLine();
    const bool open = m_partOpen == key;
    if (iconButton(kIconOptions, tr("Settings of this part"), false, nullptr, open)) m_partOpen = open ? std::string() : key;
    if (removeHere) {
        ImGui::SameLine();
        if (iconButton(kIconRemove, tr("Remove"))) m_partOp = [this, key](EventDef& event) { removeParts(event, {key}); };
    }
    if (open && !leaf) drawPartSettings(e, key, !weightHere);

    // ---- Below it: the waveform of a clip, and then its settings, so both are in sight
    if (event) {
        if (open) drawPartSettings(e, key, !weightHere);
    } else if (isClip) {
        const PartInfo* now = partNow(e, n ? n->id : holder, clip);
        if (m_partPicks.size() == 1 && partPicked(key)) drawClipEditor(e, key, clip, now);
        else clipWave(clip, depth ? 24.0f : 36.0f, now);
        if (open) drawPartSettings(e, key, !weightHere);
    } else if (synth) {
        synthStrip(e.name + "/" + n->id, n->synth, depth ? 24.0f : 36.0f, partNow(e, n->id, synthClip(n->id)));
        if (open) drawPartSettings(e, key, !weightHere);
    } else if (!closed) {
        const std::string id = n->id;
        for (size_t i = 0; i < plainCount(e, id); ++i) drawPart(e, plainKey(id, i), depth + 1);
        for (const size_t i : childNodes(e, id)) drawPart(e, e.nodes[i].id, depth + 1);
        if (siblings && plainCount(e, id) == 0 && childNodes(e, id).empty()) {
            ImGui::Indent(step);
            form::fitText(tr("Empty. Drag clips here, or add one with +"), ImGui::GetContentRegionAvail().x, ImGuiCol_TextDisabled);
            dropPart(e, id, 0, Part::Body, 0.0f, true);
            ImGui::Unindent(step);
        }
    }
    if (depth) ImGui::Unindent(step);
    ImGui::PopID();
}

// The menu of the row, or of the block in the timeline, just drawn
void App::drawPartMenu(const EventDef& e, const std::string& key) {
    if (!ImGui::BeginPopupContextItem("##partMenu")) return;
    partMenuItems(e, key);
    ImGui::EndPopup();
}

void App::partMenuItems(const EventDef& e, const std::string& key) {
    if (!partPicked(key)) pickPart(key, false);
    const PartKey k = parseKey(key);
    const NodeDef* n = k.id.empty() ? nullptr : findNode(e, k.id);
    const std::string holder = holderOf(e, key);
    const size_t place = indexOf(e, key), count = plainCount(e, holder) + childNodes(e, holder).size();
    const auto item = [this](const char* glyph, const char* text, bool enabled = true) {
        return ImGui::MenuItem(iconFont && glyph ? (std::string(glyph) + "  " + text).c_str() : text, nullptr, false, enabled);
    };
    if (item(kIconOptions, tr("Settings of this part"))) {
        m_partOpen = key;
        m_shell.dock.show("Event");
    }
    ImGui::Separator();
    // Among those that play at the same time: a start part doesn't move past the end
    const Part part = n ? n->part : Part::Body;
    const std::vector<size_t> nodes = childNodes(e, holder);
    const size_t plain = plainCount(e, holder);
    const auto same = [&](size_t i) { return (i < plain ? Part::Body : e.nodes[nodes[i - plain]].part) == part; };
    size_t up = count, down = count; // the one before and the one after it
    for (size_t i = 0; i < count; ++i) {
        if (!same(i)) continue;
        if (i < place) up = i;
        if (i > place && down == count) down = i;
    }
    if (item(nullptr, tr("Move up"), up < count)) m_partOp = [this, key, holder, up, part](EventDef& event) { moveParts(event, {key}, holder, up, part); };
    if (item(nullptr, tr("Move down"), down < count)) m_partOp = [this, key, holder, down, part](EventDef& event) { moveParts(event, {key}, holder, down + 1, part); };
    if (item(nullptr, m_partPicks.size() > 1 ? tr("Group these") : tr("Put in a new group"), canGroup(e, m_partPicks))) groupPicks();
    if (n && holdsParts(n->kind) && item(nullptr, n->kind == NodeKind::Track ? tr("Take what is on it off the track") : tr("Take the group apart")))
        m_partOp = [this, id = n->id](EventDef& event) {
            ungroupPart(event, id);
            m_partPicks.clear();
        };
    if (holder.empty() && !(n && n->kind == NodeKind::Track) && ImGui::BeginMenu(tr("Plays"))) {
        for (const Part to : {Part::Start, Part::Body, Part::End})
            if (ImGui::MenuItem(partText(to), nullptr, to == part))
                m_partOp = [this, keys = m_partPicks, place = count, part = to](EventDef& event) { moveParts(event, keys, {}, place, part); };
        ImGui::EndMenu();
    }
    ImGui::Separator();
    if (item(kIconCopy, tr("Duplicate"))) m_partOp = [this, key](EventDef& event) { m_partPicks = {duplicatePart(event, key)}; };
    if (item(kIconRemove, tr("Remove"))) m_partOp = [this](EventDef& event) { removeParts(event, m_partPicks); };
    if (const std::string clip = n ? n->clip.name : (*plainClips(const_cast<EventDef&>(e), k.holder))[k.index].name; !clip.empty()) {
        ImGui::Separator();
        m_assetRename.menuItems(m_project, clip, iconFont);
    }
}

// ---------------------------------------------------------------- Settings of a part

// The parameter a switch or blend goes by. group null: that of the event
void App::drawDriver(EventDef& e, NodeDef* group) {
    const std::string& now = group ? group->param : e.param;
    const char* const about = tr("The switch or blend goes by this parameter");
    if (group) {
        const NodeDef* base = m_base ? findNode(*m_base, group->id) : nullptr;
        settingIn(*group, base, tr("Goes by"), about, &NodeDef::param);
    } else {
        setting(e, tr("Goes by"), about, &EventDef::param);
    }
    const std::string inherited = group && now.empty() && !e.param.empty() ? trf("%s (the event's)", e.param.c_str()) : std::string();
    if (!ImGui::BeginCombo("##driver", !inherited.empty() ? inherited.c_str() : now.empty() ? tr("(none)") : now.c_str())) return;
    std::optional<std::string> pick;
    if (group && ImGui::Selectable(e.param.empty() ? tr("(none)") : trf("%s (the event's)", e.param.c_str()).c_str(), now.empty())) pick = std::string();
    if (!group && !e.param.empty() && !findParam(e, e.param)) ImGui::Selectable(e.param.c_str(), true);
    for (const ParamDef& p : e.params)
        if (ImGui::Selectable(p.name.c_str(), p.name == now)) pick = p.name;
    ImGui::Separator();
    const bool fresh = ImGui::Selectable(tr("New parameter"));
    ImGui::EndCombo();
    if (!pick && !fresh) return;
    const std::string holder = group ? group->id : std::string();
    m_partOp = [holder, pick, fresh](EventDef& event) {
        if (holder.empty()) declareParam(event); // curves of the short form stay with the parameter they had
        std::string name = pick.value_or(std::string());
        if (fresh) {
            ParamDef p;
            p.name = name = freeId(event, "param");
            p.max = std::max(static_cast<float>(plainCount(event, holder) + childNodes(event, holder).size()) - 1.0f, 1.0f);
            event.params.push_back(std::move(p));
        }
        if (NodeDef* n = findNode(event, holder)) {
            n->param = name;
        } else {
            event.param = name;
            if (const ParamDef* p = findParam(event, name)) event.paramMin = p->min, event.paramMax = p->max;
        }
    };
}

NodeDef App::partCopy(EventDef& e, const std::string& key) const {
    const PartKey k = parseKey(key);
    const std::string holder = holderOf(e, key);
    NodeDef n;
    if (k.id.empty()) {
        const std::vector<float>& weights = plainWeights(e, holder);
        n.in = holder;
        n.clip = (*plainClips(e, holder))[k.index];
        n.id = freeId(e, n.clip.name);
        n.weight = k.index < weights.size() ? weights[k.index] : 1.0f;
    } else {
        n = *findNode(e, k.id);
    }
    return n;
}

void App::setPart(const std::string& key, const NodeDef& before, const NodeDef& n) {
    if (m_partOp || (n.clip.name == before.clip.name && n.id == before.id && !differs(&EventDef::nodes, {n}, {before}))) return;
    m_partOp = [this, key, n, before](EventDef& event) {
        const PartKey at = parseKey(key);
        if (at.id.empty()) { // what a plain list can hold stays there
            NodeDef plain = n;
            plain.weight = before.weight;
            plain.clip = before.clip;
            if (plain.id == before.id && !differs(&EventDef::nodes, {plain}, {before})) {
                (*plainClips(event, at.holder))[at.index] = n.clip;
                std::vector<float>& weights = plainWeights(event, at.holder);
                if (n.weight != before.weight) {
                    weights.resize(plainCount(event, at.holder), 1.0f);
                    weights[at.index] = n.weight;
                }
                return;
            }
        }
        std::string id = nodeOf(event, key, heldParts());
        if (n.id != before.id) {
            renamePart(event, id, n.id);
            for (std::string* held : heldParts())
                if (*held == id) *held = n.id;
            id = n.id;
        }
        NodeDef& node = *findNode(event, id);
        const std::string in = node.in;
        node = n;
        node.id = id;
        node.in = in;
    };
}

// Works on a copy: the first setting of a plain clip makes it a part
// weight: with its weight, where the row has no room for it
void App::drawPartSettings(EventDef& e, const std::string& key, bool weight) {
    const PartKey k = parseKey(key);
    const std::string holder = holderOf(e, key);
    NodeDef n = partCopy(e, key);
    const NodeDef before = n;
    const NodeDef* base = m_base && !k.id.empty() ? findNode(*m_base, k.id) : nullptr;
    if (base && base->kind != n.kind) base = nullptr;
    const bool clip = n.kind == NodeKind::Clip, track = n.kind == NodeKind::Track;
    const Container in = containerOf(e, holder);
    const float indent = 12.0f * form::dpi(), gap = ImGui::GetStyle().ItemSpacing.x;
    ImGui::PushID("settings");
    ImGui::Indent(indent);

    form::label(tr("Name"), tr("Curves and the lines of the file name it"));
    std::string error;
    idField(n.id, [&](const std::string& id) { return freeId(e, id) == id; }, error);
    if (!error.empty()) notify(error, true);
    if (clip) {
        form::label(tr("File"));
        if (const std::string file = clipCombo("##file", n.clip.name.c_str()); !file.empty()) n.clip = {file, {}};
    }
    if (isSynth(&n)) drawSynth(e, n, base);
    if (n.kind == NodeKind::Group) {
        settingIn(n, base, tr("Container"), nullptr, &NodeDef::container);
        containerCombo(n.container);
        if (picksByParam(n.container)) drawDriver(e, &n);
        const int inside = static_cast<int>(plainCount(e, n.id) + childNodes(e, n.id).size());
        if (n.container == Container::Random && inside > 1) {
            settingIn(n, base, tr("Don't repeat"), tr("Random: this many of the last clips aren't picked again"), &NodeDef::avoid);
            int avoid = static_cast<int>(n.avoid);
            if (form::slider("##avoid", &avoid, 0, inside - 1, avoid > 0 ? tr("the last %d") : tr("may repeat"))) n.avoid = static_cast<uint32_t>(avoid);
        }
    }

    // ---- When it plays
    if (!track && holder.empty()) {
        settingIn(n, base, tr("Plays"), nullptr, &NodeDef::part);
        if (ImGui::BeginCombo("##part", partText(n.part))) {
            for (const Part part : {Part::Start, Part::Body, Part::End})
                if (ImGui::Selectable(partText(part), part == n.part)) {
                    n.part = part;
                    if (part != Part::Body) n.when.clear(), n.at = 0.0f;
                }
            ImGui::EndCombo();
        }
    }
    if (!track && n.part == Part::Body && picksByParam(in)) {
        const ParamDef* p = findParam(e, whenParamOf(e, n));
        const bool states = p && !p->states.empty();
        const float width = settingIn(n, base, in == Container::Switch ? tr("Plays at") : tr("Full at"),
                                      in == Container::Switch ? tr("The value or named value of the parameter it plays at. Empty: by its place, from 0")
                                                              : tr("The value of the parameter where only this one is heard. Empty: spread evenly"),
                                      &NodeDef::when);
        if (states) ImGui::SetNextItemWidth(width - ImGui::GetFrameHeight());
        char text[64];
        std::snprintf(text, sizeof(text), "%s", n.when.c_str());
        ImGui::InputTextWithHint("##when", in == Container::Switch ? std::to_string(indexOf(e, key)).c_str() : tr("evenly"), text, sizeof(text), ImGuiInputTextFlags_CharsNoBlank);
        if (ImGui::IsItemDeactivatedAfterEdit()) n.when = text;
        if (states) {
            ImGui::SameLine(0.0f, 0.0f);
            if (ImGui::BeginCombo("##states", "", ImGuiComboFlags_NoPreview | ImGuiComboFlags_PopupAlignLeft)) {
                for (const ParamState& s : p->states)
                    if (ImGui::Selectable(s.name.c_str(), s.name == n.when)) n.when = s.name;
                ImGui::EndCombo();
            }
        }
    }
    if (usesAt(e, n) && (!track || n.at > 0.0f)) { // a track of a file may have one
        settingIn(n, base, tr("Begins at"), tr("Seconds from the start"), &NodeDef::at);
        if (ImGui::DragFloat("##at", &n.at, 0.005f, 0.0f, 3600.0f, "%.3f s", ImGuiSliderFlags_AlwaysClamp)) dragged(n.at, 1.0f);
    }
    if (!track) {
        settingIn(n, base, tr("Chance"), tr("How often it plays when its turn comes"), &NodeDef::chance);
        percent("##chance", n.chance);
        if (weight && in == Container::Random && n.part == Part::Body) {
            settingIn(n, base, tr("Weight"), tr("How often this clip is picked, next to the others (0 = never)"), &NodeDef::weight);
            ImGui::DragFloat("##weight", &n.weight, 0.01f, 0.0f, 100.0f, "x %.2f", ImGuiSliderFlags_AlwaysClamp);
        }
    }

    // ---- How it sounds
    const auto valueAndRandom = [&](const char* name, const char* id, float NodeDef::*field, float lo, float hi, ImGuiSliderFlags flags, const char* randomId, float NodeDef::*randomField) {
        const float width = settingIn(n, base, name, nullptr, field, randomField), randomWidth = std::min(110.0f * form::dpi(), width * 0.38f);
        ImGui::SetNextItemWidth(width - randomWidth - gap);
        form::slider(id, &(n.*field), lo, hi, "%.2f", flags);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(randomWidth);
        ImGui::DragFloat(randomId, &(n.*randomField), 0.005f, 0.0f, 0.5f, "\xC2\xB1 %.2f"); // U+00B1 plus-minus
        ImGui::SetItemTooltip("%s", tr("+/- random"));
    };
    valueAndRandom(tr("Volume"), "##volume", &NodeDef::volume, 0.0f, 2.0f, 0, "##v", &NodeDef::volumeRandom);
    valueAndRandom(tr("Pitch"), "##pitch", &NodeDef::pitch, 0.25f, 4.0f, ImGuiSliderFlags_Logarithmic, "##p", &NodeDef::pitchRandom);
    if (clip) {
        const Wave* w = wave(n.clip.name);
        const float length = w && w->seconds > 0.0 ? static_cast<float>(w->seconds) : 3600.0f;
        const auto two = [&](const char* first, float& a, float aMax, const char* aFormat, const char* aAbout, const char* second, float& b, float bMax, const char* bFormat, const char* bAbout,
                             float width) {
            const float half = (width - gap) * 0.5f;
            ImGui::SetNextItemWidth(half);
            if (ImGui::DragFloat(first, &a, 0.002f, 0.0f, aMax, aFormat, ImGuiSliderFlags_AlwaysClamp)) dragged(a, 1.0f);
            ImGui::SetItemTooltip("%s", aAbout);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(half);
            if (ImGui::DragFloat(second, &b, 0.002f, 0.0f, bMax, bFormat, ImGuiSliderFlags_AlwaysClamp)) dragged(b, 1.0f);
            ImGui::SetItemTooltip("%s", bAbout);
        };
        const float oldTo = n.to;
        // Dragged down from "the end", it starts at the end
        float to = n.to > 0.0f ? n.to : length;
        two("##from", n.from, length, "%.3f s", tr("Skips this much of the file"), "##to", to, length, n.to > 0.0f ? "%.3f s" : tr("the end"), tr("Stops here in the file. All the way up: its end"),
            settingIn(n, base, tr("Trim"), tr("The part of the file that plays"), &NodeDef::from, &NodeDef::to));
        if (n.to == oldTo) n.to = to >= length ? 0.0f : std::max(to, n.from + 0.005f); // else "Back to the preset" set it
        two("##fadeIn", n.fadeIn, 60.0f, "%.3f s", tr("Fade in"), "##fadeOut", n.fadeOut, 60.0f, "%.3f s", tr("Fade out"),
            settingIn(n, base, tr("Fades"), tr("At the start and the end of the clip, in seconds of the file"), &NodeDef::fadeIn, &NodeDef::fadeOut));
        settingIn(n, base, tr("Loop"), nullptr, &NodeDef::loop);
        if (iconButton(kIconLoop, tr("Loop"), false, tr("This clip goes round until the sound ends"), n.loop)) n.loop = !n.loop;
        if (n.loop) {
            const float end = n.to > 0.0f ? n.to : length, oldLoopTo = n.loopTo;
            float loopTo = n.loopTo > 0.0f ? n.loopTo : end;
            two("##loopFrom", n.loopFrom, end, "%.3f s", tr("The loop goes back to here"), "##loopTo", loopTo, end, n.loopTo > 0.0f ? "%.3f s" : tr("the end"),
                tr("The loop goes back from here. All the way up: the end"),
                settingIn(n, base, tr("Loop from, to"), tr("What is before the first time plays once. Seconds of the file"), &NodeDef::loopFrom, &NodeDef::loopTo));
            if (n.loopTo == oldLoopTo) n.loopTo = loopTo >= end ? 0.0f : std::max(loopTo, n.loopFrom + 0.005f);
        }
    }
    ImGui::Unindent(indent);
    ImGui::Dummy(ImVec2(0.0f, 4.0f * form::dpi()));
    ImGui::PopID();
    setPart(key, before, n);
}

} // namespace mkaudio::tool
