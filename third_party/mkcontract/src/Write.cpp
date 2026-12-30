#include "mkcontract/Write.h"

#include "mkcontract/Files.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <system_error>

namespace mkcontract {
namespace fs = std::filesystem;

namespace {

constexpr int kKeptWrites = 20;       // per file, for --undo-write
constexpr size_t kPrintedLines = 400; // of a difference
constexpr int kMostEdits = 2000;      // past this the changed part of a difference is shown as one block

// ---------------------------------------------------------------- Text

// As the checks see it: \n line ends, no BOM
std::string plainText(std::string_view text) {
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i)
        if (text[i] != '\r' || i + 1 >= text.size() || text[i + 1] != '\n') out += text[i];
    return out;
}

bool windowsLines(std::string_view text) {
    const size_t end = text.find('\n');
    return end != std::string_view::npos && end > 0 && text[end - 1] == '\r';
}

std::string withWindowsLines(std::string_view text) {
    std::string out;
    for (char c : text) {
        if (c == '\n') out += '\r';
        out += c;
    }
    return out;
}

std::vector<std::string_view> linesOf(std::string_view text) {
    std::vector<std::string_view> out;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        out.push_back(text.substr(0, end));
        if (end == std::string_view::npos) break;
        text.remove_prefix(end + 1);
    }
    return out;
}

struct DiffLine {
    char mark; // ' ', '-' or '+'
    std::string_view text;
};

// Myers' shortest edit script of what is left between the common start and end
void diffMiddle(const std::vector<std::string_view>& a, const std::vector<std::string_view>& b, std::vector<DiffLine>& out) {
    const int n = static_cast<int>(a.size()), m = static_cast<int>(b.size());
    const int most = std::min(n + m, kMostEdits);
    std::vector<std::vector<int>> trace;
    std::vector<int> v(static_cast<size_t>(2 * most + 3), 0);
    const auto at = [&](std::vector<int>& of, int k, int middle) -> int& { return of[static_cast<size_t>(k + middle)]; };
    int found = -1;
    for (int d = 0; d <= most && found < 0; ++d) {
        // Only the part round d is kept, for the way back
        trace.emplace_back(v.begin() + (most + 1 - d - 1), v.begin() + (most + 1 + d + 2));
        for (int k = -d; k <= d; k += 2) {
            const bool down = k == -d || (k != d && at(v, k - 1, most + 1) < at(v, k + 1, most + 1));
            int x = down ? at(v, k + 1, most + 1) : at(v, k - 1, most + 1) + 1;
            while (x < n && x - k < m && a[static_cast<size_t>(x)] == b[static_cast<size_t>(x - k)]) ++x;
            at(v, k, most + 1) = x;
            if (x >= n && x - k >= m) {
                found = d;
                break;
            }
        }
    }
    if (found < 0) {
        for (const std::string_view l : a) out.push_back({'-', l});
        for (const std::string_view l : b) out.push_back({'+', l});
        return;
    }
    std::vector<DiffLine> back;
    int x = n, y = m;
    for (int d = found; d >= 0; --d) {
        std::vector<int>& was = trace[static_cast<size_t>(d)];
        const int k = x - y;
        const bool down = k == -d || (k != d && at(was, k - 1, d + 1) < at(was, k + 1, d + 1));
        const int fromK = down ? k + 1 : k - 1;
        const int fromX = d == 0 ? 0 : at(was, fromK, d + 1), fromY = d == 0 ? 0 : fromX - fromK;
        while (x > fromX && y > fromY) back.push_back({' ', a[static_cast<size_t>(--x)]}), --y;
        if (d == 0) break;
        if (down) back.push_back({'+', b[static_cast<size_t>(--y)]});
        else back.push_back({'-', a[static_cast<size_t>(--x)]});
    }
    out.insert(out.end(), back.rbegin(), back.rend());
}

// ---------------------------------------------------------------- Files

