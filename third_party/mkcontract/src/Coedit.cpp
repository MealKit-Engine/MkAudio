#include "mkcontract/Coedit.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cctype>
#include <cstring>

namespace mkcontract::coedit {
namespace {

// The keys of an entity in the order the tools' writers write them. "override" and "field" lines repeat, each with its own name,
// and keep their own order among themselves
struct EntityKey {
    const char* name;
    bool optional = false; // the line may be absent
    bool named = false;    // "<key> <name>": one line for each name
};
constexpr EntityKey kEntityKeys[] = {{"id"},       {"name"},     {"kind"},  {"parent", true}, {"folder", true}, {"layer", true}, {"prefab", true}, {"override", true, true},
                                     {"position"}, {"rotation"}, {"scale"}, {"model", true},  {"color"},        {"flags"},       {"field", true, true}};
constexpr int kEntityKeyCount = static_cast<int>(sizeof(kEntityKeys) / sizeof(kEntityKeys[0]));
constexpr int kFieldRank = kEntityKeyCount - 1;
constexpr int kOverrideRank = 7;
static_assert(std::string_view(kEntityKeys[kOverrideRank].name) == "override");

int entityRank(const std::string& key) {
    for (int i = 0; i < kEntityKeyCount; ++i) {
        const EntityKey& k = kEntityKeys[i];
        if (!k.named && key == k.name) return i;
        const size_t n = std::strlen(k.name);
        if (k.named && key.size() > n + 1 && key.compare(0, n, k.name) == 0 && key[n] == ' ' && key.find(' ', n + 1) == std::string::npos) return i;
    }
    return -1;
}

bool entityMandatory(const std::string& key) {
    const int r = entityRank(key);
    return r >= 0 && !kEntityKeys[r].optional;
}

// An "override" line has no value: nothing after its name, not even a space
std::string lineText(const std::string& key, const std::string& value) {
    return value.empty() && key.compare(0, 9, "override ") == 0 ? key : key + " " + value;
}

int headerRank(const std::string& key) {
    static const char* const keys[] = {"sun", "sunColor", "sky", "groundColor", "fog", "hdri", "hdriIntensity", "hdriRotation"};
    for (int i = 0; i < 8; ++i)
        if (key == keys[i]) return i;
    if (key.size() > 5 && key.compare(0, 5, "post ") == 0 && key.find(' ', 5) == std::string::npos) return 8;
    return -1;
}

// Only "hdri" may be absent. hdriIntensity and hdriRotation are always kept (defaults 1 and 0) but written only while "hdri" is there
bool headerMandatory(const std::string& key) {
    const int r = headerRank(key);
    return r >= 0 && r != 5;
}

bool parseId(std::string_view text, uint32_t& out) {
    if (text.empty()) return false;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), out);
    return ec == std::errc() && end == text.data() + text.size();
}

// A line the way the scene readers see it: trailing \r, \n and spaces and leading blanks removed; "" for empty lines and comments
std::string_view cleanLine(std::string_view raw) {
    while (!raw.empty() && (raw.back() == '\r' || raw.back() == '\n' || raw.back() == ' ')) raw.remove_suffix(1);
    const size_t start = raw.find_first_not_of(" \t");
    if (start == std::string_view::npos || raw[start] == '#') return {};
    return raw.substr(start);
}

// A value as it reads back from a file: no blanks at its end. false: it holds a line break, so it would become a line of its own
bool cleanValue(std::string& value) {
    while (!value.empty() && (value.back() == '\r' || value.back() == '\n' || value.back() == ' ')) value.pop_back();
    return value.find('\n') == std::string::npos;
}

std::vector<std::string_view> splitOn(std::string_view text, char sep) {
    std::vector<std::string_view> out;
    size_t from = 0;
    for (;;) {
        const size_t at = text.find(sep, from);
        if (at == std::string_view::npos) {
            out.push_back(text.substr(from));
            return out;
        }
        out.push_back(text.substr(from, at - from));
        from = at + 1;
    }
}

std::string escape(std::string_view s) {
    std::string out;
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else out += c;
    }
    return out;
}

bool unescape(std::string_view s, std::string& out) {
    out.clear();
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\\') {
            out += s[i];
            continue;
        }
        if (++i == s.size()) return false;
        switch (s[i]) {
        case '\\': out += '\\'; break;
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        case 't': out += '\t'; break;
        default: return false;
        }
    }
    return true;
}

