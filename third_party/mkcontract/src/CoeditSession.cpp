#include "mkcontract/CoeditSession.h"

#include <algorithm>
#include <cstdlib>
#include <charconv>

namespace mkcontract::coedit {
namespace {

std::vector<std::string_view> parts(std::string_view line) {
    std::vector<std::string_view> out;
    size_t from = 0;
    for (;;) {
        const size_t at = line.find('\t', from);
        if (at == std::string_view::npos) {
            out.push_back(line.substr(from));
            return out;
        }
        out.push_back(line.substr(from, at - from));
        from = at + 1;
    }
}

template <class T>
bool number(std::string_view s, T& out) {
    if (s.empty()) return false;
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
    return ec == std::errc() && end == s.data() + s.size();
}

// Ops that name a file: the others write it into their project, so it must stay inside assets/
bool safeFile(const Op& op) { return (op.type != OpType::Asset && op.type != OpType::Table) || safeAssetPath(op.key); }

} // namespace

bool safeAssetPath(std::string_view path) {
    if (path.empty() || path.front() == '/' || path.front() == '\\') return false;
    size_t from = 0;
    for (size_t i = 0; i <= path.size(); ++i) {
        if (i < path.size()) {
            const unsigned char c = static_cast<unsigned char>(path[i]);
            if (c < 0x20 || c == ':') return false; // a drive, a Windows stream
            if (c != '/' && c != '\\') continue;
        }
        std::string_view part = path.substr(from, i - from);
        while (!part.empty() && part.back() == ' ') part.remove_suffix(1); // Windows drops spaces at the end of a name
        if (part == "..") return false;
        from = i + 1;
    }
    return true;
}

Server::Server(const std::string& sceneText, std::string hash, uint32_t idBlock, std::string token)
    : m_hash(std::move(hash)), m_idBlock(idBlock ? idBlock : 1000), m_token(std::move(token)) {
    m_valid = m_doc.parse(sceneText, m_error);
    for (uint32_t id : m_doc.ids()) {
        m_nextIds = std::max(m_nextIds, id + 1);
        // Nor the number of a prefab instance ("prefab <instance> ..."): the object that gave it its number may be gone
        m_nextIds = std::max(m_nextIds, static_cast<uint32_t>(std::strtoul(m_doc.value(id, "prefab").c_str(), nullptr, 10)) + 1);
    }
}

void Server::broadcast(std::vector<Out>& out, const std::string& line) const {
    for (const auto& [transport, member] : m_joined) out.push_back({transport, line});
}

std::vector<Server::Out> Server::grant(uint32_t peer, const char* what) {
    const uint32_t start = m_nextIds;
    m_nextIds += m_idBlock;
    return {{peer, std::string(what) + "\t" + std::to_string(start) + "\t" + std::to_string(m_idBlock)}};
}

std::vector<Server::Out> Server::receive(uint32_t peer, std::string_view line) {
    std::vector<Out> out;
    const std::vector<std::string_view> p = parts(line);
    const auto joined = m_joined.find(peer);
    const bool in = joined != m_joined.end();
    if (p[0] == "hello") {
        if (in || !m_valid) return out;
        uint32_t proto = 0;
        std::string hash, name, token, clientId;
        if (p.size() < 7 || !number(p[1], proto) || !unescapeText(p[2], hash) || !unescapeText(p[3], name) || !unescapeText(p[4], token) ||
            !unescapeText(p[5], clientId)) {
            out.push_back({peer, "reject\t" + escapeText("bad hello")});
            return out;
        }
        if (proto != kProtocol) {
            out.push_back({peer, "reject\t" + escapeText("another co-edit protocol version")});
            return out;
        }
        if (!m_token.empty() && token != m_token) {
            ++m_wrongTokens;
            out.push_back({peer, "reject\t" + escapeText("wrong room token")});
            return out;
        }
        if (m_hash.empty()) m_hash = hash;
        if (hash != m_hash) {
            out.push_back({peer, "reject\t" + escapeText("another editor version or object kinds (" + hash + " | " + m_hash + ")")});
            return out;
        }
        uint32_t last = 0;
        const bool resume = !p[6].empty() && number(p[6], last);
        uint32_t id = 0;
        bool known = false;
        for (auto& [number_, member] : m_members)
            if (member.clientId == clientId && clientId != "-") {
                id = number_;
                known = true;
            }
        if (resume) {
            const bool covered = known && last <= m_seq && (m_log.empty() ? last == m_seq : last + 1 >= m_log.front().seq);
            if (!covered) {
                out.push_back({peer, "reject\t" + escapeText("cannot continue the old session (too long ago): join again")});
                return out;
            }
            Member& member = m_members[id];
            if (member.bound) m_joined.erase(member.transport); // the old connection of this editor is gone
            member.bound = true;
            member.transport = peer;
            m_joined[peer] = id;
            out.push_back({peer, "resumed\t" + std::to_string(id) + "\t" + std::to_string(m_seq) + "\t" + std::to_string(m_joined.size())});
            for (const Logged& l : m_log)
                if (l.seq > last) out.push_back({peer, l.line});
        } else {
            if (!known) {
                id = m_nextMember++;
                if (m_members.size() > 256) // forget the ones that left long ago
                    for (auto it = m_members.begin(); it != m_members.end();) it = it->second.bound ? std::next(it) : m_members.erase(it);
            } else if (m_members[id].bound) {
                m_joined.erase(m_members[id].transport);
            }
            Member& member = m_members[id];
            member = Member{};
            member.name = name;
            member.clientId = clientId;
            member.bound = true;
            member.transport = peer;
            m_joined[peer] = id;
            if (m_painted.lost()) {
                out.push_back({peer, "reject\t" + escapeText("too many brush strokes on a layer the host does not have: restart the session to let new editors in")});
                m_joined.erase(peer);
                member.bound = false;
                return out;
            }
            const uint32_t start = m_nextIds;
            m_nextIds += m_idBlock;
            out.push_back({peer, "welcome\t" + std::to_string(id) + "\t" + std::to_string(m_seq) + "\t" + std::to_string(start) + "\t" +
                                     std::to_string(m_idBlock) + "\t" + std::to_string(m_joined.size()) + "\t" + escapeText(m_doc.text())});
            for (const Op& a : m_painted.snapshot()) out.push_back({peer, "asset\t" + escapeText(opText(a))});
            for (const auto& [file, table] : m_tables) out.push_back({peer, "table\t" + escapeText(file) + "\t" + escapeText(table.text())});
        }
        for (const auto& [other, otherId] : m_joined)
            if (other != peer) {
                out.push_back({other, "peers\t" + std::to_string(m_joined.size())});
                const Member& there = m_members[otherId];
                out.push_back({peer, "presence\t" + std::to_string(otherId) + "\t" + escapeText(there.name) + "\t" + escapeText(there.presence)}); // who is where
            }
        return out;
    }
    if (!in) return out;
    const uint32_t me = joined->second;
    if (p[0] == "op") {
        uint32_t cseq = 0;
        std::string text, error;
        Op op;
        if (p.size() < 3 || !number(p[1], cseq) || !unescapeText(p[2], text) || !parseOp(text, op, error)) return out; // not an op: ignored
        Member& member = m_members[me];
        if (cseq <= member.lastCseq) return out; // sent again after a reconnect: the server has it already (the answer is in the log)
        member.lastCseq = cseq;
        bool ok = safeFile(op);
        if (!ok) {
            // a file outside the project: dropped for everybody, the answer tells the sender
        } else if (op.type == OpType::Table) {
            const auto at = m_tables.find(op.key);
            if (op.how == "o") { // the first editor to open a file makes it; the others get the server's version
                TableDoc made;
                std::string why;
                ok = at == m_tables.end() && m_tables.size() < kTableFiles && made.parse(op.value, why);
                if (ok) m_tables.emplace(op.key, std::move(made));
            } else {
                ok = at != m_tables.end() && at->second.apply(op);
                if (ok) ++m_tableChanges[op.key];
            }
        } else {
            ok = m_doc.apply(op);
        }
        if (!ok) ++m_dropped;
        if (ok && op.type == OpType::Asset) m_painted.add(op);
        ++m_seq;
        const std::string message = "op\t" + std::to_string(m_seq) + "\t" + std::to_string(me) + "\t" + std::to_string(cseq) + "\t" + (ok ? "1" : "0") + "\t" + escapeText(text);
        m_log.push_back({m_seq, message});
        if (m_log.size() > kLogOps) m_log.pop_front();
        broadcast(out, message);
    } else if (p[0] == "ids") {
        return grant(peer, "ids");
    } else if (p[0] == "presence") {
        Member& member = m_members[me];
        if (p.size() < 2 || !unescapeText(p[1], member.presence)) return out;
        for (const auto& [other, otherId] : m_joined)
            if (other != peer) out.push_back({other, "presence\t" + std::to_string(me) + "\t" + escapeText(member.name) + "\t" + escapeText(member.presence)});
    } else if (p[0] == "ping") {
        out.push_back({peer, "peers\t" + std::to_string(m_joined.size())});
    } else if (p[0] == "bye") {
        m_members[me].clientId = "-"; // left on purpose: no coming back to the old place
        return disconnect(peer);
    }
    return out;
}

uint64_t Server::tableChanges(const std::string& file) const {
    const auto at = m_tableChanges.find(file);
    return at == m_tableChanges.end() ? 0 : at->second;
}

std::vector<Server::Out> Server::disconnect(uint32_t peer) {
    std::vector<Out> out;
    const auto it = m_joined.find(peer);
    if (it == m_joined.end()) return out;
    const uint32_t gone = it->second;
    m_members[gone].bound = false;
    m_members[gone].presence.clear();
    m_joined.erase(it);
    broadcast(out, "peers\t" + std::to_string(m_joined.size()));
    broadcast(out, "presence\t" + std::to_string(gone) + "\t\t");
    return out;
}

bool parseServerLine(std::string_view line, ServerEvent& out, std::string& error) {
    const std::vector<std::string_view> p = parts(line);
    ServerEvent e;
    const auto fail = [&](const char* why) {
        error = why;
        return false;
    };
    if (p[0] == "welcome") {
        e.kind = ServerEvent::Kind::Welcome;
        if (p.size() < 7 || !number(p[1], e.peer) || !number(p[2], e.seq) || !number(p[3], e.idStart) || !number(p[4], e.idCount) ||
            !number(p[5], e.peers) || !unescapeText(p[6], e.text))
            return fail("bad welcome");
    } else if (p[0] == "presence") {
        e.kind = ServerEvent::Kind::Presence;
        if (p.size() < 4 || !number(p[1], e.peer) || !unescapeText(p[2], e.name) || !unescapeText(p[3], e.text)) return fail("bad presence");
    } else if (p[0] == "resumed") {
        e.kind = ServerEvent::Kind::Resumed;
        if (p.size() < 4 || !number(p[1], e.peer) || !number(p[2], e.seq) || !number(p[3], e.peers)) return fail("bad resumed");
    } else if (p[0] == "reject") {
        e.kind = ServerEvent::Kind::Reject;
        if (p.size() > 1) unescapeText(p[1], e.text);
    } else if (p[0] == "op") {
        e.kind = ServerEvent::Kind::Op;
        uint32_t ok = 0;
        std::string text;
        if (p.size() < 6 || !number(p[1], e.seq) || !number(p[2], e.peer) || !number(p[3], e.cseq) || !number(p[4], ok) || !unescapeText(p[5], text) ||
            !parseOp(text, e.op, error))
            return fail("bad op message");
        e.ok = ok != 0 && safeFile(e.op); // a host of an older version may let it through
    } else if (p[0] == "table") {
        e.kind = ServerEvent::Kind::Table;
        if (p.size() < 3 || !unescapeText(p[1], e.name) || !unescapeText(p[2], e.text) || !safeAssetPath(e.name)) return fail("bad table message");
    } else if (p[0] == "asset") {
        e.kind = ServerEvent::Kind::Asset;
        std::string text;
        if (p.size() < 2 || !unescapeText(p[1], text) || !parseOp(text, e.op, error) || !safeFile(e.op)) return fail("bad asset message");
    } else if (p[0] == "ids") {
        e.kind = ServerEvent::Kind::Ids;
        if (p.size() < 3 || !number(p[1], e.idStart) || !number(p[2], e.idCount)) return fail("bad ids");
    } else if (p[0] == "peers") {
        e.kind = ServerEvent::Kind::Peers;
        if (p.size() < 2 || !number(p[1], e.peers)) return fail("bad peers");
    } else {
        return fail("unknown message");
    }
    out = std::move(e);
    return true;
}

std::string helloLine(const std::string& hash, const std::string& name, const std::string& token, const std::string& clientId, int64_t lastSeq) {
    return "hello\t" + std::to_string(kProtocol) + "\t" + escapeText(hash) + "\t" + escapeText(name) + "\t" + escapeText(token) + "\t" + escapeText(clientId) +
           "\t" + (lastSeq < 0 ? std::string() : std::to_string(lastSeq));
}
std::string pingLine() { return "ping"; }
std::string presenceLine(const std::string& text) { return "presence\t" + escapeText(text); }
std::string opLine(uint32_t cseq, const Op& op) { return "op\t" + std::to_string(cseq) + "\t" + escapeText(opText(op)); }
std::string idsLine() { return "ids"; }
std::string byeLine() { return "bye"; }

uint32_t IdPool::take() {
    while (!m_blocks.empty() && m_blocks.front().count == 0) m_blocks.pop_front();
    if (m_blocks.empty()) return 0;
    Block& b = m_blocks.front();
    --b.count;
    return b.next++;
}

uint32_t IdPool::left() const {
    uint32_t n = 0;
    for (const Block& b : m_blocks) n += b.count;
    return n;
}

} // namespace mkcontract::coedit