// "" when file is a name under the rules' folder that this tool may write
std::string badName(const WriteJob& job, const WriteRules& rules) {
    const std::string& f = job.file;
    if (f.front() == '/' || f.back() == '/' || f.find_first_of("\\:") != std::string::npos) return "give the path under " + rules.folder + ", with /";
    for (unsigned char c : f)
        if (c < 0x20) return "the name has a control character";
    for (size_t from = 0; from <= f.size();) {
        const size_t end = std::min(f.find('/', from), f.size());
        const std::string part = f.substr(from, end - from);
        if (part.empty() || part == "." || part == "..") return "give the path under " + rules.folder + ", without . and ..";
        from = end + 1;
    }
    std::string all;
    for (const std::string& e : rules.extensions) {
        if (f.size() > e.size() && f.compare(f.size() - e.size(), e.size(), e) == 0) {
            // A link inside the folder may lead out of it
            std::error_code ec;
            const fs::path folder = fs::weakly_canonical(pathOf(job.project) / pathOf(rules.folder), ec);
            const fs::path real = fs::weakly_canonical(pathOf(job.project) / pathOf(rules.folder) / pathOf(f), ec);
            const auto [end, unused] = std::mismatch(folder.begin(), folder.end(), real.begin(), real.end());
            return !ec && end == folder.end() ? "" : "it leads out of the " + rules.folder + " folder";
        }
        all += (all.empty() ? "" : ", ") + e;
    }
    return "this tool writes " + all;
}

// What was written before: <project>/build/undo-write/<file>/<n>.after, with <n>.before unless the write made the file
struct History {
    fs::path folder;
    std::vector<int> numbers; // oldest first

    explicit History(const WriteJob& job) : folder(pathOf(job.project) / "build" / "undo-write" / pathOf(job.file)) {
        std::error_code ec;
        for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
            const std::string name = utf8Of(it->path().filename());
            const size_t dot = name.find(".after");
            if (dot == 0 || dot > 9 || dot + 6 != name.size() || name.find_first_not_of("0123456789") != dot) continue;
            numbers.push_back(std::stoi(name));
        }
        std::sort(numbers.begin(), numbers.end());
    }
    std::string path(int n, const char* what) const { return utf8Of(folder / (std::to_string(n) + what)); }
    void remove(int n) const {
        std::error_code ec;
        fs::remove(pathOf(path(n, ".before")), ec);
        fs::remove(pathOf(path(n, ".after")), ec);
    }
    bool add(const std::string* before, const std::string& after) {
        const int n = numbers.empty() ? 1 : numbers.back() + 1;
        remove(n);
        if ((before && !writeFile(path(n, ".before"), *before)) || !writeFile(path(n, ".after"), after)) {
            remove(n);
            return false;
        }
        numbers.push_back(n);
        return true;
    }
    void trim() {
        while (static_cast<int>(numbers.size()) > kKeptWrites) {
            remove(numbers.front());
            numbers.erase(numbers.begin());
        }
    }
};

int fail(const WriteJob& job, const std::string& why) {
    std::printf("WRITE FAIL %s: %s\n", job.file.c_str(), why.c_str());
    return 1;
}

std::string findingText(const Finding& f) {
    std::string text = f.text;
    std::replace_if(text.begin(), text.end(), [](char c) { return c == '\n' || c == '\r'; }, ' ');
    return std::string("  ") + (f.error ? "error" : "warning") + (f.line > 0 ? " line " + std::to_string(f.line) : "") + ": " + text + "\n";
}
void print(const Finding& f) { std::printf("%s", findingText(f).c_str()); }

void printDiff(const std::string& before, const std::string& after) {
    const std::string diff = lineDiff(before, after);
    const std::vector<std::string_view> lines = linesOf(diff);
    for (size_t i = 0; i < lines.size() && i < kPrintedLines; ++i) std::printf("%.*s\n", static_cast<int>(lines[i].size()), lines[i].data());
    if (lines.size() > kPrintedLines) std::printf("... %zu more line(s)\n", lines.size() - kPrintedLines);
}

