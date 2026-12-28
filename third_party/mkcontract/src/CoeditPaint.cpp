#include "mkcontract/CoeditPaint.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace mkcontract::coedit {
namespace {

constexpr size_t kItemsPerOp = 1000;

int digitsOf(char kind) { return kind == 'h' ? 4 : 8; } // hex digits per sample

void putHex(std::string& out, uint32_t v, int digits) {
    for (int i = digits - 1; i >= 0; --i) out += "0123456789abcdef"[(v >> (i * 4)) & 15u];
}

bool parseHex(std::string_view s, uint32_t& out) {
    out = 0;
    for (char c : s) {
        if (c >= '0' && c <= '9') out = (out << 4) | static_cast<uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f') out = (out << 4) | static_cast<uint32_t>(c - 'a' + 10);
        else return false;
    }
    return true;
}

// "<size> <x0> <z0> <w> <h> <hex>"
struct Rect {
    uint32_t size, x0, z0, w, h;
    std::string_view data;
};
bool parseRect(std::string_view value, Rect& out) {
    uint32_t v[5];
    for (uint32_t& n : v) {
        const size_t end = value.find(' ');
        if (end == std::string_view::npos || end == 0) return false;
        const auto [stop, ec] = std::from_chars(value.data(), value.data() + end, n);
        if (ec != std::errc() || stop != value.data() + end || n > 1000000000u) return false;
        value.remove_prefix(end + 1);
    }
    out = {v[0], v[1], v[2], v[3], v[4], value};
    return out.w && out.h && out.x0 + out.w <= out.size && out.z0 + out.h <= out.size; // each at most 1e9: no overflow
}

std::string rectText(uint32_t size, uint32_t x0, uint32_t z0, uint32_t w, uint32_t h) {
    std::string out;
    for (uint32_t n : {size, x0, z0, w, h}) out += std::to_string(n) + " ";
    return out;
}

// The numbers of one item, all of it
bool parseNumbers(const std::string& s, double* out, int count) {
    const char* p = s.c_str();
    for (int i = 0; i < count; ++i) {
        char* end = nullptr;
        out[i] = std::strtod(p, &end);
        if (end == p || !std::isfinite(out[i])) return false;
        p = end;
    }
    while (*p == ' ') ++p;
    return *p == 0;
}

ScatterItem itemOf(const double* v) {
    return {static_cast<float>(v[0]), static_cast<float>(v[1]), static_cast<float>(v[2]), static_cast<float>(v[3]), static_cast<float>(v[4])};
}

void mix(uint64_t& h, uint32_t v) {
    for (int i = 0; i < 4; ++i) h = (h ^ ((v >> (i * 8)) & 255u)) * 1099511628211ull;
}
std::string hashText(uint64_t h) {
    std::string out;
    putHex(out, static_cast<uint32_t>(h >> 32), 8);
    putHex(out, static_cast<uint32_t>(h), 8);
    return out;
}
constexpr uint64_t kHashStart = 14695981039346656037ull;

} // namespace

bool readScatterFile(std::string_view text, std::vector<ScatterItem>& out) {
    out.clear();
    bool format = false;
    while (!text.empty()) {
        const size_t end = std::min(text.find('\n'), text.size());
        std::string line(text.substr(0, end));
        text.remove_prefix(std::min(end + 1, text.size()));
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        if (!format) {
            if (line.rfind("@format scatter ", 0) != 0) return false;
            format = true;
            continue;
        }
        ScatterItem s;
        if (std::sscanf(line.c_str(), "i %f %f %f %f %f", &s.x, &s.y, &s.z, &s.yaw, &s.scale) == 5) out.push_back(s);
    }
    return true;
}

