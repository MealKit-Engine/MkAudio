#include "CheckDialogue.h"

#include "EventText.h"
#include "MusicGraph.h" // startValue

#include <algorithm>
#include <limits>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace mkaudio {
namespace {

constexpr size_t kMany = 20; // more than this of one language are one problem

// What the conditions of a line leave of one parameter
struct Range {
    float low = -std::numeric_limits<float>::infinity(), high = std::numeric_limits<float>::infinity();
    bool lowOpen = false, highOpen = false; // the end itself isn't in it
    std::vector<float> not_;
    std::string word; // a state that isn't declared: only the game knows it
    std::vector<std::string> notWords;
    bool never = false;

    void from(float v, bool open) {
        if (v < low || (v == low && !open)) return;
        low = v;
        lowOpen = open;
    }
    void to(float v, bool open) {
        if (v > high || (v == high && !open)) return;
        high = v;
        highOpen = open;
    }
    bool empty() const {
        return never || low > high || (low == high && (lowOpen || highOpen || std::find(not_.begin(), not_.end(), low) != not_.end())) ||
               (!word.empty() && std::find(notWords.begin(), notWords.end(), word) != notWords.end());
    }
};

const ParamDef* declared(const EventDef& e, const std::string& param) {
    for (const ParamDef& p : e.params)
        if (p.name == param) return &p;
    return nullptr;
}

bool numberOf(const EventDef& e, const ConditionDef& c, float& out) {
    if (parseFinite(c.value, out)) return true;
    if (const ParamDef* p = declared(e, c.param))
        for (const ParamState& s : p->states)
            if (s.name == c.value) {
                out = s.value;
                return true;
            }
    return false;
}

using Ranges = std::map<std::string, Range>;
Ranges rangesOf(const EventDef& e) {
    Ranges out;
    for (const ConditionDef& c : e.conditions) {
        Range& r = out[c.param];
        float v = 0.0f;
        if (!numberOf(e, c, v)) {
            if (c.op == Compare::NotEqual) r.notWords.push_back(c.value);
            else if (c.op != Compare::Equal || (!r.word.empty() && r.word != c.value)) r.never = true; // a word isn't more or less than another
            else r.word = c.value;
            continue;
        }
        switch (c.op) {
        case Compare::Equal:
            r.from(v, false);
            r.to(v, false);
            break;
        case Compare::NotEqual: r.not_.push_back(v); break;
        case Compare::Less: r.to(v, true); break;
        case Compare::LessEqual: r.to(v, false); break;
        case Compare::Greater: r.from(v, true); break;
        case Compare::GreaterEqual: r.from(v, false); break;
        }
    }
    return out;
}

// The condition is true whenever the range is kept to
bool follows(const Range& r, const EventDef& e, const ConditionDef& c) {
    float v = 0.0f;
    if (!numberOf(e, c, v))
        return c.op == Compare::Equal ? r.word == c.value : c.op == Compare::NotEqual && std::find(r.notWords.begin(), r.notWords.end(), c.value) != r.notWords.end();
    switch (c.op) {
    case Compare::Equal: return r.low == v && r.high == v;
    case Compare::NotEqual: return r.low > v || r.high < v || (r.low == v && r.lowOpen) || (r.high == v && r.highOpen) || std::find(r.not_.begin(), r.not_.end(), v) != r.not_.end();
    case Compare::Less: return r.high < v || (r.high == v && r.highOpen);
    case Compare::LessEqual: return r.high <= v;
    case Compare::Greater: return r.low > v || (r.low == v && r.lowOpen);
    case Compare::GreaterEqual: return r.low >= v;
    }
    return false;
}

size_t countOf(const EventDef& e) { return e.conditions.size() + (e.speaker.empty() ? 0 : 1); }

// Whenever `line` fits, `other` does too
bool covers(const EventDef& other, const EventDef& line, const Ranges& ranges) {
    if (!other.speaker.empty() && other.speaker != line.speaker) return false;
    return std::all_of(other.conditions.begin(), other.conditions.end(), [&](const ConditionDef& c) {
        const auto range = ranges.find(c.param);
        if (range == ranges.end()) return false; // the line doesn't say whether there is a value
        const ParamDef *a = declared(line, c.param), *b = declared(other, c.param);
        return (a == nullptr) == (b == nullptr) && (!a || startValue(*a) == startValue(*b)) && follows(range->second, other, c);
    });
}

} // namespace