int undoWrite(const WriteJob& job, const std::string& path, bool exists, const std::string& now) {
    const History history(job);
    if (history.numbers.empty()) return fail(job, "nothing written with --write is left to take back");
    const int n = history.numbers.back();
    std::string before, after;
    if (!readFile(history.path(n, ".after"), after)) return fail(job, "cannot read " + history.path(n, ".after"));
    if (!exists || now != after) return fail(job, "it was changed after the last --write, so taking that back would lose the change");
    const bool had = pathExists(history.path(n, ".before"));
    if (had && !readFile(history.path(n, ".before"), before)) return fail(job, "cannot read " + history.path(n, ".before"));
    if (!job.dryRun) {
        std::error_code ec;
        if (had ? !writeFile(path, before) : !fs::remove(pathOf(path), ec)) return fail(job, "cannot write " + path);
        history.remove(n);
    }
    std::printf("WRITE %s %s: the last change %s%s, %zu older one(s) left\n", job.dryRun ? "preview" : "ok", job.file.c_str(), job.dryRun ? "would be taken back" : "is taken back",
                had ? "" : ", which made the file", history.numbers.size() - 1);
    printDiff(plainText(now), plainText(before));
    return 0;
}

// ---------------------------------------------------------------- Checking what is there

// Files with the rules' endings under a folder, from there with /, in name order. Links aren't followed
void listFiles(const fs::path& folder, const WriteRules& rules, std::vector<std::string>& out) {
    std::vector<std::string> found;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code ignored;
        const std::string name = utf8Of(it->path().filename());
        if (it->is_directory(ignored)) {
            if (name[0] == '.') it.disable_recursion_pending(); // .git and the like
            continue;
        }
        if (std::any_of(rules.extensions.begin(), rules.extensions.end(), [&](const std::string& e) { return name.size() > e.size() && name.compare(name.size() - e.size(), e.size(), e) == 0; })) {
            std::string file = utf8Of(it->path().lexically_relative(folder));
            std::replace(file.begin(), file.end(), '\\', '/');
            found.push_back(std::move(file));
        }
    }
    std::sort(found.begin(), found.end()); // directory order differs between OSes
    out.insert(out.end(), found.begin(), found.end());
}

int checkFiles(WriteJob& job, const WriteRules& rules) {
    int errors = 0, warnings = 0;
    size_t count = 0;
    const auto one = [&](const std::string& folder, const std::string& file) {
        CheckedFile checked{folder + "/" + file, {}};
        std::string raw;
        if (!readFile(joinPath(joinPath(job.project, folder), file), raw)) checked.findings.push_back({true, 0, "cannot read it"});
        else if (!validUtf8(raw)) checked.findings.push_back({true, 0, "it isn't UTF-8 text"});
        else {
            job.file = file;
            checked.findings = rules.check(plainText(raw));
        }
        for (const Finding& f : checked.findings) ++(f.error ? errors : warnings);
        ++count;
        std::printf("%s", checkedText(checked).c_str());
    };
    if (!job.only.empty()) {
        for (const std::string& file : std::vector<std::string>(job.only)) {
            job.file = file;
            const std::string why = file.empty() ? "give the path under " + rules.folder : badName(job, rules);
            if (why.empty()) {
                one(rules.folder, file);
                continue;
            }
            ++count, ++errors;
            std::printf("%s", checkedText({rules.folder + "/" + file, {{true, 0, why}}}).c_str());
        }
    } else {
        std::vector<std::string> files;
        listFiles(pathOf(job.project) / pathOf(rules.folder), rules, files);
        for (const std::string& f : files) one(rules.folder, f);
        // The files of source modules are the project's too: modules/<name>/assets
        std::vector<std::string> modules;
        std::error_code ec;
        if (rules.folder == "assets")
            for (fs::directory_iterator it(pathOf(job.project) / "modules", ec), end; !ec && it != end; it.increment(ec)) modules.push_back(utf8Of(it->path().filename()));
        std::sort(modules.begin(), modules.end());
        for (const std::string& m : modules) {
            files.clear();
            const std::string folder = "modules/" + m + "/assets";
            listFiles(pathOf(job.project) / pathOf(folder), rules, files);
            for (const std::string& f : files) one(folder, f);
        }
    }
    std::printf("CHECKED %zu file(s), %d error(s), %d warning(s)\n", count, errors, warnings);
    return errors ? 1 : 0;
}

} // namespace

