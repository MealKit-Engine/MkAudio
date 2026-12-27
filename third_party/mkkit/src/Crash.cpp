// The handler runs in a program that is already broken: it only uses text prepared before and the system's own calls (on POSIX the
// async-signal-safe ones, and backtrace and dladdr last, with a time limit). Everything else happens at the next start.
#include "mkkit/Crash.h"

#include <mkcontract/Files.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>
#include <filesystem>
#include <iterator>
#include <mutex>
#include <utility>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <dbghelp.h>
#include <process.h>

#include <csignal>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__has_include)
#if __has_include(<execinfo.h>)
#include <dlfcn.h>
#include <execinfo.h>
#define MKKIT_BACKTRACE 1
#endif
#endif
#endif

namespace mkkit {
namespace {

namespace fs = std::filesystem;
using FileTime = fs::file_time_type;

constexpr std::size_t kInfoSize = 4096, kLogSize = 16 * 1024, kMostReports = 20;
constexpr const char* kPending = "pending-"; // + process id: what the handler writes into
constexpr const char* kTaking = "taking-";   // the same while a start packs it
constexpr auto kLeftOver = std::chrono::hours(24);   // a folder without a finished crash.txt goes away after this
constexpr auto kHalfWritten = std::chrono::seconds(10); // the handler died too: what it wrote until then counts

// What the handler writes, ready to be written. Two copies of info.txt: the handler never sees one that is being changed
char g_info[2][kInfoSize];
std::atomic<const char*> g_infoNow{nullptr};
char g_log[kLogSize]; // a ring
std::atomic<std::size_t> g_logEnd{0}; // bytes written so far
std::atomic<bool> g_installed{false};

std::mutex g_mutex; // what the program itself changes
std::string g_head;
std::vector<std::pair<std::string, std::string>> g_lines;
std::chrono::steady_clock::time_point g_start;

std::string oneLine(std::string text) {
    for (char& c : text)
        if (c == '\n' || c == '\r') c = ' ';
    return text;
}

void writeInfo() { // under g_mutex
    std::string text = g_head;
    for (const auto& [key, value] : g_lines) text += key + " = " + value + "\n";
    char* free = g_infoNow.load() == g_info[0] ? g_info[1] : g_info[0];
    std::snprintf(free, kInfoSize, "%s", text.c_str());
    g_infoNow = free;
}

const char* systemName() {
#if defined(_WIN32)
    return "Windows";
#elif defined(__APPLE__)
    return "macOS";
#else
    return "Linux";
#endif
}

// ---------------------------------------------------------------- The handler

#ifdef _WIN32

std::wstring g_root, g_folder; // without a separator at the end
using WriteDump = decltype(&MiniDumpWriteDump);
WriteDump g_writeDump = nullptr; // found at the start: loading dbghelp.dll inside the handler can fail
constexpr DWORD kAbort = 0xE0000AB0; // as in the engine: abort() raised so that the filter sees it

HANDLE createFile(const wchar_t* name) {
    static wchar_t path[1024]; // not on the stack: it may be what ran out
    if (g_folder.size() + std::wcslen(name) + 2 > std::size(path)) return INVALID_HANDLE_VALUE;
    std::wcscpy(path, g_folder.c_str());
    std::wcscat(path, L"\\");
    std::wcscat(path, name);
    return CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
}

void writeFileNow(const wchar_t* name, const char* const* parts, const std::size_t* sizes, int count) {
    const HANDLE file = createFile(name);
    if (file == INVALID_HANDLE_VALUE) return;
    for (int i = 0; i < count; ++i) {
        DWORD written = 0;
        WriteFile(file, parts[i], static_cast<DWORD>(sizes[i]), &written, nullptr);
    }
    CloseHandle(file);
}

#else

std::string g_root, g_folder;
std::string g_infoPath, g_logPath, g_partPath, g_crashPath; // of the files in it

void writeAll(int file, const char* data, std::size_t size) {
    while (size > 0) {
        const ssize_t n = ::write(file, data, size);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return;
        data += n, size -= static_cast<std::size_t>(n);
    }
}

#endif

// The ring in order: its older part, then its newer one
int logParts(const char* parts[2], std::size_t sizes[2]) {
    const std::size_t end = g_logEnd.load(), at = end % kLogSize;
    if (end <= kLogSize) {
        parts[0] = g_log, sizes[0] = end;
        return 1;
    }
    parts[0] = g_log + at, sizes[0] = kLogSize - at;
    parts[1] = g_log, sizes[1] = at;
    return 2;
}

#ifdef _WIN32

// The report is written by a thread of its own that waits from the start: after a stack overflow the thread that crashed has no room left
HANDLE g_crashed = nullptr, g_written = nullptr; // events
EXCEPTION_POINTERS* g_exception = nullptr;
DWORD g_crashedThread = 0;

void writeReport(EXCEPTION_POINTERS* info, DWORD thread) {
    CreateDirectoryW(g_root.c_str(), nullptr);
    CreateDirectoryW(g_folder.c_str(), nullptr);
    if (const char* text = g_infoNow.load()) {
        const std::size_t size = std::strlen(text);
        writeFileNow(L"info.txt", &text, &size, 1);
    }
    const char* parts[2];
    std::size_t sizes[2];
    writeFileNow(L"log.txt", parts, sizes, logParts(parts, sizes));
    if (g_writeDump) {
        const HANDLE file = createFile(L"crash.dmp");
        if (file != INVALID_HANDLE_VALUE) {
            MINIDUMP_EXCEPTION_INFORMATION e{thread, info, FALSE};
            g_writeDump(GetCurrentProcess(), GetCurrentProcessId(), file, MiniDumpWithIndirectlyReferencedMemory, info ? &e : nullptr, nullptr, nullptr);
            CloseHandle(file);
        }
    }
    const EXCEPTION_RECORD* r = info ? info->ExceptionRecord : nullptr;
    char text[256];
    std::snprintf(text, sizeof text, "exception = %08lx%s\naddress = %p\nthread = %lu\n", r ? r->ExceptionCode : 0ul,
                  r && r->ExceptionCode == kAbort ? " (abort)" : "", r ? r->ExceptionAddress : nullptr, thread);
    const char* whole = text;
    const std::size_t size = std::strlen(text);
    writeFileNow(L"crash.txt", &whole, &size, 1); // last: it says the rest is there
}

DWORD WINAPI reportThread(void*) {
    WaitForSingleObject(g_crashed, INFINITE);
    writeReport(g_exception, g_crashedThread);
    SetEvent(g_written);
    return 0;
}

constexpr DWORD kCppException = 0xE06D7363; // what `throw` raises with MSVC

// The words of an uncaught C++ exception. With a filter of our own the C runtime doesn't call std::terminate for it, so onTerminate
// never sees it. What MSVC passes along: the object and the list of types it can be caught as
void logCppException(const EXCEPTION_RECORD& r) {
    std::string what = "Uncaught exception";
#ifndef _MSC_VER
    (void)r;
#else
    struct Throw { DWORD attributes, unwind, forward, types; };
    struct Type { DWORD properties, descriptor; int offset, virtualBase, inVirtualBase, size; DWORD copy; };
    struct Descriptor { const void* table; void* spare; char name[1]; };
    const ULONG_PTR base = r.NumberParameters >= 4 ? r.ExceptionInformation[3] : 0; // the addresses in it are relative to the module (64 bit)
    if (r.NumberParameters >= 3 && r.ExceptionInformation[1] && r.ExceptionInformation[2]) {
        const DWORD* types = reinterpret_cast<const DWORD*>(base + reinterpret_cast<const Throw*>(r.ExceptionInformation[2])->types);
        for (DWORD i = 0; i < types[0]; ++i) {
            const Type& type = *reinterpret_cast<const Type*>(base + types[1 + i]);
            if (type.virtualBase != -1 || std::strcmp(reinterpret_cast<const Descriptor*>(base + type.descriptor)->name, ".?AVexception@std@@") != 0) continue;
            what += std::string(": ") + reinterpret_cast<const std::exception*>(r.ExceptionInformation[1] + static_cast<ULONG_PTR>(type.offset))->what();
            break;
        }
    }
#endif
    crashLog(what, CrashLog::Error);
}

LONG WINAPI onException(EXCEPTION_POINTERS* info) { // little stack: see g_crashed
    static volatile LONG entered = 0;
    if (InterlockedExchange(&entered, 1)) { // a second thread: the first one ends the program
        Sleep(INFINITE);
        return EXCEPTION_EXECUTE_HANDLER;
    }
    const DWORD code = info && info->ExceptionRecord ? info->ExceptionRecord->ExceptionCode : 1;
    if (code == kCppException) logCppException(*info->ExceptionRecord);
    g_exception = info, g_crashedThread = GetCurrentThreadId();
    SetEvent(g_crashed);
    WaitForSingleObject(g_written, 10000); // a report that hangs is left
    TerminateProcess(GetCurrentProcess(), code);
    return EXCEPTION_EXECUTE_HANDLER;
}

void raiseAbort() { RaiseException(kAbort, EXCEPTION_NONCONTINUABLE, 0, nullptr); }
void onAbort(int) { raiseAbort(); }
void onInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) { raiseAbort(); }

bool installHandler(const fs::path& root) {
    if (IsDebuggerPresent()) return false;
    g_root = root.wstring();
    g_folder = (root / (kPending + std::to_string(_getpid()))).wstring();
    if (const HMODULE library = LoadLibraryW(L"dbghelp.dll")) g_writeDump = reinterpret_cast<WriteDump>(reinterpret_cast<void*>(GetProcAddress(library, "MiniDumpWriteDump")));
    g_crashed = CreateEventW(nullptr, FALSE, FALSE, nullptr), g_written = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    const HANDLE thread = g_crashed && g_written ? CreateThread(nullptr, 0, reportThread, nullptr, 0, nullptr) : nullptr;
    if (!thread) return false;
    CloseHandle(thread);
    ULONG room = 32 * 1024; // kept free on this thread's stack for the filter itself
    SetThreadStackGuarantee(&room);
    SetUnhandledExceptionFilter(onException);
    std::signal(SIGABRT, onAbort);
#ifdef _MSC_VER
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT); // no dialog before the handler
    _set_purecall_handler(raiseAbort);
    _set_invalid_parameter_handler(onInvalidParameter);
#endif
    return true;
}