std::string idText(uint32_t id) { return id ? std::to_string(id) : "env"; }

bool parseOpId(std::string_view text, uint32_t& id) {
    if (text == "env") {
        id = 0;
        return true;
    }
    return parseId(text, id);
}

} // namespace

std::string escapeText(std::string_view s) { return escape(s); }
bool unescapeText(std::string_view s, std::string& out) { return unescape(s, out); }

std::string opText(const Op& op) {
    switch (op.type) {
    case OpType::Set:
        return "set\t" + idText(op.id) + "\t" + escape(op.key) + "\t" + escape(op.value) + (op.before ? "\t" + std::to_string(op.before) : std::string());
    case OpType::Unset: return "unset\t" + idText(op.id) + "\t" + escape(op.key);
    case OpType::Create: return "create\t" + std::to_string(op.id) + "\t" + std::to_string(op.before) + "\t" + escape(op.value);
    case OpType::Delete: return "delete\t" + std::to_string(op.id);
    case OpType::Move: return "move\t" + std::to_string(op.id) + "\t" + std::to_string(op.before);
    case OpType::Elem:
        return "elem\t" + std::to_string(op.id) + "\t" + escape(op.key) + "\t" + escape(op.how) + "\t" + std::to_string(op.before) + "\t" + escape(op.value);
    case OpType::Table: return "table\t" + escape(op.key) + "\t" + escape(op.how) + "\t" + escape(op.value);
    case OpType::Asset: return "asset\t" + escape(op.key) + "\t" + escape(op.how) + "\t" + escape(op.value);
    }
    return {};
}

bool parseOp(std::string_view line, Op& out, std::string& error) {
    const std::vector<std::string_view> p = splitOn(line, '\t');
    Op op;
    const auto fail = [&](const char* why) {
        error = why;
        return false;
    };
    const auto need = [&](size_t n) { return p.size() >= n; };
    if (p[0] == "set") {
        op.type = OpType::Set;
        if (!need(3) || !parseOpId(p[1], op.id)) return fail("set: bad id");
        if (!unescape(p[2], op.key) || op.key.empty()) return fail("set: bad key");
        if (p.size() > 3 && !unescape(p[3], op.value)) return fail("set: bad value");
        if (p.size() > 4 && !parseId(p[4], op.before)) return fail("set: bad before");
    } else if (p[0] == "unset") {
        op.type = OpType::Unset;
        if (!need(3) || !parseOpId(p[1], op.id)) return fail("unset: bad id");
        if (!unescape(p[2], op.key) || op.key.empty()) return fail("unset: bad key");
    } else if (p[0] == "create") {
        op.type = OpType::Create;
        if (!need(4) || !parseId(p[1], op.id) || !op.id) return fail("create: bad id");
        if (!parseId(p[2], op.before)) return fail("create: bad before");
        if (!unescape(p[3], op.value)) return fail("create: bad block");
    } else if (p[0] == "delete") {
        op.type = OpType::Delete;
        if (!need(2) || !parseId(p[1], op.id) || !op.id) return fail("delete: bad id");
    } else if (p[0] == "move") {
        op.type = OpType::Move;
        if (!need(3) || !parseId(p[1], op.id) || !op.id) return fail("move: bad id");
        if (!parseId(p[2], op.before)) return fail("move: bad before");
    } else if (p[0] == "elem") {
        op.type = OpType::Elem;
        if (!need(6) || !parseId(p[1], op.id) || !op.id) return fail("elem: bad id");
        if (!unescape(p[2], op.key) || op.key.empty() || !unescape(p[3], op.how) || op.how.size() != 2 || !std::strchr("sid", op.how[0])) return fail("elem: bad key or how");
        if (!parseId(p[4], op.before)) return fail("elem: bad index");
        if (!unescape(p[5], op.value)) return fail("elem: bad value");
    } else if (p[0] == "table") {
        op.type = OpType::Table;
        if (!need(4) || !unescape(p[1], op.key) || op.key.empty()) return fail("table: bad file");
        if (!unescape(p[2], op.how) || op.how.size() != 1 || !std::strchr("oriusdm", op.how[0])) return fail("table: bad how");
        if (!unescape(p[3], op.value)) return fail("table: bad value");
    } else if (p[0] == "asset") {
        op.type = OpType::Asset;
        if (!need(4) || !unescape(p[1], op.key) || op.key.empty()) return fail("asset: bad file");
        if (!unescape(p[2], op.how) || op.how.size() != 1 || !std::strchr("hsaerctxk", op.how[0])) return fail("asset: bad how");
        if (!unescape(p[3], op.value)) return fail("asset: bad value");
    } else {
        return fail("unknown op");
    }
    out = std::move(op);
    return true;
}