std::string scatterFileText(const std::vector<ScatterItem>& items) {
    std::string out = "# MealKit scatter layer: i x y z yaw scale (painted in the editor, view only)\n@format scatter 1\n";
    char line[256];
    for (const ScatterItem& s : items) {
        std::snprintf(line, sizeof(line), "i %.3f %.3f %.3f %.3f %.3f\n", static_cast<double>(s.x), static_cast<double>(s.y), static_cast<double>(s.z),
                      static_cast<double>(s.yaw), static_cast<double>(s.scale));
        out += line;
    }
    return out;
}

std::string scatterOpItems(const std::vector<ScatterItem>& items, size_t from, size_t count) {
    std::string out;
    char text[160];
    for (size_t i = from; i < items.size() && i - from < count; ++i) {
        const ScatterItem& s = items[i];
        std::snprintf(text, sizeof(text), "%.9g %.9g %.9g %.9g %.9g", static_cast<double>(s.x), static_cast<double>(s.y), static_cast<double>(s.z),
                      static_cast<double>(s.yaw), static_cast<double>(s.scale));
        if (!out.empty()) out += ';';
        out += text;
    }
    return out;
}

std::string paintHash(const PaintImage& image) {
    uint64_t h = kHashStart;
    mix(h, image.size);
    for (uint32_t v : image.samples) mix(h, v);
    return hashText(h);
}

std::string paintHash(const std::vector<ScatterItem>& items) {
    uint64_t h = kHashStart;
    mix(h, static_cast<uint32_t>(items.size()));
    for (const ScatterItem& s : items)
        for (float f : {s.x, s.y, s.z, s.yaw, s.scale}) {
            uint32_t bits;
            std::memcpy(&bits, &f, 4);
            mix(h, bits);
        }
    return hashText(h);
}

bool PaintedFiles::paintRect(Entry& e, char kind, std::string_view value) {
    Rect r;
    const size_t digits = static_cast<size_t>(digitsOf(kind));
    if (!parseRect(value, r) || r.data.size() != static_cast<uint64_t>(r.w) * r.h * digits) return false;
    std::vector<uint32_t> samples(static_cast<size_t>(r.w) * r.h); // read first: a bad digit anywhere drops the op
    for (size_t i = 0; i < samples.size(); ++i)
        if (!parseHex(r.data.substr(i * digits, digits), samples[i])) return false;
    Tiles& tiles = e.tiles[r.size];
    for (uint32_t tz = r.z0 / kTile; tz <= (r.z0 + r.h - 1) / kTile; ++tz)
        for (uint32_t tx = r.x0 / kTile; tx <= (r.x0 + r.w - 1) / kTile; ++tx) {
            std::unique_ptr<Tile>& tile = tiles[{tz, tx}];
            if (!tile) tile = std::make_unique<Tile>();
            const uint32_t x0 = std::max(r.x0, tx * kTile), x1 = std::min(r.x0 + r.w, (tx + 1) * kTile);
            const uint32_t z0 = std::max(r.z0, tz * kTile), z1 = std::min(r.z0 + r.h, (tz + 1) * kTile);
            for (uint32_t z = z0; z < z1; ++z)
                for (uint32_t x = x0; x < x1; ++x) {
                    const size_t at = static_cast<size_t>(z - tz * kTile) * kTile + (x - tx * kTile);
                    tile->samples[at] = samples[static_cast<size_t>(z - r.z0) * r.w + (x - r.x0)];
                    tile->painted.set(at);
                }
        }
    return true;
}

