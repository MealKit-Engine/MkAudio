#include "mkkit/Recovery.h"

#include <mkcontract/Files.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <random>
#include <sstream>
#include <string_view>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace mkkit {
namespace {

constexpr const char* kFormat = "recovery 1";
constexpr const char* kIndex = "index.txt";
constexpr const char* kLock = "lock";

std::string hashOf(std::string_view text) { // FNV-1a
    std::uint64_t h = 14695981039346656037ull;
    for (const char c : text) h = (h ^ static_cast<unsigned char>(c)) * 1099511628211ull;
    char out[17];
    std::snprintf(out, sizeof out, "%016llx", static_cast<unsigned long long>(h));
    return out;
}

std::string diskHash(const std::string& project, const std::string& path) {
    std::string text;
    return mkcontract::readFile(mkcontract::joinPath(project, path), text) ? hashOf(text) : "none";
}

std::string environment(const char* name) {
#if defined(_WIN32)
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || !value) return {};
    std::string out(value);
    std::free(value);
    return out;
#else
    const char* value = std::getenv(name);
    return value ? value : "";
#endif
}

// Everything in the folder but its lock, which Windows can't delete while it is held
void removeFiles(const std::string& dir) {
    std::error_code ec;
    std::vector<fs::path> files;
    for (fs::directory_iterator it(mkcontract::pathOf(dir), ec), end; !ec && it != end; it.increment(ec))
        if (it->path().filename() != kLock) files.push_back(it->path());
    // The index first: without it the rest is nothing to recover
    std::stable_partition(files.begin(), files.end(), [](const fs::path& p) { return p.filename() == kIndex; });
    for (const fs::path& p : files) fs::remove(p, ec);
}

struct Read {
    std::vector<RecoveryFile> files;
    unsigned next = 0;
};

Read readSession(const std::string& dir, const std::string& project) {
    Read out;
    std::string index;
    if (!mkcontract::readFile(mkcontract::joinPath(dir, kIndex), index)) return out;
    std::istringstream in(index);
    bool format = false;
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line == kFormat) format = true;
        if (!format || line.rfind("file ", 0) != 0) continue;
        std::istringstream words(line.substr(5));
        unsigned number = 0;
        std::string textHash, onDisk, path;
        if (!(words >> number >> textHash >> onDisk) || !std::getline(words >> std::ws, path)) continue;
        out.next = std::max(out.next, number + 1);
        RecoveryFile f;
        f.path = path;
        if (!mkcontract::readFile(mkcontract::joinPath(dir, std::to_string(number) + ".txt"), f.text) || hashOf(f.text) != textHash) continue; // cut short
        const std::string now = diskHash(project, path);
        if (now == textHash) continue; // it was saved after all
        f.changed = now != onDisk;
        out.files.push_back(std::move(f));
    }
    return out;
}

std::string localTime(fs::file_time_type time) {
    const auto system = std::chrono::system_clock::now() + std::chrono::duration_cast<std::chrono::system_clock::duration>(time - fs::file_time_type::clock::now());
    const std::time_t t = std::chrono::system_clock::to_time_t(system);
    std::tm parts{};
#if defined(_WIN32)
    localtime_s(&parts, &t);
#else
    localtime_r(&t, &parts);
#endif
    char out[32];
    std::strftime(out, sizeof out, "%Y-%m-%d %H:%M", &parts);
    return out;
}

} // namespace

// false when another program holds it (or the folder is gone)
bool Recovery::Lock::take(const std::string& directory) {
    release();
    const fs::path file = mkcontract::pathOf(mkcontract::joinPath(directory, kLock));
#if defined(_WIN32)
    const HANDLE h = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    handle = reinterpret_cast<std::intptr_t>(h);
#else
    const int fd = ::open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    std::error_code ec;
    // Another window may have removed the folder between the two calls: then this is the lock of a file that is gone
    if (flock(fd, LOCK_EX | LOCK_NB) != 0 || !fs::exists(file, ec)) {
        ::close(fd);
        return false;
    }
    handle = fd;
#endif
    dir = directory;
    return true;
}

void Recovery::Lock::release() {
    if (handle != -1) {
#if defined(_WIN32)
        CloseHandle(reinterpret_cast<HANDLE>(handle));
#else
        ::close(static_cast<int>(handle));
#endif
    }
    handle = -1;
    dir.clear();
}

Recovery::~Recovery() {
    m_session.release();
    m_old.release();
}