bool validUtf8(std::string_view text) {
    for (size_t i = 0; i < text.size();) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        const size_t more = c < 0x80 ? 0 : c >= 0xC2 && c < 0xE0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : c >= 0xF0 && c < 0xF5 ? 3 : 4;
        if (more == 4 || i + more >= text.size() + (more == 0) || c == 0) return false;
        for (size_t k = 1; k <= more; ++k)
            if ((static_cast<unsigned char>(text[i + k]) & 0xC0) != 0x80) return false;
        i += more + 1;
    }
    return true;
}

bool CheckedFile::failed() const {
    return std::any_of(findings.begin(), findings.end(), [](const Finding& f) { return f.error; });
}

std::string checkedText(const CheckedFile& file) {
    std::string out = std::string("CHECK ") + (file.failed() ? "FAIL " : "ok ") + file.file + "\n";
    for (const Finding& f : file.findings) out += findingText(f);
    return out;
}

std::vector<CheckedFile> parseChecked(std::string_view output, bool* done) {
    std::vector<CheckedFile> out;
    if (done) *done = false;
    for (std::string_view line : linesOf(output)) {
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        const auto cut = [&line](std::string_view start) {
            if (line.substr(0, start.size()) != start) return false;
            line.remove_prefix(start.size());
            return true;
        };
        if (cut("CHECKED ")) {
            if (done) *done = true;
        } else if (cut("CHECK ok ") || cut("CHECK FAIL ")) out.push_back({std::string(line), {}});
        else if (!out.empty()) {
            Finding f;
            f.error = cut("  error");
            if (!f.error && !cut("  warning")) continue; // something else the tool said
            if (cut(" line "))
                while (!line.empty() && line[0] >= '0' && line[0] <= '9' && f.line < 100000000) {
                    f.line = f.line * 10 + (line[0] - '0');
                    line.remove_prefix(1);
                }
            if (!cut(": ")) continue;
            f.text = line;
            out.back().findings.push_back(std::move(f));
        }
    }
    return out;
}

std::string lineDiff(std::string_view before, std::string_view after, int context) {
    if (before == after) return {};
    const std::vector<std::string_view> a = linesOf(before), b = linesOf(after);
    size_t start = 0, end = 0;
    while (start < a.size() && start < b.size() && a[start] == b[start]) ++start;
    while (end + start < a.size() && end + start < b.size() && a[a.size() - 1 - end] == b[b.size() - 1 - end]) ++end;
    std::vector<DiffLine> all;
    for (size_t i = 0; i < start; ++i) all.push_back({' ', a[i]});
    const auto middle = [&](const std::vector<std::string_view>& of) { return std::vector<std::string_view>(of.begin() + static_cast<std::ptrdiff_t>(start), of.end() - static_cast<std::ptrdiff_t>(end)); };
    diffMiddle(middle(a), middle(b), all);
    for (size_t i = a.size() - end; i < a.size(); ++i) all.push_back({' ', a[i]});

    const size_t round = static_cast<size_t>(std::max(context, 0));
    std::vector<bool> shown(all.size(), false);
    bool any = false;
    for (size_t i = 0; i < all.size(); ++i) {
        if (all[i].mark == ' ') continue;
        any = true;
        for (size_t k = i > round ? i - round : 0; k < all.size() && k <= i + round; ++k) shown[k] = true;
    }
    if (!any) return "\\ only the line end of the last line differs\n";
    std::string out;
    size_t lineA = 1, lineB = 1;
    for (size_t i = 0; i < all.size();) {
        if (!shown[i]) {
            ++lineA, ++lineB, ++i; // only unchanged lines are left out
            continue;
        }
        size_t stop = i, countA = 0, countB = 0;
        for (; stop < all.size() && shown[stop]; ++stop) countA += all[stop].mark != '+', countB += all[stop].mark != '-';
        out += "@@ -" + std::to_string(countA ? lineA : lineA - 1) + "," + std::to_string(countA) + " +" + std::to_string(countB ? lineB : lineB - 1) + "," + std::to_string(countB) + " @@\n";
        for (; i < stop; ++i) (out += all[i].mark) += std::string(all[i].text) + "\n";
        lineA += countA, lineB += countB;
    }
    return out;
}