#else

void writeFileNow(const std::string& path, const char* const* parts, const std::size_t* sizes, int count) {
    const int file = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (file < 0) return;
    for (int i = 0; i < count; ++i) writeAll(file, parts[i], sizes[i]);
    ::close(file);
}

void writeText(int file, const char* text) { writeAll(file, text, std::strlen(text)); }
void writeNumber(int file, std::uintptr_t value, unsigned base) {
    char digits[24];
    std::size_t at = sizeof digits;
    do digits[--at] = "0123456789abcdef"[value % base], value /= base;
    while (value > 0 && at > 0);
    writeAll(file, digits + at, sizeof digits - at);
}

#ifdef MKKIT_BACKTRACE
// Where it happened: the innermost place in this program, also when the signal came from a library it called (abort, memcpy)
void writeStack(int file) {
    void* frames[64];
    const int count = backtrace(frames, 64);
    Dl_info own{};
    if (!dladdr(reinterpret_cast<void*>(&writeStack), &own)) return;
    const auto isOwn = [&](int i) {
        Dl_info at{};
        return dladdr(frames[i], &at) && at.dli_fbase == own.dli_fbase;
    };
    int i = 0;
    while (i < count && isOwn(i)) ++i; // this handler; the system's part that called it comes next
    while (i < count && !isOwn(i)) ++i;
    if (i < count) {
        const char* name = std::strrchr(own.dli_fname, '/');
        writeText(file, "place = ");
        writeText(file, name ? name + 1 : own.dli_fname);
        writeText(file, "+0x");
        writeNumber(file, reinterpret_cast<std::uintptr_t>(frames[i]) - reinterpret_cast<std::uintptr_t>(own.dli_fbase), 16);
        writeText(file, "\n");
    }
    writeText(file, "\nstack:\n");
    backtrace_symbols_fd(frames, count, file);
}
#endif

