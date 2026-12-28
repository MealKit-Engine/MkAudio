#pragma once

#include "mkcontract/Coedit.h"

#include <array>
#include <bitset>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// What the Asset ops of a co-edit session made of the painted files (docs/CONTRACT.md "Painted files of a session"): the ordering server
// keeps this instead of every brush stroke, so a newcomer gets the result, however long the session is, and a server without an editor can save it.
// An op that is not valid for a file (size, range, index) changes nothing, like in the editors. Standard library only: no picture formats here.
namespace mkcontract::coedit {

struct ScatterItem {
    float x = 0, y = 0, z = 0, yaw = 0, scale = 1;
    bool operator==(const ScatterItem&) const = default;
};
// A scatter file ("@format scatter 1", "i x y z yaw scale" lines, three decimals)
bool readScatterFile(std::string_view text, std::vector<ScatterItem>& out);
std::string scatterFileText(const std::vector<ScatterItem>& items);
// The value of an "a" op: "x y z yaw scale;...", exact (nine digits)
std::string scatterOpItems(const std::vector<ScatterItem>& items, size_t from = 0, size_t count = SIZE_MAX);

// A heightmap ('h', 0..65535) or splat map ('s', RGBA8 with R in the low byte): rows from z = 0 (the picture's bottom row), x = 0 first
struct PaintImage {
    uint32_t size = 0; // samples per side
    std::vector<uint32_t> samples;
    bool valid() const { return size >= 2 && samples.size() == static_cast<size_t>(size) * size; }
};
// The hash a "k" op carries (16 hex digits)
std::string paintHash(const PaintImage& image);
std::string paintHash(const std::vector<ScatterItem>& items);

class PaintedFiles {
public:
    // A file as it was before the session painted on it
    struct Base {
        PaintImage image;               // kind 'h' and 's'
        std::vector<ScatterItem> items; // kind 't'
    };
    // Asked once per file, at the first op that names it. false: this side doesn't have the file. kind: 'h' heightmap, 's' splat map, 't' scatter.
    // Heightmaps and splat maps are only needed here by somebody who calls image(); a scatter layer without its base keeps every stroke
    using BaseReader = std::function<bool(const std::string& file, char kind, Base& out)>;
    void setBaseReader(BaseReader reader) { m_reader = std::move(reader); }

    void add(const Op& op); // an Asset op, in the server's order

    // The ops that bring an editor with the files of the session's start to the files as they are now
    std::vector<Op> snapshot() const;
    // Strokes kept one by one because the scatter layer they are on isn't known here. From kUnresolved on they are no longer kept:
    // lost() is true and snapshot() is not complete, until the layer is cleared
    static constexpr size_t kUnresolved = 100000;
    size_t unresolved() const;
    bool lost() const;

    enum class State {
        Known,     // image() or items() have the file
        NoBase,    // the file wasn't found at the first stroke
        OtherBase, // the file here is not the one the first editor painted on (its "k" hash differs)
    };
    struct File {
        std::string path;
        char kind = 'h';
        State state = State::Known;
        uint64_t changes = 0; // counts the ops that changed it
    };
    std::vector<File> files() const;
    // The whole file as it is now. false: not State::Known
    bool image(const std::string& path, char kind, PaintImage& out) const;
    bool items(const std::string& path, std::vector<ScatterItem>& out) const;
    // The file on disk is the painted one now: newcomers may have either version, so the start hashes no longer tell them anything
    void saved(const std::string& path, char kind);

private:
    static constexpr uint32_t kTile = 64;
    struct Tile {
        std::array<uint32_t, kTile * kTile> samples{};
        std::bitset<kTile * kTile> painted;
    };
    using Tiles = std::map<std::pair<uint32_t, uint32_t>, std::unique_ptr<Tile>>; // (tile z, tile x)
    struct Entry {
        State state = State::NoBase;
        uint64_t changes = 0;
        std::vector<Op> checks;          // the different "k" ops
        PaintImage base;                 // h, s
        std::map<uint32_t, Tiles> tiles; // h, s: painted samples by the map size the ops name (an editor drops those for another size)
        std::vector<ScatterItem> items;  // t
        std::vector<Op> strokes;         // t without a base
        bool lost = false;
    };
    static bool paintRect(Entry& e, char kind, std::string_view value);
    static bool paintScatter(std::vector<ScatterItem>& items, char how, std::string_view value);

    BaseReader m_reader;
    std::map<std::pair<std::string, char>, Entry> m_files;
};

} // namespace mkcontract::coedit
