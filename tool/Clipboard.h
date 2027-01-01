#pragma once

// Events copied to the clipboard as text, and pasted into this project or another (without any drawing). The text is a sounds.events of the
// events, what they need (presets, buses, VCAs, events they play) and, in a comment, the project their clips are in. Nothing that is there is
// ever written over.
#include "DropFiles.h"

#include "mkaudio/Events.h"

#include <algorithm>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace mkaudio::tool {

inline constexpr std::string_view kClipboardMark = "# mkaudio-events-from ";

namespace clip {

template <class T>
const T* byName(const std::vector<T>& list, const std::string& name) {
    const auto at = std::find_if(list.begin(), list.end(), [&](const T& o) { return o.name == name; });
    return at == list.end() ? nullptr : &*at;
}

// Every clip of an event, "event:" ones too (forEachClip leaves those out)
inline void eachClipName(const EventDef& e, const std::function<void(const ClipRef&)>& visit) {
    for (const ClipRef& c : e.clips) visit(c);
    for (const NodeDef& n : e.nodes) {
        visit(n.clip);
        for (const ClipRef& c : n.clips) visit(c);
    }
}

// Events that an event plays or stops
inline std::vector<std::string> eventsIn(const EventDef& e) {
    std::vector<std::string> out;
    eachClipName(e, [&](const ClipRef& c) {
        if (isEventClip(c)) out.push_back(c.name.substr(kEventClip.size()));
    });
    for (const ActionDef& a : e.actions)
        if (a.kind == ActionKind::Play || a.kind == ActionKind::Stop) out.push_back(a.target);
    return out;
}

} // namespace clip

inline std::string copyEvents(const EventFile& from, const std::vector<std::string>& names, const std::string& project) {
    EventFile out;
    std::set<std::string> events, presets, buses;
    std::vector<std::string> next = names;
    for (size_t i = 0; i < next.size(); ++i) {
        const EventDef* e = clip::byName(from.events, std::string(next[i]));
        if (!e || !events.insert(e->name).second) continue;
        for (const std::string& n : clip::eventsIn(*e)) next.push_back(n);
    }
    std::vector<std::string> busNames;
    for (const EventDef& e : from.events) {
        if (!events.count(e.name)) continue;
        out.events.push_back(e);
        busNames.push_back(e.bus);
        for (const SendDef& s : e.sends) busNames.push_back(s.bus);
        for (const EventDef* p = clip::byName(from.presets, e.base); p && presets.insert(p->name).second; p = clip::byName(from.presets, p->base)) {}
    }
    for (const EventDef& p : from.presets)
        if (presets.count(p.name)) out.presets.push_back(p);
    for (size_t i = 0; i < busNames.size(); ++i) {
        const BusDef* b = clip::byName(from.buses, std::string(busNames[i]));
        if (!b || !buses.insert(b->name).second) continue;
        busNames.push_back(b->parent);
        if (!b->sidechain.empty()) busNames.push_back(b->sidechain);
        for (const SendDef& s : b->sends) busNames.push_back(s.bus);
    }
    for (const BusDef& b : from.buses)
        if (buses.count(b.name)) out.buses.push_back(b);
    for (const VcaDef& v : from.vcas)
        if (std::any_of(out.buses.begin(), out.buses.end(), [&](const BusDef& b) { return b.vca == v.name; })) out.vcas.push_back(v);
    return std::string(kClipboardMark) + project + "\n" + writeEvents(out);
}

inline bool isCopiedEvents(std::string_view text) { return text.substr(0, kClipboardMark.size()) == kClipboardMark; }

struct Pasted {
    std::vector<std::string> events; // under their names here
    int clipsCopied = 0;
    std::vector<std::string> missing, different; // clips that weren't there, and ones of which another file of that name is here (kept)
};

// assets: this project's folder of that name. false: the text isn't copied events
inline bool pasteEvents(EventFile& into, std::string_view text, const std::filesystem::path& assets, Pasted& result) {
    namespace fs = std::filesystem;
    const auto path = [](std::string_view s) { return fs::path(std::u8string(s.begin(), s.end())); };
    if (!isCopiedEvents(text)) return false;
    const size_t end = text.find('\n');
    if (end == std::string_view::npos) return false;
    std::string_view project = text.substr(kClipboardMark.size(), end - kClipboardMark.size());
    if (!project.empty() && project.back() == '\r') project.remove_suffix(1);
    EventFile from;
    if (!parseEvents(text.substr(end + 1), from) || from.events.empty()) return false;
    // Names that are taken get a number, also where the copied events name each other
    std::set<std::string> taken;
    for (const EventDef& e : into.events) taken.insert(e.name);
    for (const EventDef& e : from.events) taken.insert(e.name);
    std::vector<std::pair<std::string, std::string>> renames;
    for (const EventDef& e : from.events) {
        if (!clip::byName(into.events, e.name)) continue;
        std::string name;
        for (int n = 2; name.empty() || taken.count(name); ++n) name = e.name + "_" + std::to_string(n);
        taken.insert(name);
        renames.emplace_back(e.name, name);
    }
    for (const auto& [was, now] : renames) {
        renameActionTargets(from, ActionKind::Play, was, now);
        for (EventDef& e : from.events)
            if (e.name == was) e.name = now;
    }
    // Their files
    std::set<std::string> files;
    forEachFile(from, [&](ClipRef& c) {
        if (!isEventClip(c) && !c.name.empty()) files.insert(c.name);
    });
    const fs::path source = path(project) / "assets";
    std::error_code ec;
    for (const std::string& name : files) {
        std::vector<fs::path> relative;
        if (name.rfind("voices/", 0) == 0) { // in every language: voices/<language>/...
            for (fs::directory_iterator it(source / "voices", ec), stop; !ec && it != stop; it.increment(ec))
                if (it->is_directory(ec) && fs::is_regular_file(it->path() / path(name.substr(7)), ec))
                    relative.push_back(fs::path("voices") / it->path().filename() / path(name.substr(7)));
        }
        if (relative.empty()) relative.push_back(path(name));
        bool found = false;
        for (const fs::path& r : relative) {
            if (r.is_absolute() || std::any_of(r.begin(), r.end(), [](const fs::path& p) { return p == ".."; })) continue;
            const fs::path a = source / r, b = assets / r;
            const bool here = fs::exists(b, ec), there = fs::is_regular_file(a, ec);
            found = found || here || there;
            if (here && there && !fs::equivalent(a, b, ec) && !sameBytes(a, b)) result.different.push_back(name);
            if (here || !there) continue;
            fs::create_directories(b.parent_path(), ec);
            if (fs::copy_file(a, b, fs::copy_options::none, ec)) ++result.clipsCopied;
            else result.missing.push_back(name);
        }
        if (!found) result.missing.push_back(name);
    }
    for (VcaDef& v : from.vcas)
        if (!clip::byName(into.vcas, v.name)) into.vcas.push_back(v);
    for (BusDef& b : from.buses)
        if (!clip::byName(into.buses, b.name)) into.buses.push_back(b);
    for (EventDef& p : from.presets)
        if (!clip::byName(into.presets, p.name)) into.presets.push_back(p);
    for (EventDef& e : from.events) {
        result.events.push_back(e.name);
        into.events.push_back(e);
    }
    applyVcas(into);
    return true;
}

} // namespace mkaudio::tool
