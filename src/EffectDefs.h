#pragma once

// Effects as the event file has them: "effect <id> <kind>" and the lines that set their values. Buses and events share it
#include "mkaudio/Mixer.h"

#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mkaudio {

constexpr uint32_t kNoKey = 0xFFFFFFFFu;
uint32_t effectKeyNamed(EffectKind kind, std::string_view name); // its number in effectKeys
constexpr size_t kBusEffectKeys = 15; // of busKeys(): those of the fixed equalizer, compressor and echo
const BusKey* busKeyNamed(std::string_view name);
float clampTo(const EffectKey& key, float value); // NaN: the initial value
std::string choiceName(const EffectKey& key, float value); // of a key with choices

// "<id>.<key> <value>": -1 unknown key, 0 bad value, 1 read
int setEffectValue(EffectDef& effect, std::string_view key, const std::string& value);
// The dotted lines that make `effect` out of `base`, which has the same kind
void writeEffectValues(std::string& out, const EffectDef& effect, const EffectDef& base);
// Each setting by its name in the file: visit(name, same, copy) where copy(from, to) takes it over
template <class Visit>
void eachEffectSetting(const EffectDef& a, const EffectDef& b, Visit&& visit) {
    visit("on", a.on == b.on, [](const EffectDef& from, EffectDef& to) { to.on = from.on; });
    const std::span<const EffectKey> keys = effectKeys(a.kind);
    for (size_t i = 0; i < keys.size(); ++i) visit(keys[i].name, a.values[i] == b.values[i], [i](const EffectDef& from, EffectDef& to) { to.values[i] = from.values[i]; });
    if (a.kind == EffectKind::Compressor) visit("sidechain", a.sidechain == b.sidechain, [](const EffectDef& from, EffectDef& to) { to.sidechain = from.sidechain; });
    if (a.kind == EffectKind::Convolution) visit("ir", a.ir.name == b.ir.name, [](const EffectDef& from, EffectDef& to) { to.ir = from.ir; });
}
// "hall 0.25". The last line of a bus wins. false: bad value
bool readSend(std::vector<SendDef>& sends, const std::string& value);

// Which sends (from, to; bus numbers, 0 = master) play: the earlier one wins, and each that would close a loop with the parents and sends before it is
// left out, as is one of master. A loop in the graph would never end
std::vector<bool> sendsThatPlay(const std::vector<uint32_t>& parents, const std::vector<std::pair<uint32_t, uint32_t>>& sends);

} // namespace mkaudio
