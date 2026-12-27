#include "mkkit/Commands.h"

#include "mkkit/Controls.h"
#include "mkkit/Crash.h"
#include "mkkit/FuzzyMatch.h"
#include "mkkit/KitText.h"
#include "mkkit/Strings.h"
#include "mkkit/Style.h"

#include <imgui_internal.h> // GetKeyChordName, IsKeyChordPressed with flags, GetTopMostPopupModal

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace mkkit {
namespace {

constexpr const char* kIconReset = "\xEF\x86\x99"; // arrow_undo

std::filesystem::path pathOf(const std::string& utf8) { return std::filesystem::path(std::u8string(utf8.begin(), utf8.end())); }

// Punctuation keys are shown as the symbol on the key ("Ctrl+,") instead of ImGui's key name ("Ctrl+Comma"); both are read back
struct SymbolKey {
    const char* name;
    const char* symbol;
};
constexpr SymbolKey kSymbolKeys[] = {{"Apostrophe", "'"}, {"Comma", ","},      {"Minus", "-"},        {"Period", "."},
                                     {"Slash", "/"},      {"Semicolon", ";"}, {"Equal", "="},        {"LeftBracket", "["},
                                     {"Backslash", "\\"}, {"RightBracket", "]"}, {"GraveAccent", "`"}};

// "Ctrl+Shift+S" (the names ImGui::GetKeyChordName writes, or the symbol of a punctuation key) -> chord; 0 if a part is not known
ImGuiKeyChord parseChord(const std::string& text) {
    ImGuiKeyChord chord = 0;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find('+', pos);
        if (end == std::string::npos) end = text.size();
        std::string part = text.substr(pos, end - pos);
        pos = end + 1;
        while (!part.empty() && part.front() == ' ') part.erase(0, 1);
        while (!part.empty() && part.back() == ' ') part.pop_back();
        if (part.empty()) continue;
        if (part == "Ctrl") chord |= ImGuiMod_Ctrl;
        else if (part == "Shift") chord |= ImGuiMod_Shift;
        else if (part == "Alt") chord |= ImGuiMod_Alt;
        else if (part == "Super") chord |= ImGuiMod_Super;
        else {
            ImGuiKey found = ImGuiKey_None;
            for (const SymbolKey& symbolKey : kSymbolKeys)
                if (part == symbolKey.symbol) part = symbolKey.name;
            for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; ++k) {
                const ImGuiKey key = static_cast<ImGuiKey>(k);
                if (ImGui::IsGamepadKey(key) || ImGui::IsMouseKey(key) || ImGui::IsLRModKey(key)) continue;
                if (part == ImGui::GetKeyName(key)) found = key;
            }
            if (found == ImGuiKey_None) return 0;
            chord |= found;
        }
    }
    return (chord & ~ImGuiMod_Mask_) ? chord : 0; // a shortcut needs a key besides the modifiers
}

// The key pressed this frame as a chord (modifiers held + one key), 0 if none. Gamepad, mouse and bare modifiers don't count
ImGuiKeyChord pressedChord() {
    for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; ++k) {
        const ImGuiKey key = static_cast<ImGuiKey>(k);
        if (ImGui::IsGamepadKey(key) || ImGui::IsMouseKey(key) || ImGui::IsLRModKey(key)) continue;
        if (ImGui::IsKeyPressed(key, false)) return static_cast<ImGuiKeyChord>(ImGui::GetIO().KeyMods) | key;
    }
    return 0;
}

const Commands* g_table = nullptr; // the app's table, for the shortcuts in tooltips

// "Open project" on a button is the command "Open project..."
std::string shortcutOfLabel(const char* text) {
    if (!g_table) return {};
    for (const Command& c : g_table->all()) {
        if (!c.chord || !Commands::available(c)) continue;
        std::string name = g_table->label(c.name);
        if (name.size() > 3 && name.compare(name.size() - 3, 3, "...") == 0 && name != text) name.resize(name.size() - 3);
        if (name == text) return Commands::chordText(c.chord);
    }
    return {};
}

bool uses(const Command& c, ImGuiKeyChord chord) { return chord && (c.chord == chord || c.chord2 == chord); }

} // namespace

Commands::~Commands() {
    if (g_table != this) return;
    g_table = nullptr;
    setShortcutLookup(nullptr);
}

void Commands::set(std::vector<Command> commands) {
    g_table = this;
    setShortcutLookup(&shortcutOfLabel);
    m_commands = std::move(commands);
    for (Command& c : m_commands) {
        c.defaultChord = c.chord;
        c.defaultChord2 = c.chord2;
    }
}