// The same rules as the editors' (MkRender tool/AssetOps.cpp applyScatter)
bool PaintedFiles::paintScatter(std::vector<ScatterItem>& items, char how, std::string_view value) {
    const std::vector<std::string> list = splitList(value, ';');
    double v[6];
    switch (how) {
    case 'a': {
        std::vector<ScatterItem> add;
        for (const std::string& t : list) {
            if (!parseNumbers(t, v, 5)) return false;
            add.push_back(itemOf(v));
        }
        items.insert(items.end(), add.begin(), add.end());
        return true;
    }
    case 'e': {
        if (!parseNumbers(std::string(value), v, 3) || v[2] < 0) return false;
        const float cx = static_cast<float>(v[0]), cz = static_cast<float>(v[1]), r = static_cast<float>(v[2]);
        std::erase_if(items, [&](const ScatterItem& s) {
            const float dx = s.x - cx, dz = s.z - cz;
            return dx * dx + dz * dz < r * r;
        });
        return true;
    }
    case 'c': items.clear(); return true;
    case 't':
        if (!parseNumbers(std::string(value), v, 1) || v[0] < 0 || v[0] > static_cast<double>(items.size())) return false;
        items.resize(items.size() - static_cast<size_t>(v[0]));
        return true;
    case 'r': {
        std::vector<std::pair<size_t, ScatterItem>> put; // ascending places in the finished list
        for (const std::string& t : list) {
            if (!parseNumbers(t, v, 6) || v[0] < 0 || v[0] > 1e9) return false;
            const size_t at = static_cast<size_t>(v[0]);
            if (at > items.size() + put.size() || (!put.empty() && at <= put.back().first)) return false;
            put.emplace_back(at, itemOf(v + 1));
        }
        std::vector<ScatterItem> out;
        out.reserve(items.size() + put.size());
        size_t old = 0;
        for (const auto& [at, item] : put) {
            while (out.size() < at) out.push_back(items[old++]);
            out.push_back(item);
        }
        out.insert(out.end(), items.begin() + static_cast<std::ptrdiff_t>(old), items.end());
        items = std::move(out);
        return true;
    }
    case 'x': {
        std::vector<size_t> gone; // ascending
        for (const std::string& t : list) {
            if (!parseNumbers(t, v, 1) || v[0] < 0 || v[0] >= static_cast<double>(items.size())) return false;
            const size_t at = static_cast<size_t>(v[0]);
            if (!gone.empty() && at <= gone.back()) return false;
            gone.push_back(at);
        }
        size_t next = 0, to = 0;
        for (size_t i = 0; i < items.size(); ++i) {
            if (next < gone.size() && gone[next] == i) ++next;
            else items[to++] = items[i];
        }
        items.resize(to);
        return true;
    }
    }
    return false;
}

void PaintedFiles::add(const Op& op) {
    if (op.type != OpType::Asset || op.how.size() != 1) return;
    const char how = op.how[0];
    const bool check = how == 'k';
    if (check && (op.value.size() < 3 || !std::strchr("hst", op.value[0]) || op.value[1] != ' ')) return;
    const char kind = check ? op.value[0] : how == 'h' || how == 's' ? how : 't';
    const auto [at, first] = m_files.try_emplace({op.key, kind});
    Entry& e = at->second;
    if (first) {
        Base base;
        const bool have = m_reader && m_reader(op.key, kind, base) && (kind == 't' || base.image.valid());
        const std::string wanted = check ? op.value.substr(2) : std::string();
        if (have) {
            const bool same = !check || wanted == (kind == 't' ? paintHash(base.items) : paintHash(base.image));
            e.state = same ? State::Known : State::OtherBase;
        } else if (kind == 't' && check && wanted == paintHash(std::vector<ScatterItem>{})) {
            e.state = State::Known; // a layer that is still empty
        }
        if (have && e.state == State::Known) {
            e.base = std::move(base.image);
            e.items = std::move(base.items);
        }
    }
    if (kind == 't' && how == 'c') { // from here on the layer is known, whatever it was
        e.state = State::Known;
        e.lost = false;
        e.strokes.clear();
    }
    if (kind == 't' && e.state != State::Known) {
        if (e.strokes.size() >= kUnresolved) e.lost = true;
        else e.strokes.push_back(op);
        if (!check) ++e.changes;
        return;
    }
    if (check) {
        if (std::find(e.checks.begin(), e.checks.end(), op) == e.checks.end()) e.checks.push_back(op);
        return;
    }
    if (kind == 't' ? paintScatter(e.items, how, op.value) : paintRect(e, kind, op.value)) ++e.changes;
}