void onSignal(int sig) {
    static std::atomic<bool> entered{false};
    static pthread_t first;
    if (entered.exchange(true)) {
        if (!pthread_equal(first, pthread_self()))
            for (;;) ::pause(); // a second thread: the first one ends the program
        std::signal(sig, SIG_DFL); // this handler crashed: what it wrote until here has to do
        ::raise(sig);
        return;
    }
    first = pthread_self();
    std::signal(SIGALRM, SIG_DFL);
    ::alarm(5); // a handler that hangs is ended
    ::mkdir(g_root.c_str(), 0700);
    ::mkdir(g_folder.c_str(), 0700);
    if (const char* text = g_infoNow.load()) {
        const std::size_t size = std::strlen(text);
        writeFileNow(g_infoPath, &text, &size, 1);
    }
    const char* parts[2];
    std::size_t sizes[2];
    writeFileNow(g_logPath, parts, sizes, logParts(parts, sizes));
    const int file = ::open(g_partPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (file >= 0) {
        writeText(file, "signal = ");
        writeNumber(file, static_cast<std::uintptr_t>(sig), 10);
        writeText(file, "\n");
#ifdef MKKIT_BACKTRACE
        writeStack(file);
#endif
        ::close(file);
        ::rename(g_partPath.c_str(), g_crashPath.c_str()); // the name says the rest is there
    }
    std::signal(sig, SIG_DFL); // ends as it would have without this handler, once it returns: exit code, core dump
    ::raise(sig);
}

bool installHandler(const fs::path& root) {
    g_root = root.string();
    g_folder = (root / (kPending + std::to_string(::getpid()))).string();
    g_infoPath = g_folder + "/info.txt", g_logPath = g_folder + "/log.txt";
    g_partPath = g_folder + "/crash.part", g_crashPath = g_folder + "/crash.txt";
#ifdef MKKIT_BACKTRACE
    void* frame = nullptr;
    backtrace(&frame, 1); // loads what it needs now, not inside the handler
#endif
    static char stack[64 * 1024]; // a stack overflow leaves no room on the thread's own
    stack_t other{};
    other.ss_sp = stack;
    other.ss_size = sizeof stack;
    sigaltstack(&other, nullptr);
    struct sigaction action{};
    action.sa_handler = onSignal;
    action.sa_flags = SA_ONSTACK;
    sigemptyset(&action.sa_mask);
    for (const int sig : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT}) sigaction(sig, &action, nullptr);
    return true;
}

