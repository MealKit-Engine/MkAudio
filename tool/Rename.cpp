// Renaming an event, a track or a snapshot that game code or data files name, and the list of where a name is used (App.h).
#include "App.h"
#include "AppShared.h"
#include "Strings.h"

#include <mkkit/Controls.h>
#include <mkkit/Form.h>
#include <mkkit/Style.h>

#include <imgui.h>

#include <algorithm>

namespace mkaudio::tool {
namespace form = mktool::form;

// The places inside sounds.events, as lines of the list
std::vector<std::string> App::fileUses(UseKind kind, const std::string& name) const {
    std::vector<std::string> out;
    const ActionKind action = kind == UseKind::Music ? ActionKind::Music : kind == UseKind::Snapshot ? ActionKind::Snapshot : ActionKind::Play;
    const auto events = [&](const std::vector<EventDef>& list, const char* what) {
        for (const EventDef& e : list) {
            bool used = false;
            if (kind == UseKind::Bus) {
                used = e.bus == name || std::any_of(e.sends.begin(), e.sends.end(), [&](const SendDef& s) { return s.bus == name; });
            } else {
                for (const ActionDef& a : e.actions) used = used || ((a.kind == action || (action == ActionKind::Play && a.kind == ActionKind::Stop)) && a.target == name);
                if (kind == UseKind::Event) {
                    const std::string wanted = std::string(kEventClip) + name;
                    clip::eachClipName(e, [&](const ClipRef& c) { used = used || c.name == wanted; });
                }
            }
            if (used) out.push_back(std::string(what) + " " + e.name);
        }
    };
    events(m_file.events, tr("Event"));
    events(m_file.presets, tr("Preset"));
    if (kind == UseKind::Bus) {
        for (const BusDef& b : m_file.buses)
            if (b.name != name && (b.parent == name || b.sidechain == name || std::any_of(b.sends.begin(), b.sends.end(), [&](const SendDef& s) { return s.bus == name; })))
                out.push_back(std::string(tr("Bus")) + " " + b.name);
        for (const SnapshotDef& s : m_file.snapshots)
            if (std::any_of(s.buses.begin(), s.buses.end(), [&](const SnapshotBus& b) { return b.bus == name; })) out.push_back(std::string(tr("Snapshot")) + " " + s.name);
        for (const MusicDef& d : m_file.music)
            if (d.bus == name) out.push_back(std::string(tr("Music")) + " " + d.name);
    }
    return out;
}

bool App::askRename(UseKind kind, const std::string& from, const std::string& to) {
    std::vector<NameUse> found = findNameUses(m_project, kind, from);
    if (found.empty()) return true;
    m_uses = UsesWindow{kind, from, to, std::move(found), {}, true};
    return false;
}

void App::showUses(UseKind kind, const std::string& name) {
    m_uses = UsesWindow{kind, name, {}, findNameUses(m_project, kind, name), fileUses(kind, name), true};
}

// What a rename does inside the editor. The one that has the name is looked up, since the dialog comes after the panel is drawn
void App::renameInFile(UseKind kind, const std::string& from, const std::string& to) {
    const auto taken = [&](const auto& list) { return std::any_of(list.begin(), list.end(), [&](const auto& o) { return o.name == to; }); };
    if (kind == UseKind::Event) {
        for (EventDef& e : m_file.events)
            if (e.name == from && !taken(m_file.events)) {
                eventRenamed(from, to);
                e.name = to;
                m_renaming = -1;
                return;
            }
    } else if (kind == UseKind::Snapshot) {
        for (SnapshotDef& s : m_file.snapshots)
            if (s.name == from && !taken(m_file.snapshots)) {
                s.name = to;
                renameSnapshot(from, to);
                m_snapRenaming = -1;
                return;
            }
    } else if (kind == UseKind::Music) {
        renameMusic(from, to);
    }
}

void App::drawUses() {
    if (!m_uses) return;
    UsesWindow& u = *m_uses;
    const bool renaming = !u.to.empty();
    const std::string title = std::string(renaming ? tr("Rename") : tr("Where it is used")) + "###uses";
    if (std::exchange(u.opening, false)) ImGui::OpenPopup("###uses");
    const float d = form::dpi();
    ImGui::SetNextWindowSize(ImVec2(std::min(720.0f * d, ImGui::GetMainViewport()->WorkSize.x - 40.0f), 0.0f));
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    bool open = true;
    if (!ImGui::BeginPopupModal(title.c_str(), &open, ImGuiWindowFlags_NoSavedSettings)) {
        m_uses.reset();
        return;
    }
    const int data = static_cast<int>(std::count_if(u.found.begin(), u.found.end(), [](const NameUse& n) { return n.data; }));
    const int byHand = static_cast<int>(u.found.size()) - data;
    ImGui::PushTextWrapPos(0.0f);
    if (renaming) ImGui::TextUnformatted(trf("%s to %s", u.from.c_str(), u.to.c_str()).c_str());
    else ImGui::TextUnformatted(u.from.c_str());
    if (u.found.empty() && u.inFile.empty()) ImGui::TextDisabled("%s", tr("Nothing in the project names it."));
    if (renaming && data) ImGui::TextUnformatted(trf("%d place(s) in data files get the new name.", data).c_str());
    if (renaming && byHand) ImGui::TextColored(mkkit::warning(), "%s", trf("%d place(s), such as game code, keep the old name: change them by hand.", byHand).c_str());
    ImGui::PopTextWrapPos();
    bool done = false;
    const float row = ImGui::GetTextLineHeightWithSpacing();
    const size_t lines = u.found.size() + u.inFile.size();
    if (lines) {
        ImGui::BeginChild("##list", ImVec2(0.0f, std::min(static_cast<float>(lines) + 0.5f, 14.0f) * row), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
        for (const std::string& line : u.inFile) ImGui::TextUnformatted(trf("sounds.events: %s", line.c_str()).c_str());
        for (const NameUse& n : u.found) {
            ImGui::TextUnformatted((n.file + ":" + std::to_string(n.line)).c_str());
            ImGui::SameLine();
            if (renaming && !n.data) ImGui::TextColored(mkkit::warning(), "%s", n.text.c_str());
            else ImGui::TextDisabled("%s", n.text.c_str());
        }
        ImGui::EndChild();
    }
    if (renaming) {
        if (dirty()) ImGui::TextDisabled("%s", tr("Saving also writes your other unsaved changes."));
        const auto finish = [&](bool everywhere) {
            const UsesWindow ask = u;
            renameInFile(ask.kind, ask.from, ask.to);
            if (everywhere) {
                if (!save()) return;
                if (const std::string failed = renameNameUses(m_project, ask.found, ask.from, ask.to); !failed.empty())
                    notify(trf("Cannot write %s: the data files keep the old name", failed.c_str()), true);
                else notify(trf("Renamed %s to %s and saved", ask.from.c_str(), ask.to.c_str()));
            }
        };
        if (data && mkkit::actionButton(nullptr, tr("Rename everywhere and save"), {.primary = true, .iconFont = iconFont})) {
            finish(true);
            done = true;
        }
        if (data) ImGui::SameLine();
        if (ImGui::Button(data ? tr("Only here") : tr("Rename"))) {
            finish(false);
            done = true;
        }
        ImGui::SameLine();
        if (ImGui::Button(tr("Cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            m_renaming = m_snapRenaming = m_musicRenaming = -1; // the fields show the name again
            done = true;
        }
    } else if (ImGui::Button(tr("Close")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
        done = true;
    }
    if (done) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    if (done || !open) {
        if (!done) m_renaming = m_snapRenaming = m_musicRenaming = -1;
        m_uses.reset();
    }
}

} // namespace mkaudio::tool