std::vector<Op> PaintedFiles::snapshot() const {
    std::vector<Op> out;
    const auto put = [&](const std::string& file, std::string value, char how) { out.push_back({OpType::Asset, 0, file, std::move(value), 0, std::string(1, how)}); };
    for (const auto& [key, e] : m_files) {
        const auto& [file, kind] = key;
        if (kind == 't') {
            if (e.state != State::Known) {
                out.insert(out.end(), e.strokes.begin(), e.strokes.end());
            } else if (!e.changes) {
                out.insert(out.end(), e.checks.begin(), e.checks.end());
            } else { // the whole layer: right for any version of the file, so there is nothing to compare
                put(file, "", 'c');
                for (size_t i = 0; i < e.items.size(); i += kItemsPerOp) put(file, scatterOpItems(e.items, i, kItemsPerOp), 'a');
            }
            continue;
        }
        out.insert(out.end(), e.checks.begin(), e.checks.end());
        for (const auto& [size, tiles] : e.tiles)
            for (const auto& [at, tile] : tiles) {
                std::bitset<kTile * kTile> left = tile->painted;
                for (uint32_t z = 0; z < kTile; ++z)
                    for (uint32_t x = 0; x < kTile; ++x) {
                        const auto isLeft = [&](uint32_t px, uint32_t pz) { return px < kTile && pz < kTile && left.test(pz * kTile + px); };
                        if (!isLeft(x, z)) continue;
                        uint32_t w = 1, h = 1; // the widest run, then as many rows as have it whole
                        while (isLeft(x + w, z)) ++w;
                        const auto rowHasIt = [&](uint32_t row) {
                            for (uint32_t i = 0; i < w; ++i)
                                if (!isLeft(x + i, row)) return false;
                            return true;
                        };
                        while (rowHasIt(z + h)) ++h;
                        std::string value = rectText(size, at.second * kTile + x, at.first * kTile + z, w, h);
                        for (uint32_t row = z; row < z + h; ++row)
                            for (uint32_t i = x; i < x + w; ++i) {
                                putHex(value, tile->samples[row * kTile + i], digitsOf(kind));
                                left.reset(row * kTile + i);
                            }
                        put(file, std::move(value), kind);
                    }
            }
    }
    return out;
}

size_t PaintedFiles::unresolved() const {
    size_t n = 0;
    for (const auto& [key, e] : m_files) n += e.strokes.size();
    return n;
}

bool PaintedFiles::lost() const {
    return std::any_of(m_files.begin(), m_files.end(), [](const auto& f) { return f.second.lost; });
}

std::vector<PaintedFiles::File> PaintedFiles::files() const {
    std::vector<File> out;
    for (const auto& [key, e] : m_files) out.push_back({key.first, key.second, e.state, e.changes});
    return out;
}

bool PaintedFiles::image(const std::string& path, char kind, PaintImage& out) const {
    const auto at = m_files.find({path, kind});
    if (at == m_files.end() || at->second.state != State::Known || !at->second.base.valid()) return false;
    out = at->second.base;
    const auto painted = at->second.tiles.find(out.size);
    if (painted == at->second.tiles.end()) return true;
    for (const auto& [where, tile] : painted->second)
        for (size_t i = 0; i < tile->samples.size(); ++i)
            if (tile->painted.test(i)) out.samples[(where.first * kTile + i / kTile) * out.size + where.second * kTile + i % kTile] = tile->samples[i];
    return true;
}

bool PaintedFiles::items(const std::string& path, std::vector<ScatterItem>& out) const {
    const auto at = m_files.find({path, 't'});
    if (at == m_files.end() || at->second.state != State::Known) return false;
    out = at->second.items;
    return true;
}

void PaintedFiles::saved(const std::string& path, char kind) {
    if (const auto at = m_files.find({path, kind}); at != m_files.end()) at->second.checks.clear();
}

} // namespace mkcontract::coedit