Command* Commands::find(const char* name) {
    for (Command& c : m_commands)
        if (std::strcmp(c.name, name) == 0) return &c;
    return nullptr;
}

const char* Commands::label(const char* english) const {
    const char* text = translate ? translate(english) : english;
    return std::strcmp(text, english) == 0 ? kitText(english) : text;
}

std::string Commands::chordText(ImGuiKeyChord chord) {
    if (!chord) return std::string();
    std::string text = ImGui::GetKeyChordName(chord);
    const size_t keyAt = text.rfind('+') == std::string::npos ? 0 : text.rfind('+') + 1;
    for (const SymbolKey& symbolKey : kSymbolKeys)
        if (text.compare(keyAt, std::string::npos, symbolKey.name) == 0) return text.substr(0, keyAt) + symbolKey.symbol;
    return text;
}

std::string Commands::shortcutOf(const char* name) {
    const Command* c = find(name);
    return c ? chordText(c->chord) : std::string();
}

namespace {
void start(const Command& c) {
    crashLog(c.name);
    const std::function<void()> action = c.run; // it may replace the table
    action();
}
} // namespace

bool Commands::run(const char* name) {
    const Command* c = find(name);
    if (!c || !enabled(*c)) return false;
    start(*c);
    return true;
}

bool Commands::menuItem(const char* name, bool selected, const char* glyph) {
    const Command* c = find(name);
    IM_ASSERT(c && "a menu names a command that isn't in the table");
    if (!c || !available(*c)) return false;
    const std::string text = (glyph ? std::string(glyph) + "  " : std::string()) + label(c->name) + "###" + c->name;
    const std::string keys = chordText(c->chord);
    if (!ImGui::MenuItem(text.c_str(), keys.empty() ? nullptr : keys.c_str(), selected, enabled(*c))) return false;
    start(*c);
    return true;
}

bool Commands::runShortcuts(bool blocked) {
    if (!m_queued.empty() && ImGui::GetFrameCount() > 2 + m_queuedRun) {
        const std::string name = m_queued.front();
        m_queued.erase(m_queued.begin());
        ++m_queuedRun;
        const bool ran = run(name.c_str());
        if (onQueued) onQueued(name, ran);
        else std::printf("--command %s%s\n", name.c_str(), ran ? "" : ": unknown or not available now");
    }
    const ImGuiIO& io = ImGui::GetIO();
    if (blocked || m_recording >= 0 || ImGui::GetTopMostPopupModal()) return false;
    for (const Command& c : m_commands) {
        if (io.WantTextInput && !(c.flags & kWhileTyping)) continue;
        const ImGuiInputFlags flags = (c.flags & kRepeat) ? ImGuiInputFlags_Repeat : ImGuiInputFlags_None;
        const bool hit = (c.chord && ImGui::IsKeyChordPressed(c.chord, flags)) || (c.chord2 && ImGui::IsKeyChordPressed(c.chord2, flags));
        // The keyboard is on an item (its outline shows): Space presses that item, not the command too
        if (hit && ImGui::GetIO().NavVisible && ImGui::IsKeyPressed(ImGuiKey_Space, false) && (c.chord == ImGuiKey_Space || c.chord2 == ImGuiKey_Space)) continue;
        if (hit && enabled(c) && (!c.keysApply || c.keysApply())) {
            // Esc as a command (stop) is not a step out of the focused panel: Dear ImGui would draw its outline
            if (c.chord == ImGuiKey_Escape) ImGui::SetNavCursorVisible(false);
            start(c);
            return true;
        }
    }
    return false;
}

void Commands::warn(const std::string& message) const {
    if (onWarning) onWarning(message);
    else std::printf("%s\n", message.c_str());
}

void Commands::loadShortcuts(const std::string& path, const std::string& header) {
    m_path = path;
    m_header = header;
    if (path.empty()) return;
    std::ifstream in(pathOf(path), std::ios::binary);
    if (!in) return;
    const std::string file = pathOf(path).filename().string();
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const size_t eq = line.find(" =");
        if (eq == std::string::npos) continue;
        const std::string name = line.substr(0, eq);
        std::string text = line.substr(eq + 2);
        while (!text.empty() && text.front() == ' ') text.erase(0, 1);
        const ImGuiKeyChord chord = text.empty() ? 0 : parseChord(text);
        Command* c = find(name.c_str());
        if (!c) {
            warn(file + ": unknown command \"" + name + "\"");
        } else if (text.empty() || chord) {
            c->chord = chord;
            c->chord2 = 0;
        } else {
            warn(file + ": unknown keys \"" + text + "\" for " + name);
        }
    }
}

