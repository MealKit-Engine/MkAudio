#pragma once

// Boards of sounds to hear together: a listening aid, kept in the user's folder and not in the project. Without any drawing.
#include "mkaudio/Mixer.h"

#include <cstdio>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace mkaudio::tool {

struct BoardRow {
    std::string event;
    float volume = 1.0f;
    bool placed = false;     // else at the listener, 2D
    Vec3 at{0.0f, 0.0f, 5.0f};
    float start = 0.0f, every = 0.0f; // seconds after "Play all", and again after so many (0: once)
    // While it plays
    std::vector<Handle> sounds;
    double next = -1.0;
};
struct Board {
    std::string name;
    std::vector<BoardRow> rows;
};

inline std::vector<std::string> writeBoards(const std::vector<Board>& boards) {
    std::vector<std::string> out;
    for (const Board& b : boards) {
        out.push_back("board " + b.name);
        for (const BoardRow& r : b.rows) {
            char text[256];
            std::snprintf(text, sizeof(text), " %g %d %g %g %g %g %g", static_cast<double>(r.volume), r.placed ? 1 : 0, static_cast<double>(r.at.x), static_cast<double>(r.at.y),
                          static_cast<double>(r.at.z), static_cast<double>(r.start), static_cast<double>(r.every));
            out.push_back("row " + r.event + text);
        }
    }
    return out;
}

inline std::vector<Board> readBoards(const std::vector<std::string>& lines) {
    std::vector<Board> out;
    for (const std::string& line : lines) {
        if (line.rfind("board ", 0) == 0) {
            out.push_back({line.substr(6), {}});
        } else if (line.rfind("row ", 0) == 0 && !out.empty()) {
            std::istringstream in(line.substr(4));
            BoardRow r;
            int placed = 0;
            if (in >> r.event >> r.volume >> placed >> r.at.x >> r.at.y >> r.at.z >> r.start >> r.every) {
                r.placed = placed != 0;
                out.back().rows.push_back(std::move(r));
            }
        }
    }
    return out;
}

} // namespace mkaudio::tool