void checkDialogue(const EventFile& file, const CheckOptions& options, const std::function<double(const EventDef&)>& end,
                   const std::function<void(Issue issue, const char* kind, const std::string& name, const std::string& detail)>& add) {
    // Lines by dialogue
    std::unordered_set<std::string> names;
    std::map<std::string, std::vector<const EventDef*>> dialogues;
    for (const EventDef& e : file.events) {
        names.insert(e.name);
        if (!e.dialogue.empty()) dialogues[e.dialogue].push_back(&e);
    }
    std::unordered_set<std::string> clashes;
    for (const EventDef& e : file.events) {
        if (e.dialogue.empty()) continue;
        if (names.count(e.dialogue) && clashes.insert(e.dialogue).second) add(Issue::DialogueClash, "event", e.name, e.dialogue);
        const Ranges ranges = rangesOf(e);
        bool never = false;
        for (const auto& [param, r] : ranges) {
            if (never || !r.empty()) continue;
            never = true;
            add(Issue::NeverSaid, "event", e.name, param);
        }
        if (never) continue;
        for (const EventDef* other : dialogues[e.dialogue])
            if (countOf(*other) > countOf(e) && covers(*other, e, ranges)) {
                add(Issue::NeverSaid, "event", e.name, other->name);
                break;
            }
    }

    // Later subtitles: each language has its own list, or that for all
    for (const EventDef& e : file.events) {
        if (e.cues.empty()) continue;
        std::map<std::string, std::vector<float>> times;
        for (const Cue& c : e.cues) times[c.language].push_back(c.seconds);
        std::string spoken; // the language of the file at hand
        forEachClip(e, [&](const ClipRef& c) {
            for (const std::string& l : options.languages)
                if (!c.file.empty() && c.file.find("voices/" + l + "/") != std::string::npos) spoken = l;
        });
        const std::string& heard = times.count(spoken) ? spoken : std::string();
        for (const auto& [language, list] : times) {
            bool wrong = list.front() < 0.0f;
            for (size_t i = 1; i < list.size(); ++i) wrong = wrong || !(list[i] > list[i - 1]);
            const double length = language == heard ? end(e) : 0.0;
            if (wrong || (length > 0.0 && static_cast<double>(list.back()) >= length)) {
                add(Issue::CueOrder, "event", e.name, language.empty() ? exactNumber(list.back()) + " s" : language + ": " + exactNumber(list.back()) + " s");
                break;
            }
        }
    }

    // What is missing by language: one by one, or their number
    struct Found {
        std::string event, what;
    };
    const auto tell = [&](Issue issue, const std::string& language, const std::vector<Found>& found) {
        if (found.size() > kMany) add(issue, "", "", language + ": " + std::to_string(found.size()));
        else
            for (const Found& f : found) add(issue, "event", f.event, language + ": " + f.what);
    };
    constexpr std::string_view kVoices = "voices/";
    std::vector<Found> voices; // each once
    std::unordered_set<std::string> seen;
    const std::unordered_set<std::string> there(options.voiceFiles.begin(), options.voiceFiles.end()), made(options.placeholders.begin(), options.placeholders.end());
    for (const EventDef& e : file.events)
        forEachClip(e, [&](const ClipRef& c) {
            if (!c.name.starts_with(kVoices) || !seen.insert(c.name).second) return;
            const bool any = std::any_of(options.languages.begin(), options.languages.end(), [&](const std::string& l) { return there.count(voicePath(c.name, l)) > 0; });
            if (any || c.file.empty()) voices.push_back({e.name, c.name}); // else it is the same in every language
        });
    for (const std::string& l : options.languages) {
        std::vector<Found> missing, placeholders;
        for (const Found& v : voices) {
            const std::string path = voicePath(v.what, l);
            Found f{v.event, v.what.substr(kVoices.size())};
            if (made.count(path)) placeholders.push_back(std::move(f));
            else if (!there.count(path)) missing.push_back(std::move(f));
        }
        tell(Issue::MissingRecording, l, missing);
        tell(Issue::PlaceholderVoice, l, placeholders);
    }
    for (const auto& [language, keys] : options.texts) {
        const std::unordered_set<std::string> has(keys.begin(), keys.end());
        std::vector<Found> missing;
        std::unordered_set<std::string> told;
        const auto key = [&](const EventDef& e, const std::string& k) {
            if (!k.empty() && k != "-" && !has.count(k) && told.insert(k).second) missing.push_back({e.name, k});
        };
        for (const EventDef& e : file.events) {
            key(e, e.subtitle);
            for (const Cue& c : e.cues) key(e, c.key);
        }
        tell(Issue::MissingText, language, missing);
    }
}

} // namespace mkaudio