std::string opsText(const std::vector<Op>& ops) {
    std::string out;
    for (const Op& op : ops) out += opText(op) + "\n";
    return out;
}

bool parseOps(std::string_view text, std::vector<Op>& out, std::string& error) {
    std::vector<Op> ops;
    int lineNo = 0;
    for (std::string_view raw : splitOn(text, '\n')) {
        ++lineNo;
        while (!raw.empty() && raw.back() == '\r') raw.remove_suffix(1);
        if (raw.empty() || raw[0] == '#') continue;
        Op op;
        std::string why;
        if (!parseOp(raw, op, why)) {
            error = "line " + std::to_string(lineNo) + ": " + why;
            return false;
        }
        ops.push_back(std::move(op));
    }
    out = std::move(ops);
    return true;
}

// ---------------------------------------------------------------- Doc

int Doc::indexOf(uint32_t id) const {
    if (!id) return -1;
    for (size_t i = 0; i < m_entities.size(); ++i)
        if (m_entities[i].id == id) return static_cast<int>(i);
    return -1;
}

bool Doc::parseEntity(const std::vector<std::string>& lines, Entity& out) {
    Entity e;
    for (const std::string& l : lines) {
        const size_t space = l.find(' ');
        const std::string key = l.substr(0, space);
        const std::string rest = space == std::string::npos ? std::string() : l.substr(space + 1);
        if (key == "field" || key == "override") {
            const size_t sp = rest.find(' ');
            const std::string path = rest.substr(0, sp);
            if (path.empty()) return false;
            e.lines.push_back({key + " " + path, sp == std::string::npos ? std::string() : rest.substr(sp + 1)});
        } else if (entityRank(key) >= 0) {
            const auto at = std::find_if(e.lines.begin(), e.lines.end(), [&](const Line& x) { return x.key == key; });
            if (at != e.lines.end()) at->value = rest;
            else e.lines.push_back({key, rest});
        } // other keys: dropped, like the readers
    }
    std::stable_sort(e.lines.begin(), e.lines.end(), [](const Line& a, const Line& b) { return entityRank(a.key) < entityRank(b.key); });
    for (const Line& l : e.lines)
        if (l.key == "id" && !parseId(l.value, e.id)) e.id = 0;
    out = std::move(e);
    return true;
}

