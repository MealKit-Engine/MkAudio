// The header of names (mkaudio/Names.h)
#include "mkaudio/Names.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <map>
#include <set>

namespace mkaudio {
namespace {

// Words C++ takes, and macros of the headers a game includes with it
constexpr std::string_view kTaken[] = {
    "alignas", "alignof", "and", "and_eq", "asm", "auto", "bitand", "bitor", "bool", "break", "case", "catch", "char", "char8_t", "char16_t", "char32_t", "class",
    "co_await", "co_return", "co_yield", "compl", "concept", "const", "const_cast", "consteval", "constexpr", "constinit", "continue", "decltype", "default", "delete",
    "do", "double", "dynamic_cast", "else", "enum", "explicit", "export", "extern", "false", "float", "for", "friend", "goto", "if", "inline", "int", "long", "mutable",
    "namespace", "new", "noexcept", "not", "not_eq", "nullptr", "operator", "or", "or_eq", "private", "protected", "public", "register", "reinterpret_cast", "requires",
    "return", "short", "signed", "sizeof", "static", "static_assert", "static_cast", "struct", "switch", "template", "this", "thread_local", "throw", "true", "try",
    "typedef", "typeid", "typename", "union", "unsigned", "using", "virtual", "void", "volatile", "wchar_t", "while", "xor", "xor_eq",
    // windows.h
    "min", "max", "near", "far", "small", "interface", "hyper", "cdecl", "pascal", "ERROR", "DELETE", "IN", "OUT", "OPTIONAL", "TRUE", "FALSE", "CONST", "VOID", "NO_ERROR", "IGNORE",
    // The C library and Unix compilers
    "NULL", "EOF", "assert", "errno", "stdin", "stdout", "stderr", "linux", "unix"};

using Names = std::set<std::string>;

struct Space {
    const char* name;
    Names names;
};

std::vector<Space> spacesOf(const EventFile& file) {
    Names events, music, snapshots, buses, params, markers;
    for (const EventDef& e : file.events) {
        events.insert(e.name);
        params.insert(e.param);
        for (const ParamDef& p : e.params) params.insert(p.name);
        for (const NodeDef& n : e.nodes) params.insert(n.param);
        for (const MarkerDef& m : e.markers) markers.insert(m.name);
    }
    for (const MusicDef& m : file.music) {
        music.insert(m.name);
        params.insert(m.stemParam);
        for (const ParamDef& p : m.params) params.insert(p.name);
        for (const MarkerDef& marker : m.markers) markers.insert(marker.name);
    }
    for (const SnapshotDef& s : file.snapshots) snapshots.insert(s.name);
    for (const BusDef& b : file.buses) buses.insert(b.name);
    std::vector<Space> all;
    all.push_back({"event", std::move(events)});
    all.push_back({"music", std::move(music)});
    all.push_back({"snapshot", std::move(snapshots)});
    all.push_back({"bus", std::move(buses)});
    all.push_back({"param", std::move(params)});
    all.push_back({"marker", std::move(markers)});
    for (Space& s : all) s.names.erase(std::string());
    return all;
}

using ByConstant = std::map<std::string, std::vector<std::string>>;
ByConstant byConstant(const Space& space) {
    ByConstant all;
    for (const std::string& name : space.names) all[constantName(name)].push_back(name);
    return all;
}

std::string quoted(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (byte >= 0x20 && byte < 0x7F) {
            out += c;
        } else { // always three digits, so what follows isn't taken for a part of it
            out += '\\';
            for (int shift = 6; shift >= 0; shift -= 3) out += static_cast<char>('0' + ((byte >> shift) & 7));
        }
    }
    return out + '"';
}

} // namespace

std::string constantName(std::string_view name) {
    std::string out;
    for (const char c : name) {
        const bool fits = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (fits) out += c;
        else if (out.empty() || out.back() != '_') out += '_';
    }
    if (out.size() > 1 && out[0] == '_' && out[1] >= 'A' && out[1] <= 'Z') out.erase(0, 1); // such names belong to the compiler
    if (out.empty() || (out[0] >= '0' && out[0] <= '9')) out.insert(0, 1, '_');
    if (std::find(std::begin(kTaken), std::end(kTaken), out) != std::end(kTaken)) out += '_';
    return out;
}

std::vector<NameClashInfo> nameClashes(const EventFile& file) {
    std::vector<NameClashInfo> out;
    for (const Space& space : spacesOf(file))
        for (auto& [constant, names] : byConstant(space))
            if (names.size() > 1) out.push_back({space.name, constant, names});
    return out;
}

std::string namesHeader(const EventFile& file) {
    std::string out = "// Generated from sounds.events by mealkit_soundnames. Do not edit.\n"
                      "#pragma once\n"
                      "#ifdef MEALKIT_HEADLESS_TARGET\n"
                      "#error \"Sound names are view side: sim/ and headless code can't use them\"\n"
                      "#endif\n"
                      "namespace sounds {\n";
    for (const Space& space : spacesOf(file)) {
        const ByConstant constants = byConstant(space);
        out += std::string("namespace ") + space.name + " {\n";
        for (const std::string& name : space.names) {
            const std::string constant = constantName(name);
            const std::vector<std::string>& same = constants.at(constant);
            if (same.size() == 1) {
                out += "inline constexpr const char* " + constant + " = " + quoted(name) + ";\n";
            } else if (same.front() == name) {
                out += "// Left out, all of them would be " + constant + ":";
                for (const std::string& s : same) out += " " + quoted(s);
                out += "\n";
            }
        }
        out += std::string("} // namespace ") + space.name + "\n";
    }
    return out + "} // namespace sounds\n";
}

} // namespace mkaudio