void Recovery::open(const std::string& userDir, const std::string& project) {
    close();
    const std::string replaced = environment("MEALKIT_RECOVERY_DIR");
    const std::string base = !replaced.empty() ? replaced : userDir.empty() ? std::string() : mkcontract::joinPath(userDir, "recovery");
    if (base.empty() || project.empty()) return;
    m_project = mkcontract::normalizeDirectory(project);
    m_root = mkcontract::joinPath(base, hashOf(m_project));

    std::error_code ec;
    std::vector<std::pair<fs::file_time_type, std::string>> sessions;
    for (fs::directory_iterator it(mkcontract::pathOf(m_root), ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code no;
        if (!it->is_directory(no)) continue;
        const fs::file_time_type time = fs::last_write_time(it->path() / kIndex, no);
        sessions.emplace_back(no ? fs::file_time_type::min() : time, mkcontract::utf8Of(it->path()));
    }
    std::sort(sessions.begin(), sessions.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& [time, dir] : sessions) {
        Lock lock;
        if (!lock.take(dir)) continue; // another window works there
        Read read = readSession(dir, m_project);
        if (read.files.empty()) {
            removeFiles(dir);
            lock.release();
            fs::remove_all(mkcontract::pathOf(dir), ec);
            continue;
        }
        m_found = std::move(read.files);
        m_foundTime = localTime(time);
        m_next = read.next;
        m_old = lock;
        break;
    }
}

void Recovery::close() {
    later();
    if (!m_session.dir.empty()) {
        const std::string dir = m_session.dir;
        removeFiles(dir);
        m_session.release();
        std::error_code ec;
        fs::remove_all(mkcontract::pathOf(dir), ec);
        fs::remove(mkcontract::pathOf(m_root), ec); // when it was the last one
    }
    m_root.clear();
    m_project.clear();
    m_written.clear();
    m_next = 0;
    m_at = 0.0;
    m_failed = false;
}

std::vector<RecoveryFile> Recovery::take() {
    // Its folder is this window's now, so a crash a moment later loses nothing
    m_session.release();
    m_session = m_old;
    m_old = Lock{};
    m_written.clear();
    return std::move(m_found);
}

void Recovery::drop() {
    const std::string dir = m_old.dir;
    if (!dir.empty()) {
        removeFiles(dir);
        m_old.release();
        std::error_code ec;
        fs::remove_all(mkcontract::pathOf(dir), ec);
    }
    later();
}

void Recovery::later() {
    m_old.release();
    m_found.clear();
    m_foundTime.clear();
}

bool Recovery::update(double now, const std::function<std::vector<RecoveryFile>()>& unsaved) {
    if (m_root.empty() || !m_found.empty()) return true; // the question about the last session comes first
    if (m_at == 0.0) m_at = now + kSeconds;
    if (now < m_at) return true;
    m_at = now + kSeconds;
    return keep(unsaved());
}

bool Recovery::saveNow(const std::function<std::vector<RecoveryFile>()>& unsaved) {
    return !m_root.empty() && keep(unsaved()) && !m_failed; // also while the last session's question is open: this one has its own folder
}

bool Recovery::keep(const std::vector<RecoveryFile>& files) {
    const bool same = std::equal(files.begin(), files.end(), m_written.begin(), m_written.end(),
                                 [](const RecoveryFile& a, const RecoveryFile& b) { return a.path == b.path && a.text == b.text; });
    if (same && !(files.empty() && !m_session.dir.empty())) return true;
    if (files.empty()) { // everything was saved or undone
        removeFiles(m_session.dir);
        const std::string dir = m_session.dir;
        m_session.release();
        std::error_code ec;
        fs::remove_all(mkcontract::pathOf(dir), ec);
        m_written.clear();
        return true;
    }
    const bool ok = write(files);
    if (ok) m_written = files;
    const bool say = !ok && !m_failed;
    m_failed = !ok;
    return !say;
}

bool Recovery::write(const std::vector<RecoveryFile>& files) {
    std::error_code ec;
    for (int i = 0; m_session.dir.empty() && i < 8; ++i) {
        std::random_device random;
        const std::string dir = mkcontract::joinPath(m_root, hashOf(std::to_string(random()) + " " + std::to_string(random())));
        fs::create_directories(mkcontract::pathOf(dir), ec);
        m_session.take(dir);
    }
    if (m_session.dir.empty()) return false;
    // New texts beside the old ones, then the index: a crash at any point leaves the last complete state
    const unsigned first = m_next;
    std::string index = std::string("# Unsaved work, kept in case the program ends without asking. Written by the program\n") + kFormat + "\nproject " + m_project + "\n";
    for (const RecoveryFile& f : files) {
        const std::string number = std::to_string(m_next++);
        if (!mkcontract::writeFile(mkcontract::joinPath(m_session.dir, number + ".txt"), f.text)) return false;
        index += "file " + number + " " + hashOf(f.text) + " " + diskHash(m_project, f.path) + " " + f.path + "\n";
    }
    if (!mkcontract::writeFile(mkcontract::joinPath(m_session.dir, kIndex), index)) return false;
    std::vector<fs::path> old;
    for (fs::directory_iterator it(mkcontract::pathOf(m_session.dir), ec), end; !ec && it != end; it.increment(ec)) {
        const std::string stem = mkcontract::utf8Of(it->path().stem());
        if (!stem.empty() && stem.find_first_not_of("0123456789") == std::string::npos && std::strtoul(stem.c_str(), nullptr, 10) < first) old.push_back(it->path());
    }
    for (const fs::path& p : old) fs::remove(p, ec);
    return true;
}

} // namespace mkkit