bool Doc::parse(std::string_view sceneText, std::string& error) {
    Doc doc;
    bool formatSeen = false;
    bool inEntity = false;
    std::vector<std::string> block;
    int lineNo = 0;
    for (std::string_view raw : splitOn(sceneText, '\n')) {
        ++lineNo;
        const std::string_view l = cleanLine(raw);
        if (l.empty()) continue;
        const auto fail = [&](const std::string& why) {
            error = "line " + std::to_string(lineNo) + ": " + why;
            return false;
        };
        if (l[0] == '@') {
            char kind[32] = {};
            unsigned version = 0;
            const std::string copy(l);
            if (std::sscanf(copy.c_str(), "@format %31s %u", kind, &version) != 2 || std::strcmp(kind, "scene") != 0) return fail("not a scene file");
            doc.m_version = version;
            formatSeen = true;
            continue;
        }
        const size_t space = l.find(' ');
        const std::string key(l.substr(0, space));
        const std::string rest = space == std::string_view::npos ? std::string() : std::string(l.substr(space + 1));
        if (key == "version") continue;
        if (key == "entity") {
            if (inEntity) return fail("entity inside an entity");
            inEntity = true;
            block.clear();
        } else if (key == "end") {
            if (!inEntity) return fail("end without entity");
            Entity e;
            if (!parseEntity(block, e)) return fail("invalid field");
            doc.m_entities.push_back(std::move(e));
            inEntity = false;
        } else if (inEntity) {
            block.emplace_back(l);
        } else if (key == "post") {
            const size_t sp = rest.find(' ');
            const std::string field = rest.substr(0, sp);
            const std::string hk = "post " + field;
            if (field.empty()) continue;
            const std::string value = sp == std::string::npos ? std::string() : rest.substr(sp + 1);
            const auto at = std::find_if(doc.m_header.begin(), doc.m_header.end(), [&](const Line& x) { return x.key == hk; });
            if (at != doc.m_header.end()) at->value = value;
            else doc.m_header.push_back({hk, value});
        } else if (headerRank(key) >= 0) {
            const auto at = std::find_if(doc.m_header.begin(), doc.m_header.end(), [&](const Line& x) { return x.key == key; });
            if (at != doc.m_header.end()) at->value = rest;
            else doc.m_header.push_back({key, rest});
        }
    }
    if (!formatSeen) {
        error = "not a scene file (no @format line)";
        return false;
    }
    if (inEntity) {
        error = "missing 'end' at end of file";
        return false;
    }
    for (const char* key : {"hdriIntensity", "hdriRotation"})
        if (std::none_of(doc.m_header.begin(), doc.m_header.end(), [&](const Line& x) { return x.key == key; }))
            doc.m_header.push_back({key, std::strcmp(key, "hdriIntensity") == 0 ? "1" : "0"});
    std::stable_sort(doc.m_header.begin(), doc.m_header.end(), [](const Line& a, const Line& b) { return headerRank(a.key) < headerRank(b.key); });
    uint32_t maxId = 0;
    for (const Entity& e : doc.m_entities) maxId = std::max(maxId, e.id);
    for (Entity& e : doc.m_entities) {
        if (e.id) continue;
        e.id = ++maxId; // like the readers
        const auto at = std::find_if(e.lines.begin(), e.lines.end(), [](const Line& x) { return x.key == "id"; });
        if (at != e.lines.end()) at->value = std::to_string(e.id);
        else e.lines.insert(e.lines.begin(), {"id", std::to_string(e.id)});
    }
    *this = std::move(doc);
    return true;
}

namespace {
void writeEntity(std::string& out, const std::vector<std::pair<const std::string*, const std::string*>>& lines) {
    out += "entity\n";
    for (const auto& [k, v] : lines) out += lineText(*k, *v) + "\n";
    out += "end\n";
}
} // namespace

std::string Doc::text() const {
    std::string out = "# MealKit scene\n@format scene " + std::to_string(m_version) + "\n\n";
    for (const Line& l : m_header)
        if (visible(l)) out += l.key + " " + l.value + "\n";
    for (const Entity& e : m_entities) {
        out += "\n";
        std::vector<std::pair<const std::string*, const std::string*>> lines;
        for (const Line& l : e.lines) lines.emplace_back(&l.key, &l.value);
        writeEntity(out, lines);
    }
    return out;
}

std::vector<uint32_t> Doc::ids() const {
    std::vector<uint32_t> out;
    for (const Entity& e : m_entities) out.push_back(e.id);
    return out;
}

bool Doc::visible(const Line& l) const {
    if (l.key != "hdriIntensity" && l.key != "hdriRotation") return true;
    return std::any_of(m_header.begin(), m_header.end(), [](const Line& x) { return x.key == "hdri"; });
}

bool Doc::hasLine(uint32_t id, const std::string& key) const {
    const std::vector<Line>* lines = &m_header;
    if (id) {
        const int i = indexOf(id);
        if (i < 0) return false;
        lines = &m_entities[static_cast<size_t>(i)].lines;
    }
    return std::any_of(lines->begin(), lines->end(), [&](const Line& l) { return l.key == key && (id || visible(l)); });
}

std::string Doc::value(uint32_t id, const std::string& key) const {
    const std::vector<Line>* lines = &m_header;
    if (id) {
        const int i = indexOf(id);
        if (i < 0) return {};
        lines = &m_entities[static_cast<size_t>(i)].lines;
    }
    for (const Line& l : *lines)
        if (l.key == key) return id || visible(l) ? l.value : std::string();
    return {};
}

