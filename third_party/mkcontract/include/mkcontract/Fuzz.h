#pragma once

// Broken input for parsers, in the tests of every repository of the suite (header only, standard library only). A target is given its seeds, changed
// in many ways: a parser may refuse them, but not crash, hang or write outside its memory (build the test with -fsanitize=address,undefined to see that).
//   std::vector<mkcontract::fuzz::Target> mkcontract::fuzz::targets() {
//       return {{"effect", [](std::string_view in) { mkfx::Effect fx; mkfx::parse(in, fx); }, {seed1, seed2}}};
//   }
//   MKCONTRACT_FUZZ_MAIN
// The same inputs come in every run (--fuzz-seed N for others), --fuzz-runs N for each target (default 2000), --fuzz-seconds S instead of a number,
// --fuzz-only NAME, --fuzz-file FILE one input from a file. An input that crashes is kept in fuzz-crash-<target>.bin in the working folder.
// Guided by coverage: compile with clang, -fsanitize=fuzzer and MKCONTRACT_LIBFUZZER, and choose with
// FUZZ_TARGET=<name>. --fuzz-write-seeds DIR of the normal program writes DIR/<target>/<n>, the corpus to begin with.
#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mkcontract::fuzz {

struct Target {
    std::string name;
    std::function<void(std::string_view)> run;
    std::vector<std::string> seeds; // inputs that are right
};
std::vector<Target> targets(); // defined by the program, for MKCONTRACT_LIBFUZZER