#endif

void onTerminate() {
    std::string what = "Ended by std::terminate";
    if (const std::exception_ptr e = std::current_exception()) {
        try {
            std::rethrow_exception(e);
        } catch (const std::exception& known) {
            what = std::string("Uncaught exception: ") + known.what();
        } catch (...) {
            what = "Uncaught exception";
        }
    }
    crashLog(what, CrashLog::Error);
    std::abort();
}

// ---------------------------------------------------------------- The next start

std::uint32_t crc32(const std::string& data) {
    std::uint32_t crc = 0xFFFFFFFFu;
    for (const char c : data) {
        crc ^= static_cast<unsigned char>(c);
        for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

// Stored, not compressed, like the engine's reports
std::string zipOf(const std::vector<std::pair<std::string, std::string>>& files) {
    std::string out, directory;
    const auto number = [](std::string& to, std::uint32_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) to += static_cast<char>((v >> (8 * i)) & 0xFF);
    };
    for (const auto& [name, data] : files) {
        const std::uint32_t at = static_cast<std::uint32_t>(out.size());
        std::string entry; // the part both headers share
        number(entry, 20, 2), number(entry, 0, 2), number(entry, 0, 2), number(entry, 0, 2), number(entry, 0x21, 2); // version, flags, stored, 1980-01-01
        number(entry, crc32(data), 4);
        number(entry, static_cast<std::uint32_t>(data.size()), 4), number(entry, static_cast<std::uint32_t>(data.size()), 4);
        number(entry, static_cast<std::uint32_t>(name.size()), 2), number(entry, 0, 2);
        out += "PK\x03\x04" + entry + name + data;
        directory += "PK\x01\x02";
        number(directory, 20, 2);
        directory += entry;
        number(directory, 0, 2), number(directory, 0, 2), number(directory, 0, 2), number(directory, 0, 4), number(directory, at, 4);
        directory += name;
    }
    const std::uint32_t start = static_cast<std::uint32_t>(out.size()), count = static_cast<std::uint32_t>(files.size());
    out += directory + "PK\x05\x06";
    number(out, 0, 2), number(out, 0, 2), number(out, count, 2), number(out, count, 2);
    number(out, static_cast<std::uint32_t>(directory.size()), 4), number(out, start, 4), number(out, 0, 2);
    return out;
}

std::string stampOf(FileTime time) {
    const auto system = std::chrono::system_clock::now() + std::chrono::duration_cast<std::chrono::system_clock::duration>(time - FileTime::clock::now());
    const std::time_t seconds = std::chrono::system_clock::to_time_t(system);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &seconds);
#else
    localtime_r(&seconds, &local);
#endif
    char text[32];
    std::strftime(text, sizeof text, "%Y-%m-%d_%H-%M", &local);
    return text;
}