std::string Doc::entityText(uint32_t id) const {
    const int i = indexOf(id);
    if (i < 0) return {};
    std::string out;
    std::vector<std::pair<const std::string*, const std::string*>> lines;
    for (const Line& l : m_entities[static_cast<size_t>(i)].lines) lines.emplace_back(&l.key, &l.value);
    writeEntity(out, lines);
    return out;
}

uint32_t Doc::nextId(uint32_t id) const {
    const int i = indexOf(id);
    return i >= 0 && static_cast<size_t>(i) + 1 < m_entities.size() ? m_entities[static_cast<size_t>(i) + 1].id : 0;
}

bool Doc::setLine(std::vector<Line>& lines, bool header, const std::string& key, const std::string& given, uint32_t before, std::string* why) {
    const auto rankOf = [&](const std::string& k) { return header ? headerRank(k) : entityRank(k); };
    const int rank = rankOf(key);
    if (rank < 0 || (!header && key == "id") || key.find_first_of("\n\r") != std::string::npos) {
        if (why) *why = "key '" + key + "' is not editable";
        return false;
    }
    std::string value = given;
    if (!cleanValue(value)) {
        if (why) *why = "the value has a line break";
        return false;
    }
    for (Line& l : lines)
        if (l.key == key) {
            l.value = value;
            return true;
        }
    size_t at = 0;
    if (!header && before && (rank == kFieldRank || rank == kOverrideRank)) { // in front of the N-th line of its kind, or behind the last one
        uint32_t seen = 0;
        for (; at < lines.size() && rankOf(lines[at].key) <= rank; ++at)
            if (rankOf(lines[at].key) == rank && ++seen == before) break;
    } else {
        while (at < lines.size() && rankOf(lines[at].key) <= rank) ++at;
    }
    lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(at), {key, value});
    return true;
}

std::vector<std::string> splitList(std::string_view text, char separator) {
    std::vector<std::string> out;
    if (text.empty()) return out;
    size_t from = 0;
    for (;;) {
        const size_t at = text.find(separator, from);
        if (at == std::string_view::npos) {
            out.emplace_back(text.substr(from));
            return out;
        }
        out.emplace_back(text.substr(from, at - from));
        from = at + 1;
    }
}

std::string joinList(const std::vector<std::string>& items, char separator) {
    std::string out;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i) out += separator;
        out += items[i];
    }
    return out;
}

std::string tableParts(const std::vector<std::string>& parts) {
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) out += (i ? "\t" : "") + escape(parts[i]);
    return out;
}

bool splitTableParts(std::string_view value, std::vector<std::string>& parts) {
    parts.clear();
    for (std::string_view p : splitOn(value, '\t')) {
        std::string one;
        if (!unescape(p, one)) return false;
        parts.push_back(std::move(one));
    }
    return true;
}

// ---------------------------------------------------------------- Tables