namespace detail {

struct Random { // the same numbers everywhere
    uint64_t state;
    uint64_t next() {
        state += 0x9E3779B97F4A7C15ull;
        uint64_t z = state;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    size_t below(size_t n) { return n ? static_cast<size_t>(next() % n) : 0; }
};

inline constexpr size_t kMostBytes = 1u << 20;

inline std::pair<size_t, size_t> piece(Random& r, const std::string& s, bool lines) { // [from, to)
    if (s.empty()) return {0, 0};
    if (!lines) {
        const size_t from = r.below(s.size());
        return {from, std::min(s.size(), from + 1 + r.below(r.below(4) ? 8 : 256))};
    }
    size_t from = r.below(s.size());
    while (from > 0 && s[from - 1] != '\n') --from;
    size_t to = from;
    for (size_t n = 1 + r.below(r.below(4) ? 2 : 20); n > 0 && to < s.size(); --n) to = std::min(s.find('\n', to), s.size() - 1) + 1;
    return {from, to};
}

inline void change(Random& r, std::string& s, const std::vector<std::string>& seeds) {
    static const char* const kWords[] = {"0", "-1", "1", "255", "256", "65535", "65536", "2147483647", "2147483648", "-2147483648", "4294967295", "4294967296",
                                         "18446744073709551615", "99999999999999999999999", "1e38", "-1e39", "1e400", "1e-400", "nan", "inf", "-inf", "0x10", "1.5.2", "", " ", "\t",
                                         "\n", "\r\n", "\"", "#", "@format x 9", "end", "%s%n", "..", "/", "\\", "{", "}", "[", "]", "<", ">", "*", "$", "=", ",", ";", ":", "|", "\xEF\xBB\xBF", "\xFF", "\xC3"};
    const std::string& other = seeds[r.below(seeds.size())];
    switch (r.below(12)) {
    case 0: // one byte
        if (!s.empty()) s[r.below(s.size())] = static_cast<char>(r.next());
        break;
    case 1: // one bit
        if (!s.empty()) s[r.below(s.size())] ^= static_cast<char>(1u << r.below(8));
        break;
    case 2: case 3: { // out
        const auto [from, to] = piece(r, s, r.below(2));
        s.erase(from, to - from);
        break;
    }
    case 4: case 5: { // twice, here or somewhere else
        const auto [from, to] = piece(r, s, r.below(2));
        std::string part = s.substr(from, to - from);
        for (size_t n = r.below(8) ? 0 : r.below(60); n > 0 && part.size() < 4096; --n) part += s.substr(from, to - from);
        s.insert(r.below(2) ? from : r.below(s.size() + 1), part);
        break;
    }
    case 6: { // a piece of a seed
        const auto [from, to] = piece(r, other, r.below(4) != 0);
        s.insert(r.below(s.size() + 1), other.substr(from, to - from));
        break;
    }
    case 7: case 8: { // a word for another
        const char* word = kWords[r.below(std::size(kWords))];
        size_t from = r.below(s.size() + 1), to = from;
        const auto inside = [&](size_t at) { return at < s.size() && s[at] != ' ' && s[at] != '\n' && s[at] != '\t'; };
        while (from > 0 && inside(from - 1)) --from;
        while (inside(to)) ++to;
        s.replace(from, to - from, word);
        break;
    }
    case 9: s.resize(r.below(s.size() + 1)); break; // the end is missing
    case 10: { // a number of a binary format
        if (s.size() < 4) break;
        static const uint32_t kNumbers[] = {0, 1, 0x7F, 0xFF, 0x7FFF, 0xFFFF, 0x7FFFFFFF, 0x80000000u, 0xFFFFFFFFu, 0x10000000};
        const uint32_t v = kNumbers[r.below(std::size(kNumbers))];
        const size_t at = r.below(s.size() - 3), bytes = size_t{1} << r.below(3);
        for (size_t i = 0; i < bytes; ++i) s[at + i] = static_cast<char>(v >> (8 * i));
        break;
    }
    default: { // two lines change places
        const auto [a, b] = piece(r, s, true);
        const std::string part = s.substr(a, b - a);
        s.erase(a, b - a);
        s.insert(piece(r, s, true).first, part);
    }
    }
    if (s.size() > kMostBytes) s.resize(kMostBytes);
}

struct Current {
    const Target* target = nullptr;
    std::string_view input;
};
inline Current& current() {
    static Current c;
    return c;
}
inline void keep() {
    const Current& c = current();
    if (!c.target) return;
    const std::string file = "fuzz-crash-" + c.target->name + ".bin";
    if (std::FILE* f = std::fopen(file.c_str(), "wb")) {
        std::fwrite(c.input.data(), 1, c.input.size(), f);
        std::fclose(f);
    }
    std::fprintf(stderr, "FUZZ FAIL %s: the input is in %s (%zu bytes)\n", c.target->name.c_str(), file.c_str(), c.input.size());
}
inline void onSignal(int sig) {
    std::signal(sig, SIG_DFL);
    keep();
    std::raise(sig);
}

} // namespace detail

// The program of a fuzz test: its exit code
inline int run(int argc, char** argv, const std::vector<Target>& all) {
    using Clock = std::chrono::steady_clock;
    std::string only, file, seedsTo;
    uint64_t seed = 1, runs = 2000;
    double seconds = 0.0;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string a = argv[i], v = argv[i + 1];
        if (a == "--fuzz-only") only = v;
        else if (a == "--fuzz-file") file = v;
        else if (a == "--fuzz-write-seeds") seedsTo = v;
        else if (a == "--fuzz-seed") seed = std::strtoull(v.c_str(), nullptr, 10);
        else if (a == "--fuzz-runs") runs = std::strtoull(v.c_str(), nullptr, 10);
        else if (a == "--fuzz-seconds") seconds = std::strtod(v.c_str(), nullptr);
    }
    for (const int sig : {SIGSEGV, SIGABRT, SIGFPE, SIGILL}) std::signal(sig, detail::onSignal);
    constexpr double kSlow = 5.0; // seconds for one input: something grows much faster than its input (sanitizers make it some times slower)
    int failed = 0;
    for (const Target& t : all) {
        if (!only.empty() && t.name != only) continue;
        if (!seedsTo.empty()) {
            std::filesystem::create_directories(std::filesystem::path(seedsTo) / t.name);
            for (size_t i = 0; i < t.seeds.size(); ++i)
                if (std::FILE* f = std::fopen((seedsTo + "/" + t.name + "/" + std::to_string(i)).c_str(), "wb")) {
                    std::fwrite(t.seeds[i].data(), 1, t.seeds[i].size(), f);
                    std::fclose(f);
                }
            continue;
        }
        double slowest = 0.0;
        const auto one = [&](const std::string& input) {
            detail::current() = {&t, input};
            const auto start = Clock::now();
            t.run(input);
            const double took = std::chrono::duration<double>(Clock::now() - start).count();
            slowest = std::max(slowest, took);
            const bool ok = took < kSlow;
            if (!ok) {
                detail::keep();
                std::printf("FUZZ FAIL %s: %.1f s for %zu bytes\n", t.name.c_str(), took, input.size());
                ++failed;
            }
            detail::current() = {};
            return ok;
        };
        if (!file.empty()) {
            std::string input;
            if (std::FILE* f = std::fopen(file.c_str(), "rb")) {
                char buffer[65536];
                for (size_t n; (n = std::fread(buffer, 1, sizeof(buffer), f)) > 0;) input.append(buffer, n);
                std::fclose(f);
            } else return std::printf("FUZZ FAIL: cannot read %s\n", file.c_str()), 1;
            one(input);
            continue;
        }
        const std::vector<std::string> seeds = t.seeds.empty() ? std::vector<std::string>{""} : t.seeds;
        uint64_t nameHash = 1469598103934665603ull;
        for (const char c : t.name) nameHash = (nameHash ^ static_cast<unsigned char>(c)) * 1099511628211ull;
        bool ok = one("");
        for (const std::string& s : seeds) ok = ok && one(s);
        const auto start = Clock::now();
        uint64_t n = 0;
        for (; ok && (seconds > 0.0 ? std::chrono::duration<double>(Clock::now() - start).count() < seconds : n < runs); ++n) {
            detail::Random random{nameHash ^ (seed * 0x9E3779B97F4A7C15ull) ^ (n * 0xD6E8FEB86659FD93ull)};
            std::string input = seeds[random.below(seeds.size())];
            for (size_t c = 1 + random.below(random.below(3) ? 4 : 24); c > 0; --c) detail::change(random, input, seeds);
            ok = one(input);
        }
        if (ok) std::printf("FUZZ ok %s: %llu inputs, the slowest %.0f ms\n", t.name.c_str(), static_cast<unsigned long long>(n), slowest * 1000.0);
        std::fflush(stdout);
    }
    return failed ? 1 : 0;
}

} // namespace mkcontract::fuzz

#if defined(MKCONTRACT_LIBFUZZER)
extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    static const mkcontract::fuzz::Target target = [] {
        const char* name = std::getenv("FUZZ_TARGET");
        for (mkcontract::fuzz::Target& t : mkcontract::fuzz::targets())
            if (name && t.name == name) return t;
        std::fprintf(stderr, "FUZZ_TARGET=<name>:");
        for (const mkcontract::fuzz::Target& t : mkcontract::fuzz::targets()) std::fprintf(stderr, " %s", t.name.c_str());
        std::fprintf(stderr, "\n");
        std::exit(1);
    }();
    target.run(std::string_view(reinterpret_cast<const char*>(data), size));
    return 0;
}
#define MKCONTRACT_FUZZ_MAIN
#else
#define MKCONTRACT_FUZZ_MAIN \
    int main(int argc, char** argv) { return mkcontract::fuzz::run(argc, argv, mkcontract::fuzz::targets()); }
#endif