bool WriteJob::take(int& i, int argc, char** argv) {
    const auto value = [&](const char* name, std::string& out) {
        if (std::strcmp(argv[i], name) != 0 || i + 1 >= argc) return false;
        out = argv[++i];
        return true;
    };
    if (std::strcmp(argv[i], "--dry-run") == 0) return dryRun = true;
    if (std::strcmp(argv[i], "--check-files") == 0) return check = true;
    if (std::string one; value("--check-file", one)) return only.push_back(one), true;
    if (value("--undo-write", file)) return undo = true;
    return value("--write", file) || value("--from", from) || value("--base", base);
}

int runWrite(WriteJob& job, const WriteRules& rules) {
    if (job.check || !job.only.empty()) {
        if (!job.project.empty() && pathExists(joinPath(job.project, "mealkit.project"))) return checkFiles(job, rules);
        std::printf("CHECK FAIL %s\n  error: --project <folder with mealkit.project> is missing\n", job.project.empty() ? "." : job.project.c_str());
        return 1;
    }
    if (job.project.empty() || !pathExists(joinPath(job.project, "mealkit.project"))) return fail(job, "--project <folder with mealkit.project> is missing");
    if (job.file.empty()) return fail(job, "give the path under " + rules.folder);
    if (const std::string why = badName(job, rules); !why.empty()) return fail(job, why);
    const std::string path = joinPath(joinPath(job.project, rules.folder), job.file);
    std::string raw;
    const bool exists = pathExists(path);
    if (exists && !readFile(path, raw)) return fail(job, "cannot read " + path);
    if (job.undo) return undoWrite(job, path, exists, raw);

    std::string next, base;
    if (job.from.empty() || !readFile(job.from, next)) return fail(job, job.from.empty() ? "--from <text file> is missing" : "cannot read " + job.from);
    if (!validUtf8(next)) return fail(job, "the new text isn't UTF-8 text");
    const std::string before = plainText(raw);
    next = plainText(next);
    if (!job.base.empty()) {
        if (!readFile(job.base, base)) return fail(job, "cannot read " + job.base);
        if (!exists || plainText(base) != before) return fail(job, "the file was changed in the meantime: read it again");
    }
    if (exists && next == before) {
        std::printf("WRITE same %s\n", job.file.c_str());
        return 0;
    }

    std::map<std::pair<bool, std::string>, int> old;
    if (exists)
        for (const Finding& f : rules.check(before)) ++old[{f.error, f.text}];
    std::vector<Finding> fresh;
    int stayed = 0, errors = 0;
    for (const Finding& f : rules.check(next)) {
        if (const auto it = old.find({f.error, f.text}); it != old.end() && it->second > 0) {
            --it->second, ++stayed;
            continue;
        }
        errors += f.error;
        fresh.push_back(f);
    }
    if (errors) {
        fail(job, std::to_string(errors) + " error(s) in the new text, nothing is written");
        for (const Finding& f : fresh) print(f);
        return 1;
    }
    if (!job.dryRun) {
        const std::string text = windowsLines(raw) ? withWindowsLines(next) : next;
        History history(job);
        if (!history.add(exists ? &raw : nullptr, text)) return fail(job, "cannot write " + utf8Of(history.folder) + ", where the text for --undo-write goes");
        if (!writeFile(path, text)) {
            history.remove(history.numbers.back());
            return fail(job, "cannot write " + path);
        }
        history.trim();
    }
    std::printf("WRITE %s %s%s%s\n", job.dryRun ? "preview" : "ok", job.file.c_str(), exists ? "" : ": a new file", job.dryRun ? (exists ? ": nothing is written yet" : ", nothing is written yet") : "");
    for (const Finding& f : fresh) print(f);
    if (stayed) std::printf("  %d problem(s) were there before\n", stayed);
    printDiff(before, next);
    return 0;
}

} // namespace mkcontract