void Commands::save() {
    if (m_path.empty()) return;
    std::string out = m_header.empty() ? "# Shortcuts: <command> = <keys>, empty = no shortcut\n" : m_header + "\n";
    for (const Command& c : m_commands)
        if (c.chord != c.defaultChord || c.chord2 != c.defaultChord2) out += std::string(c.name) + " = " + chordText(c.chord) + "\n";
    std::error_code ec;
    std::filesystem::create_directories(pathOf(m_path).parent_path(), ec);
    std::ofstream file(pathOf(m_path), std::ios::binary | std::ios::trunc);
    if (!file || !(file << out)) warn("Could not write " + m_path);
}

void Commands::setChord(std::size_t index, ImGuiKeyChord chord) {
    m_commands[index].chord = chord;
    m_commands[index].chord2 = 0;
    save();
}

void Commands::resetChord(std::size_t index) {
    m_commands[index].chord = m_commands[index].defaultChord;
    m_commands[index].chord2 = m_commands[index].defaultChord2;
    save();
}

void drawShortcutList(Commands& commands, const ShortcutList& list) {
    std::vector<Command>& all = commands.m_commands;
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", kitText(trn("Click a shortcut, then press the new keys. Backspace removes it, Esc cancels.")));
    ImGui::PopTextWrapPos();
    // A key press while one is being picked
    if (commands.m_recording >= 0) {
        const ImGuiKeyChord pressed = pressedChord();
        const size_t index = static_cast<size_t>(commands.m_recording);
        if (pressed == ImGuiKey_Escape) {
            commands.m_recording = -1;
        } else if (pressed != 0) {
            commands.m_recording = -1;
            const ImGuiKeyChord chord = pressed == ImGuiKey_Backspace ? 0 : pressed;
            int other = -1;
            for (size_t k = 0; k < all.size(); ++k)
                if (k != index && uses(all[k], chord)) other = static_cast<int>(k);
            if (other >= 0) {
                commands.m_pendingIndex = static_cast<int>(index);
                commands.m_pendingChord = chord;
                commands.m_pendingOther = other;
                ImGui::OpenPopup("##shortcutTaken");
            } else {
                commands.setChord(index, chord);
            }
        }
    }
    if (ImGui::BeginPopupModal("##shortcutTaken", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
        const Command& taker = all[static_cast<size_t>(commands.m_pendingIndex)];
        Command& owner = all[static_cast<size_t>(commands.m_pendingOther)];
        ImGui::TextUnformatted(format(kitText(trn("%s is used by %s. Use it for %s instead?")),
                                      Commands::chordText(commands.m_pendingChord).c_str(), commands.label(owner.name),
                                      commands.label(taker.name))
                                   .c_str());
        if (ImGui::Button(kitText(trn("OK")))) {
            if (owner.chord == commands.m_pendingChord) {
                owner.chord = owner.chord2 == commands.m_pendingChord ? 0 : owner.chord2;
                owner.chord2 = 0;
            } else {
                owner.chord2 = 0;
            }
            commands.setChord(static_cast<size_t>(commands.m_pendingIndex), commands.m_pendingChord);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(kitText(trn("Cancel"))) || cancelPressed()) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14.0f);
    ImGui::InputTextWithHint("##shortcutSearch", kitText(trn("Search")), commands.m_search, sizeof(commands.m_search),
                             ImGuiInputTextFlags_EscapeClearsAll);
    const char* q = commands.m_search;
    const auto matches = [q](const char* shown, const char* name, const std::string& keys) {
        return !q[0] || fuzzyScore(shown, q) >= 0 || fuzzyScore(name, q) >= 0 || fuzzyScore(keys, q) >= 0;
    };
    // Which heading a command is under: its own, else the last one
    const int count = std::max(1, static_cast<int>(list.sections.size()));
    const auto sectionOf = [&](const Command& c) {
        if (c.section)
            for (size_t s = 0; s < list.sections.size(); ++s)
                if (std::strcmp(list.sections[s], c.section) == 0) return static_cast<int>(s);
        return count - 1;
    };
    const auto row = [&](const char* name, const char* tooltip) {
        if (list.row) return list.row(name, tooltip);
        // Command names are sentences: half the width for them, cut at the column edge and whole in a tooltip
        const ImGuiStyle& style = ImGui::GetStyle();
        const float x0 = ImGui::GetCursorPosX(), column = ImGui::GetContentRegionAvail().x * 0.55f;
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const float room = column - style.ItemSpacing.x, height = ImGui::GetFrameHeight();
        ImGui::Dummy(ImVec2(room, height));
        const bool cut = ImGui::CalcTextSize(name).x > room;
        ImDrawList* draw = ImGui::GetWindowDrawList();
        ImGui::RenderTextEllipsis(draw, ImVec2(pos.x, pos.y + style.FramePadding.y), ImVec2(pos.x + room, pos.y + height), pos.x + room, name, nullptr, nullptr);
        if (tooltip) ImGui::SetItemTooltip("%s", tooltip);
        else if (cut) ImGui::SetItemTooltip("%s", name);
        ImGui::SameLine(x0 + column);
        return std::string("##") + name;
    };
    bool any = false;
    for (int section = 0; section < count; ++section) {
        bool titled = false;
        for (size_t i = 0; i < all.size(); ++i) {
            Command& c = all[i];
            if (!Commands::available(c) || sectionOf(c) != section) continue;
            std::string keys = Commands::chordText(c.chord);
            if (c.chord2 && c.chord2 != ImGuiKey_KeypadEnter) keys += std::string(", ") + Commands::chordText(c.chord2); // Enter covers the keypad's
            if (!matches(commands.label(c.name), c.name, keys)) continue;
            if (!titled && !list.sections.empty()) ImGui::SeparatorText(commands.label(list.sections[static_cast<size_t>(section)]));
            titled = any = true;
            ImGui::PushID(static_cast<int>(i));
            // The same key on two commands (possible through the shortcuts file): the name is red
            std::string conflict;
            for (size_t k = 0; k < all.size(); ++k)
                if (k != i && Commands::available(all[k]) && !((c.flags | all[k].flags) & kSharesKey) &&
                    (uses(all[k], c.chord) || uses(all[k], c.chord2)))
                    conflict = format(kitText(trn("Same shortcut as %s")), commands.label(all[k].name));
            if (!conflict.empty()) ImGui::PushStyleColor(ImGuiCol_Text, danger());
            const std::string id = row(commands.label(c.name), conflict.empty() ? nullptr : conflict.c_str());
            if (!conflict.empty()) ImGui::PopStyleColor();
            const bool recording = commands.m_recording == static_cast<int>(i);
            const bool changed = c.chord != c.defaultChord || c.chord2 != c.defaultChord2;
            const ImGuiStyle& style = ImGui::GetStyle();
            const float reset = ImGui::GetFrameHeight() + style.ItemSpacing.x;
            const float width = std::min(ImGui::GetContentRegionAvail().x - reset, ImGui::GetFontSize() * 14.0f);
            // A frame like a value field, so it reads as something to click
            ImGui::PushStyleColor(ImGuiCol_Button, style.Colors[recording ? ImGuiCol_FrameBgActive : ImGuiCol_FrameBg]);
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, style.Colors[ImGuiCol_FrameBgHovered]);
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, style.Colors[ImGuiCol_FrameBgActive]);
            ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
            const std::string shown = recording ? std::string(kitText(trn("Press a key..."))) : (keys.empty() ? std::string("-") : keys);
            if (ImGui::Button((shown + id).c_str(), ImVec2(std::max(width, ImGui::GetFontSize() * 4.0f), 0.0f)))
                commands.m_recording = recording ? -1 : static_cast<int>(i);
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(3);
            if (changed) {
                ImGui::SameLine();
                if (iconButton(kIconReset, kitText(trn("Reset to the default shortcut")), {.iconFont = list.iconFont}))
                    commands.resetChord(i);
            }
            ImGui::PopID();
        }
    }
    bool titled = false;
    for (const FixedShortcut& f : list.fixed) {
        const char* name = commands.label(f.name);
        const char* keys = commands.label(f.keys);
        if (!matches(name, f.name, keys)) continue;
        if (!titled && list.fixedTitle) ImGui::SeparatorText(commands.label(list.fixedTitle));
        titled = any = true;
        ImGui::PushID(f.name);
        row(name, nullptr);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", keys);
        ImGui::PopID();
    }
    if (!any) ImGui::TextDisabled("%s", kitText(trn("No shortcut matches")));
}

} // namespace mkkit
