#pragma once

#include "mkcontract/Coedit.h"
#include "mkcontract/CoeditPaint.h"

#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <string_view>
#include <vector>

// Co-edit session (docs/CONTRACT.md "Co-edit session"): the ordering server and the messages between it and the editors, without sockets.
// The server numbers every op in the order it gets them and sends them to everybody (the sender too, as the answer to its op); every editor
// applies them in that order with the same rules, so all end up with the same scene. Messages are one line each, tab separated parts,
// text parts written with escapeText().
//   editor -> server   hello|<proto>|<hash>|<name>|<token>|<clientId>|<lastSeq or empty>   op|<cseq>|<op>   ids   ping   presence|<text>   bye
//   server -> editor   welcome|<peer>|<seq>|<idStart>|<idCount>|<peers>|<scene text>   reject|<reason>
//                      presence|<peer>|<name>|<text>  (who is where: not numbered, not kept in the log; empty name: that editor left)
//                      table|<file>|<text>  (after a welcome: one table or tuning file as it is now; not numbered)
//                      asset|<op>  (after a welcome: Asset ops that bring the painted files to what they are now; not numbered)
//                      resumed|<peer>|<seq>|<peers>   op|<seq>|<peer>|<cseq>|<ok 0/1>|<op>   ids|<start>|<count>   peers|<n>
// An editor that lost its connection says hello again with the same clientId and the number of the last op it got: the server gives the
// ops after it (resumed, then the op lines) and ignores ops it already has (cseq counts per editor), so nothing is lost or doubled.
// "peer" is the editor's number in the session; it stays the same over a reconnect.
namespace mkcontract::coedit {

inline constexpr uint32_t kProtocol = 2;
inline constexpr size_t kLogOps = 20000; // ops kept for editors that come back
inline constexpr size_t kTableFiles = 256; // table and tuning files in one session

// May a co-edit op name this file? Asset paths only: relative, no "..", no drive. Asset and Table ops with another path are answered
// with ok 0, and parseServerLine never hands one out as ok
bool safeAssetPath(std::string_view path);

class Server {
public:
    struct Out {
        uint32_t peer;
        std::string line;
    };
    // The scene as the host has it; hash: what two editors must share to join (editor version and object kinds); idBlock: ids handed out at a time
    // token: what an editor must send to join (empty: anybody who reaches the port)
    // hash empty: the first editor's hash is the one the others must have (a server without an editor of its own cannot know it)
    Server(const std::string& sceneText, std::string hash, uint32_t idBlock = 1000, std::string token = {});

    bool valid() const { return m_valid; }
    const std::string& error() const { return m_error; }
    // A transport connection came, left, or sent a line. The answers are lines for peers (maybe other than the sender)
    std::vector<Out> receive(uint32_t peer, std::string_view line);
    std::vector<Out> disconnect(uint32_t peer);

    const Doc& doc() const { return m_doc; }
    uint64_t seq() const { return m_seq; }
    size_t participants() const { return m_joined.size(); }
    bool joined(uint32_t peer) const { return m_joined.count(peer) != 0; } // said hello and was let in
    uint64_t opsDropped() const { return m_dropped; }
    uint64_t wrongTokens() const { return m_wrongTokens; } // hellos turned away for their room token
    // What the brush strokes made of the painted files. Give it a base reader before the first editor joins (PaintedFiles::setBaseReader):
    // without one, strokes on scatter layers are kept one by one and newcomers are turned away after PaintedFiles::kUnresolved of them
    PaintedFiles& painted() { return m_painted; }
    const PaintedFiles& painted() const { return m_painted; }
    const std::map<std::string, TableDoc>& tables() const { return m_tables; }
    // How often a table was changed since an editor opened it (0: it is as that editor had it)
    uint64_t tableChanges(const std::string& file) const;

private:
    std::vector<Out> grant(uint32_t peer, const char* what);
    void broadcast(std::vector<Out>& out, const std::string& line) const;

    Doc m_doc;
    std::string m_hash;
    uint32_t m_idBlock;
    uint32_t m_nextIds = 1;
    uint64_t m_seq = 0;
    uint64_t m_dropped = 0;
    struct Member {
        std::string name, clientId, presence;
        uint32_t lastCseq = 0;
        bool bound = false;
        uint32_t transport = 0;
    };
    struct Logged {
        uint64_t seq;
        std::string line; // the op message as sent
    };
    std::string m_token;
    std::map<uint32_t, Member> m_members;      // peer number (session) -> member
    std::map<uint32_t, uint32_t> m_joined;     // transport peer -> peer number, for those connected now
    std::deque<Logged> m_log;
    uint64_t m_wrongTokens = 0;
    PaintedFiles m_painted; // newcomers get its snapshot after the welcome
    std::map<std::string, TableDoc> m_tables; // table and tuning files by path: made by an "o" op, kept up to date by the others
    std::map<std::string, uint64_t> m_tableChanges;
    uint32_t m_nextMember = 0;
    bool m_valid = false;
    std::string m_error;
};

// What a line from the server says
struct ServerEvent {
    enum class Kind { Welcome, Reject, Op, Ids, Peers, Resumed, Presence, Asset, Table } kind = Kind::Peers;
    uint32_t peer = 0;     // Welcome: your peer number; Op: who sent it
    uint64_t seq = 0;      // Welcome: ops so far (the scene text has them all); Op: its number
    uint32_t idStart = 0;  // Welcome, Ids
    uint32_t idCount = 0;
    uint32_t peers = 0;    // Welcome, Peers: how many are in
    uint32_t cseq = 0;     // Op: the sender's own number of it
    bool ok = true;        // Op: false = the rules dropped it
    Op op;
    std::string text;      // Welcome: the scene; Reject: why; Presence: where the editor is (the editor decides the text)
    std::string name;      // Presence: the editor's name (empty: it left); Table: the file
    // Table: the file's text is in `text`
};
bool parseServerLine(std::string_view line, ServerEvent& out, std::string& error);

// clientId: stays the same for one editor over reconnects. lastSeq >= 0: a reconnect that wants the ops after it
std::string helloLine(const std::string& hash, const std::string& name, const std::string& token = {}, const std::string& clientId = "-", int64_t lastSeq = -1);
std::string pingLine();
std::string presenceLine(const std::string& text);
std::string opLine(uint32_t cseq, const Op& op);
std::string idsLine();
std::string byeLine();

// The ids an editor may give new objects (blocks from the server). take() 0 = used up
class IdPool {
public:
    void add(uint32_t start, uint32_t count) {
        if (count) m_blocks.push_back({start, count});
    }
    uint32_t take();
    uint32_t left() const;
    void clear() { m_blocks.clear(); }

private:
    struct Block {
        uint32_t next, count;
    };
    std::deque<Block> m_blocks;
};

} // namespace mkcontract::coedit