// One folder a handler wrote, as a report; "" when it isn't one (yet)
std::string pack(const fs::path& root, const fs::path& folder, const std::string& taking) {
    std::error_code ec;
    fs::path crash = folder / "crash.txt";
    FileTime time = fs::last_write_time(crash, ec);
    const FileTime now = FileTime::clock::now();
    if (ec) {
        crash = folder / "crash.part";
        time = fs::last_write_time(crash, ec);
        if (ec || now - time < kHalfWritten) {
            const FileTime made = fs::last_write_time(folder, ec);
            if (!ec && now - made > kLeftOver) fs::remove_all(folder, ec);
            return {};
        }
    }
    const fs::path mine = root / taking; // two windows starting at once: only one can rename it
    fs::remove_all(mine, ec);
    fs::rename(folder, mine, ec);
    if (ec) return {};
    std::vector<std::pair<std::string, std::string>> files;
    for (const char* name : {"info.txt", "crash.txt", "log.txt", "crash.dmp"}) {
        std::string data;
        const fs::path from = std::strcmp(name, "crash.txt") == 0 ? mine / crash.filename() : mine / name;
        if (mkcontract::readFile(mkcontract::utf8Of(from), data)) files.emplace_back(name, std::move(data));
    }
    const std::string stamp = stampOf(time);
    fs::path to = root / (stamp + ".zip");
    for (int n = 2; fs::exists(to, ec); ++n) to = root / (stamp + "-" + std::to_string(n) + ".zip");
    const std::string path = mkcontract::utf8Of(to);
    if (!mkcontract::writeFile(path, zipOf(files))) {
        fs::rename(mine, folder, ec); // for the next start
        return {};
    }
    fs::last_write_time(to, time, ec);
    fs::remove_all(mine, ec);
    return path;
}

std::string packAll(const fs::path& root, const std::string& taking) {
    std::error_code ec;
    std::vector<fs::path> folders;
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = mkcontract::utf8Of(it->path().filename());
        if (name.rfind(kPending, 0) == 0 || name.rfind(kTaking, 0) == 0) folders.push_back(it->path());
    }
    std::string newest;
    FileTime newestTime{};
    for (const fs::path& folder : folders) {
        const std::string report = pack(root, folder, taking);
        if (report.empty()) continue;
        const FileTime time = fs::last_write_time(mkcontract::pathOf(report), ec);
        if (newest.empty() || time > newestTime) newest = report, newestTime = time;
    }
    if (newest.empty()) return newest;
    std::vector<std::pair<FileTime, fs::path>> reports;
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code failed;
        if (it->path().extension() == ".zip") reports.emplace_back(it->last_write_time(failed), it->path());
    }
    std::sort(reports.rbegin(), reports.rend());
    for (std::size_t i = kMostReports; i < reports.size(); ++i) fs::remove(reports[i].second, ec);
    return newest;
}

} // namespace

std::string installCrashReports(const std::string& app, const std::string& version, const std::string& userDir) {
    if (g_installed) return {};
    const char* replaced = std::getenv("MEALKIT_CRASH_DIR");
    if (!(replaced && *replaced) && userDir.empty()) return {};
    const fs::path root = replaced && *replaced ? mkcontract::pathOf(replaced) : mkcontract::pathOf(userDir) / "crash";
#ifdef _WIN32
    const int process = _getpid();
#else
    const int process = static_cast<int>(::getpid());
#endif
    const std::string report = packAll(root, kTaking + std::to_string(process));
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_start = std::chrono::steady_clock::now();
        g_head = "# " + app + " crash report\nprogram = " + app + "\nversion = " + version + "\nsystem = " + systemName() + "\n";
        writeInfo();
    }
    g_installed = installHandler(root);
    if (g_installed) std::set_terminate(onTerminate);
    return report;
}

void crashInfo(const std::string& key, const std::string& value) {
    if (!g_installed) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    std::erase_if(g_lines, [&](const auto& line) { return line.first == key; });
    if (!value.empty()) g_lines.emplace_back(key, oneLine(value));
    writeInfo();
}

void crashLog(const std::string& line, CrashLog level) {
    if (!g_installed) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    char head[48]; // the engine's log line: "[seconds][LEVEL] message"
    std::snprintf(head, sizeof head, "[%8.2f][%s] ", std::chrono::duration<double>(std::chrono::steady_clock::now() - g_start).count(),
                  level == CrashLog::Error ? "ERROR" : level == CrashLog::Warning ? "WARN " : "INFO ");
    std::string text = head + oneLine(line.substr(0, 1000)) + "\n";
    std::size_t end = g_logEnd.load();
    for (const char c : text) g_log[end++ % kLogSize] = c;
    g_logEnd = end;
}

} // namespace mkkit
