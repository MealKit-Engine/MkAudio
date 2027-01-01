#pragma once

// Effects and sends (mkaudio/EventParts.h) in words, and the controls they share (EffectEditor.cpp). Every effect is drawn from effectKeys, so a new
// kind needs only its words here. App::drawEffect is the editor of one.
#include "mkaudio/Mixer.h"

#include <string>
#include <string_view>

namespace mkaudio::tool {

const char* effectText(EffectKind kind);                    // "Distortion", in the user's language
const char* effectKeyText(EffectKind kind, std::string_view key); // "Drive"
const char* busKeyText(std::string_view key);               // of busKeys(): "Compressor: Threshold"
std::string whatText(const BusDef& bus, const std::string& what); // SnapshotSet::what: "grit: Drive"

const char* unitFormat(const EffectKey& key); // "%.0f Hz"
std::string keyFormat(const EffectKey& key, float value); // for a slider: "%.0f Hz", "off"
// A slider over the range of the key; a double-click puts the first value back. True when it changed
bool keySlider(const char* id, const EffectKey& key, float& value);
// An amount in dB from silent to +12, a double-click makes it 0 dB
bool gainSlider(const char* id, float& gain);
// A volume in dB up to `most` (a factor: 2 is +6 dB). The file keeps the factor. A double-click makes it 0 dB. prefix: said before the number
bool volumeSlider(const char* id, float& gain, float most = 2.0f, const char* prefix = nullptr);
std::string volumeText(float gain); // "-2.5 dB", "off"

// The kinds in their groups, inside a popup or menu. True when one was picked
bool effectMenu(EffectKind& picked);

} // namespace mkaudio::tool