namespace {
bool validRowId(const std::string& id) {
    return !id.empty() && std::all_of(id.begin(), id.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.'; });
}
bool oneLine(const std::string& s) { return s.find_first_of("\n\r") == std::string::npos; }
// Not what reads back as a comment, the format line or the start of a row
bool validPath(const std::string& s) { return !s.empty() && s.find_first_of(" \t\n\r") == std::string::npos && s[0] != '#' && s[0] != '@' && s != "row"; }
// "path value" -> (path, value)
std::pair<std::string, std::string> splitLine(const std::string& line) {
    const size_t sp = line.find(' ');
    return sp == std::string::npos ? std::make_pair(line, std::string()) : std::make_pair(line.substr(0, sp), line.substr(sp + 1));
}
} // namespace

int TableDoc::indexOf(const std::string& id) const {
    for (size_t i = 0; i < m_rows.size(); ++i)
        if (m_rows[i].id == id) return static_cast<int>(i);
    return -1;
}

bool TableDoc::parse(std::string_view text, std::string& error) {
    m_head.clear();
    m_rows.assign(1, Row{});
    Row* current = &m_rows[0];
    bool skipping = false; // the fields of a row whose id was there already
    bool started = false;
    size_t at = 0;
    while (at <= text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string_view::npos) end = text.size();
        std::string line(text.substr(at, end - at));
        at = end + 1;
        while (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        if (line[0] == '#' || line[0] == '@') {
            if (!started) m_head.push_back(line);
            continue;
        }
        started = true;
        if (line.compare(0, 4, "row ") == 0) {
            const std::string id = line.substr(4);
            if (!validRowId(id)) {
                error = "bad row id: " + id;
                return false;
            }
            skipping = indexOf(id) >= 0;
            if (!skipping) {
                m_rows.push_back(Row{id, {}});
                current = &m_rows.back();
            }
            continue;
        }
        if (skipping) continue;
        const auto [path, value] = splitLine(line);
        if (path.empty() || path.find('\r') != std::string::npos) continue; // not a line any writer makes
        const auto dup = std::find_if(current->lines.begin(), current->lines.end(), [&name = path](const auto& l) { return l.first == name; });
        if (dup != current->lines.end()) dup->second = value;
        else current->lines.emplace_back(path, value);
    }
    return true;
}

std::string TableDoc::text() const {
    std::string out;
    for (const std::string& h : m_head) out += h + "\n";
    for (const auto& l : m_rows[0].lines) out += l.first + (l.second.empty() ? "" : " " + l.second) + "\n";
    for (size_t i = 1; i < m_rows.size(); ++i) {
        out += "\nrow " + m_rows[i].id + "\n";
        for (const auto& l : m_rows[i].lines) out += l.first + (l.second.empty() ? "" : " " + l.second) + "\n";
    }
    return out;
}

std::vector<std::string> TableDoc::rowIds() const {
    std::vector<std::string> ids;
    for (size_t i = 1; i < m_rows.size(); ++i) ids.push_back(m_rows[i].id);
    return ids;
}

bool TableDoc::hasLine(const std::string& row, const std::string& path) const {
    const int i = indexOf(row);
    if (i < 0) return false;
    for (const auto& l : m_rows[static_cast<size_t>(i)].lines)
        if (l.first == path) return true;
    return false;
}

std::string TableDoc::value(const std::string& row, const std::string& path) const {
    const int i = indexOf(row);
    if (i >= 0)
        for (const auto& l : m_rows[static_cast<size_t>(i)].lines)
            if (l.first == path) return l.second;
    return {};
}

bool TableDoc::apply(const Op& op, std::string* why) {
    const auto drop = [&](const char* reason) {
        if (why) *why = reason;
        return false;
    };
    if (op.type != OpType::Table || op.how.size() != 1) return drop("not a table op");
    if (op.how[0] == 'r') {
        TableDoc next;
        std::string error;
        if (!next.parse(op.value, error)) return drop("bad table text");
        *this = std::move(next);
        return true;
    }
    std::vector<std::string> p;
    if (!splitTableParts(op.value, p)) return drop("bad parts");
    switch (op.how[0]) {
    case 's': {
        if (p.size() != 3 || !validPath(p[1]) || !oneLine(p[2])) return drop("bad cell");
        const int r = indexOf(p[0]);
        if (r < 0) return drop("no such row");
        for (auto& l : m_rows[static_cast<size_t>(r)].lines)
            if (l.first == p[1]) {
                l.second = p[2];
                return true;
            }
        m_rows[static_cast<size_t>(r)].lines.emplace_back(p[1], p[2]);
        return true;
    }
    case 'u': {
        if (p.size() != 2) return drop("bad cell");
        const int r = indexOf(p[0]);
        if (r < 0) return drop("no such row");
        auto& lines = m_rows[static_cast<size_t>(r)].lines;
        const auto it = std::find_if(lines.begin(), lines.end(), [&](const auto& l) { return l.first == p[1]; });
        if (it == lines.end()) return drop("no such line");
        lines.erase(it);
        return true;
    }
    case 'i': {
        if (p.size() != 3 || !validRowId(p[0])) return drop("bad row");
        if (indexOf(p[0]) >= 0) return drop("row exists");
        const int before = p[1].empty() ? -1 : indexOf(p[1]);
        Row row{p[0], {}};
        for (std::string_view l : splitOn(p[2], '\n')) {
            while (!l.empty() && l.back() == '\r') l.remove_suffix(1);
            if (l.empty()) continue;
            auto [path, value] = splitLine(std::string(l));
            if (!validPath(path)) return drop("bad line");
            const auto dup = std::find_if(row.lines.begin(), row.lines.end(), [&](const auto& x) { return x.first == path; });
            if (dup != row.lines.end()) dup->second = value;
            else row.lines.emplace_back(path, value);
        }
        m_rows.insert(before > 0 ? m_rows.begin() + before : m_rows.end(), std::move(row)); // a before that isn't there means last
        return true;
    }
    case 'd': {
        if (p.size() != 1 || p[0].empty()) return drop("bad row");
        const int r = indexOf(p[0]);
        if (r < 0) return drop("no such row");
        m_rows.erase(m_rows.begin() + r);
        return true;
    }
    case 'm': {
        if (p.size() != 2 || p[0].empty()) return drop("bad row");
        const int r = indexOf(p[0]);
        if (r < 0) return drop("no such row");
        if (p[1] == p[0]) return true;
        if (!p[1].empty() && indexOf(p[1]) < 0) return drop("no such place");
        Row row = std::move(m_rows[static_cast<size_t>(r)]);
        m_rows.erase(m_rows.begin() + r);
        const int before = p[1].empty() ? -1 : indexOf(p[1]);
        m_rows.insert(before > 0 ? m_rows.begin() + before : m_rows.end(), std::move(row));
        return true;
    }
    }
    return drop("unknown table op");
}

bool applyElem(std::string& text, std::string_view how, uint32_t index, std::string_view value) {
    if (how.size() != 2) return false;
    std::vector<std::string> items = splitList(text, how[1]);
    switch (how[0]) {
    case 's':
        if (index >= items.size()) return false;
        items[index] = value;
        break;
    case 'i':
        if (index > items.size()) return false;
        items.insert(items.begin() + index, std::string(value));
        break;
    case 'd':
        if (index >= items.size()) return false;
        items.erase(items.begin() + index);
        break;
    default: return false;
    }
    text = joinList(items, how[1]);
    return true;
}

bool Doc::apply(const Op& op, std::string* why) {
    const auto drop = [&](const char* reason) {
        if (why) *why = reason;
        return false;
    };
    switch (op.type) {
    case OpType::Set:
    case OpType::Unset: {
        std::vector<Line>* lines = &m_header;
        if (op.id) {
            const int i = indexOf(op.id);
            if (i < 0) return drop("no such entity");
            lines = &m_entities[static_cast<size_t>(i)].lines;
        }
        const bool header = op.id == 0;
        if (op.type == OpType::Set) {
            if (!header && op.key == "parent") {
                uint32_t parent = 0;
                if (!parseId(op.value, parent)) return drop("bad parent");
                if (parent) {
                    if (!has(parent)) return drop("parent is not there");
                    for (uint32_t p = parent, depth = 0; p; ++depth) { // not itself or a descendant
                        if (p == op.id || depth > m_entities.size()) return drop("parent makes a cycle");
                        const std::string up = value(p, "parent");
                        p = 0;
                        if (!up.empty() && !parseId(up, p)) p = 0;
                    }
                } else {
                    std::erase_if(*lines, [](const Line& l) { return l.key == "parent"; });
                    return true;
                }
            }
            return setLine(*lines, header, op.key, op.value, op.before, why);
        }
        const bool known = header ? headerRank(op.key) >= 0 : entityRank(op.key) >= 0;
        if (!known) return drop("unknown key");
        if (header ? headerMandatory(op.key) : entityMandatory(op.key) || op.key == "id") return drop("line is required");
        const auto at = std::find_if(lines->begin(), lines->end(), [&](const Line& l) { return l.key == op.key; });
        if (at != lines->end()) lines->erase(at);
        return true;
    }
    case OpType::Elem: {
        const int i = indexOf(op.id);
        if (i < 0) return drop("no such entity");
        if (op.key.rfind("field ", 0) != 0) return drop("not a field");
        for (Line& l : m_entities[static_cast<size_t>(i)].lines)
            if (l.key == op.key) {
                std::string text = l.value;
                if (!applyElem(text, op.how, op.before, op.value)) return drop("index is outside the list");
                if (!cleanValue(text)) return drop("the value has a line break");
                l.value = std::move(text);
                return true;
            }
        return drop("no such field");
    }
    case OpType::Asset:
    case OpType::Table: return true; // not part of the scene text
    case OpType::Create: {
        if (!op.id || has(op.id)) return drop("id is taken");
        std::vector<std::string> block;
        bool began = false, ended = false;
        for (std::string_view raw : splitOn(op.value, '\n')) {
            const std::string_view l = cleanLine(raw);
            if (l.empty()) continue;
            if (l == "entity" && !began) began = true;
            else if (l == "end" && began) {
                ended = true;
                break;
            } else if (began) block.emplace_back(l);
        }
        Entity e;
        if (!began || !ended || !parseEntity(block, e)) return drop("bad entity block");
        e.id = op.id;
        const auto idLine = std::find_if(e.lines.begin(), e.lines.end(), [](const Line& l) { return l.key == "id"; });
        if (idLine != e.lines.end()) idLine->value = std::to_string(op.id);
        else e.lines.insert(e.lines.begin(), {"id", std::to_string(op.id)});
        const auto parentLine = std::find_if(e.lines.begin(), e.lines.end(), [](const Line& l) { return l.key == "parent"; });
        if (parentLine != e.lines.end()) {
            uint32_t parent = 0;
            if (!parseId(parentLine->value, parent) || !has(parent) || parent == op.id) e.lines.erase(parentLine);
        }
        const int where = op.before ? indexOf(op.before) : -1;
        m_entities.insert(where >= 0 ? m_entities.begin() + where : m_entities.end(), std::move(e));
        return true;
    }
    case OpType::Delete: {
        const int i = indexOf(op.id);
        if (i < 0) return drop("no such entity");
        for (const Entity& e : m_entities) {
            uint32_t parent = 0;
            if (parseId(value(e.id, "parent"), parent) && parent == op.id) return drop("it still has children");
        }
        m_entities.erase(m_entities.begin() + i);
        return true;
    }
    case OpType::Move: {
        const int i = indexOf(op.id);
        if (i < 0) return drop("no such entity");
        if (op.before == op.id) return true;
        if (op.before && indexOf(op.before) < 0) return drop("no such place");
        Entity e = std::move(m_entities[static_cast<size_t>(i)]);
        m_entities.erase(m_entities.begin() + i);
        const int where = op.before ? indexOf(op.before) : -1;
        m_entities.insert(where >= 0 ? m_entities.begin() + where : m_entities.end(), std::move(e));
        return true;
    }
    }
    return drop("unknown op");
}

std::string Doc::difference(const Doc& other, size_t limit) const {
    std::string out;
    size_t count = 0;
    const auto note = [&](const std::string& s) {
        if (count++ < limit) out += s + "\n";
    };
    const auto compare = [&](const std::string& where, const std::vector<Line>& a, const std::vector<Line>& b) {
        for (const Line& l : a) {
            const auto at = std::find_if(b.begin(), b.end(), [&](const Line& x) { return x.key == l.key; });
            if (at == b.end()) note(where + " " + l.key + ": '" + l.value + "' | (missing)");
            else if (at->value != l.value) note(where + " " + l.key + ": '" + l.value + "' | '" + at->value + "'");
        }
        for (const Line& l : b)
            if (std::none_of(a.begin(), a.end(), [&](const Line& x) { return x.key == l.key; })) note(where + " " + l.key + ": (missing) | '" + l.value + "'");
        if (a.size() == b.size() && count == 0)
            for (size_t i = 0; i < a.size(); ++i)
                if (a[i].key != b[i].key) {
                    note(where + " line order: " + a[i].key + " | " + b[i].key);
                    break;
                }
    };
    const auto shown = [](const Doc& d) {
        std::vector<Line> lines;
        for (const Line& l : d.m_header)
            if (d.visible(l)) lines.push_back(l);
        return lines;
    };
    compare("header", shown(*this), shown(other));
    for (const Entity& e : m_entities) {
        const int i = other.indexOf(e.id);
        if (i < 0) note("entity " + std::to_string(e.id) + ": only in the first");
        else compare("entity " + std::to_string(e.id), e.lines, other.m_entities[static_cast<size_t>(i)].lines);
    }
    for (const Entity& e : other.m_entities)
        if (indexOf(e.id) < 0) note("entity " + std::to_string(e.id) + ": only in the second");
    if (count == 0 && ids() != other.ids()) note("entity order differs");
    if (count > limit) out += "... " + std::to_string(count - limit) + " more\n";
    return out;
}

} // namespace mkcontract::coedit
