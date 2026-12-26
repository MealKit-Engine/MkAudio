#pragma once

// Sounds without a file as the event file has them: "synth <id> <kind>" and the lines that set their values
#include "mkaudio/EventParts.h"
#include "mkaudio/Synth.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mkaudio {

constexpr uint32_t kNoSynthKey = 0xFFFFFFFFu;

float clampTo(const SynthKey& key, float value); // NaN: the default
// The kind behind the id in a header. One that isn't known is kept. false: there is none
bool readSynthKind(std::string_view text, SynthDef& out);
std::string synthKindText(const SynthDef& synth);
bool sameSynthKind(const SynthDef& a, const SynthDef& b);
// "<id>.<key> <value>": -1 unknown key, 0 bad value, 1 read. The caller asks the keys every part has first (volume, at ...)
int setSynthValue(SynthDef& synth, std::string_view key, const std::string& value);
// The dotted lines that make `synth` out of `base`, which has the same kind (null: out of its defaults)
void writeSynthValues(std::string& out, const std::string& id, const SynthDef& synth, const SynthDef* base);

// Each setting by its name in the file: visit(name, same, copy) where copy(from, to) takes it over
template <class Visit>
void eachSynthSetting(const SynthDef& a, const SynthDef& b, Visit&& visit) {
    if (!a.other.empty()) {
        visit("", a.otherValues == b.otherValues, [](const SynthDef& from, SynthDef& to) { to.otherValues = from.otherValues; });
        return;
    }
    visit("seed", a.seed == b.seed, [](const SynthDef& from, SynthDef& to) { to.seed = from.seed; });
    const std::span<const SynthKey> keys = synthKeys(a.kind);
    for (size_t i = 0; i < keys.size(); ++i) visit(keys[i].name, a.values[i] == b.values[i], [i](const SynthDef& from, SynthDef& to) { to.values[i] = from.values[i]; });
}

// For checkEvents
std::vector<std::string> synthOutOfRange(const SynthDef& synth); // "tone 9000 (50 to 5000)"
// Keys of the part `id` that more than one curve turns: "air.tone"
std::vector<std::string> synthTwoCurves(const std::vector<CurveDef>& curves, std::string_view id, const SynthDef& synth);
// Whether a curve may go to this value of the part
bool synthCurves(const SynthDef& synth, std::string_view key);

} // namespace mkaudio
