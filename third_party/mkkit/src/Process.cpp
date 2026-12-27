// runProgram: starting another program, reading what it prints and ending it with everything it started
#include "mkkit/Jobs.h"

#include <mkcontract/Files.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace mkkit {
namespace {

using Clock = std::chrono::steady_clock;
constexpr const char* kStopVariable = "MKKIT_JOB";
constexpr const char* kProgressLine = "MKJOB progress ";
constexpr const char* kCommitLine = "MKJOB commit";
constexpr auto kKillAfter = std::chrono::seconds(3);          // SIGTERM lets git take its lock files along
constexpr auto kLeftBehind = std::chrono::milliseconds(300);  // a daemon the program started can hold its output open for good

// Splits what comes in into lines, takes the job lines out and keeps the rest
class OutputReader {
public:
    OutputReader(const RunOptions& options, std::string& output) : m_options(options), m_output(output) {}
    bool committed = false;
    void feed(const char* data, std::size_t size) {
        for (std::size_t i = 0; i < size; ++i) {
            const char c = data[i];
            if (m_cr) {
                m_cr = false;
                if (c == '\n') {
                    end("\r\n");
                    continue;
                }
                transient();
            }
            if (c == '\r') m_cr = true;
            else if (c == '\n') end("\n");
            else m_line += c;
        }
    }
    void finish() {
        if (!m_line.empty()) end("");
    }

private:
    void transient() { // "45%\r": the next text overwrites it
        progressOf(m_line);
        m_line.clear();
    }
    void end(const char* eol) {
        if (m_line == kCommitLine) {
            committed = true;
            if (m_options.commit) m_options.commit();
        } else if (m_line.rfind(kProgressLine, 0) == 0) {
            JobProgress p;
            unsigned long long done = 0, total = 0;
            int permille = -1, used = 0;
            if (std::sscanf(m_line.c_str() + std::strlen(kProgressLine), "%llu %llu %d%n", &done, &total, &permille, &used) == 3) {
                p.done = done;
                p.total = total;
                p.fraction = permille < 0 ? -1.0f : static_cast<float>(permille) / 1000.0f;
                const std::size_t what = m_line.find_first_not_of(' ', std::strlen(kProgressLine) + static_cast<std::size_t>(used));
                if (what != std::string::npos) p.what = m_line.substr(what);
                if (m_options.progress) m_options.progress(p);
            }
        } else {
            progressOf(m_line);
            m_output += m_line + eol;
        }
        m_line.clear();
    }
    void progressOf(const std::string& line) {
        JobProgress p;
        if (m_options.readProgress && m_options.readProgress(line, p) && m_options.progress) m_options.progress(p);
    }
    const RunOptions& m_options;
    std::string& m_output;
    std::string m_line;
    bool m_cr = false;
};

// Whether the program has to end: somebody asked, or it ran too long
bool endNow(const RunOptions& options, Clock::time_point startedAt, RunResult& result) {
    if (options.stop == StopMode::None) return false;
    if (options.stopRequested && options.stopRequested()) return true;
    result.timedOut = options.stop == StopMode::Kill && options.timeoutSeconds > 0 && Clock::now() - startedAt >= std::chrono::seconds(options.timeoutSeconds);
    return result.timedOut;
}

// The file whose existence asks the program to stop
class StopFile {
public:
    explicit StopFile(bool used) {
        if (!used) return;
        static std::atomic<unsigned> count{0};
        std::error_code ec;
        const auto ticks = std::chrono::system_clock::now().time_since_epoch().count();
        m_path = std::filesystem::temp_directory_path(ec) / ("mkjob-" + std::to_string(ticks) + "-" + std::to_string(++count) + ".stop");
    }
    ~StopFile() {
        std::error_code ec;
        if (!m_path.empty()) std::filesystem::remove(m_path, ec);
    }
    void create() const { std::ofstream(m_path) << "stop\n"; }
    std::string path() const { return mkcontract::utf8Of(m_path); }

private:
    std::filesystem::path m_path;
};

std::vector<std::pair<std::string, std::string>> environmentOf(const RunOptions& options, const StopFile& file) {
    std::vector<std::pair<std::string, std::string>> set = options.environment;
    set.emplace_back(kStopVariable, file.path()); // blank also hides the one this process has: that one is for this process
    return set;
}

} // namespace

#ifdef _WIN32
namespace {

std::wstring wide(const std::string& text) {
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

std::string errorText(DWORD code) {
    wchar_t* text = nullptr;
    const DWORD size = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0,
                                      reinterpret_cast<wchar_t*>(&text), 0, nullptr);
    std::string out = "error " + std::to_string(code);
    if (size && text) {
        const int bytes = WideCharToMultiByte(CP_UTF8, 0, text, static_cast<int>(size), nullptr, 0, nullptr, nullptr);
        out.assign(static_cast<std::size_t>(bytes), '\0');
        WideCharToMultiByte(CP_UTF8, 0, text, static_cast<int>(size), out.data(), bytes, nullptr, nullptr);
        while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' ')) out.pop_back();
    }
    if (text) LocalFree(text);
    return out;
}

// One argument the way CommandLineToArgvW and the C runtime read it back
void appendArgument(std::wstring& line, const std::wstring& arg) {
    if (!line.empty()) line += L' ';
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        line += arg;
        return;
    }
    line += L'"';
    std::size_t slashes = 0;
    for (const wchar_t c : arg) {
        if (c == L'\\') {
            ++slashes;
            continue;
        }
        line.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        slashes = 0;
        line += c;
    }
    line.append(slashes * 2, L'\\');
    line += L'"';
}

std::wstring environmentBlock(const std::vector<std::pair<std::string, std::string>>& set) {
    std::vector<std::wstring> entries;
    if (wchar_t* block = GetEnvironmentStringsW()) {
        for (const wchar_t* at = block; *at; at += std::wcslen(at) + 1) entries.emplace_back(at);
        FreeEnvironmentStringsW(block);
    }
    for (const auto& [name, value] : set) {
        const std::wstring key = wide(name) + L"=";
        std::erase_if(entries, [&](const std::wstring& e) { return e.size() >= key.size() && _wcsnicmp(e.c_str(), key.c_str(), key.size()) == 0; });
        if (!value.empty()) entries.push_back(key + wide(value));
    }
    std::wstring out;
    for (const std::wstring& e : entries) out += e + L'\0';
    out += L'\0';
    return out;
}

} // namespace

RunResult runProgram(const std::vector<std::string>& args, const RunOptions& options) {
    RunResult result;
    if (args.empty()) return result;
    const StopFile stopFile(options.stop == StopMode::Ask);
    std::wstring line;
    for (const std::string& a : args) appendArgument(line, wide(a));
    std::wstring environment = environmentBlock(environmentOf(options, stopFile));

    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
    HANDLE read = nullptr, write = nullptr;
    if (!CreatePipe(&read, &write, &inherit, 0)) {
        result.output = "Cannot start " + args[0] + ": " + errorText(GetLastError());
        return result;
    }
    SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);
    HANDLE input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);

    // Only these two handles go along: another job started at the same moment must not hold this one's pipe open
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<unsigned char> storage(size);
    STARTUPINFOEXW info{};
    info.StartupInfo.cb = sizeof info;
    info.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    info.StartupInfo.hStdInput = input;
    info.StartupInfo.hStdOutput = write;
    info.StartupInfo.hStdError = write;
    info.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    HANDLE handles[] = {input, write};
    InitializeProcThreadAttributeList(info.lpAttributeList, 1, 0, &size);
    UpdateProcThreadAttribute(info.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof handles, nullptr, nullptr);

    PROCESS_INFORMATION process{};
    const BOOL started = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE,
                                        CREATE_NO_WINDOW | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT, environment.data(),
                                        nullptr, &info.StartupInfo, &process);
    const DWORD error = GetLastError();
    DeleteProcThreadAttributeList(info.lpAttributeList);
    CloseHandle(write);
    CloseHandle(input);
    if (!started) {
        CloseHandle(read);
        result.output = "Cannot start " + args[0] + ": " + errorText(error);
        return result;
    }
    // The job object holds the program and whatever it starts, so all of it can be ended
    HANDLE group = CreateJobObjectW(nullptr, nullptr);
    const bool grouped = group && AssignProcessToJobObject(group, process.hProcess);
    ResumeThread(process.hThread);
    CloseHandle(process.hThread);

    const Clock::time_point startedAt = Clock::now();
    OutputReader reader(options, result.output);
    char buffer[8192];
    bool open = true, exited = false, asked = false;
    Clock::time_point exitedAt;
    for (;;) {
        bool got = false;
        DWORD available = 0;
        if (open && !PeekNamedPipe(read, nullptr, 0, nullptr, &available, nullptr)) open = false;
        if (open && available > 0) {
            DWORD bytes = 0;
            if (ReadFile(read, buffer, static_cast<DWORD>(std::min<std::size_t>(available, sizeof buffer)), &bytes, nullptr) && bytes > 0) {
                reader.feed(buffer, bytes);
                got = true;
            }
        }
        if (!exited && WaitForSingleObject(process.hProcess, got ? 0 : 20) == WAIT_OBJECT_0) {
            exited = true;
            exitedAt = Clock::now();
        }
        if (exited && !got && (!open || Clock::now() - exitedAt > kLeftBehind)) break;
        if (exited && !got) Sleep(10);
        if (!asked && !exited && !reader.committed && endNow(options, startedAt, result)) {
            asked = true;
            if (options.stop == StopMode::Ask) stopFile.create();
            else if (grouped) TerminateJobObject(group, 1);
            else TerminateProcess(process.hProcess, 1);
        }
    }
    reader.finish();
    DWORD code = 0;
    GetExitCodeProcess(process.hProcess, &code);
    result.exitCode = static_cast<int>(code);
    result.stopped = asked && !result.timedOut && result.exitCode != 0;
    CloseHandle(read);
    CloseHandle(process.hProcess);
    if (group) CloseHandle(group);
    return result;
}

#else

RunResult runProgram(const std::vector<std::string>& args, const RunOptions& options) {
    RunResult result;
    if (args.empty()) return result;
    const StopFile stopFile(options.stop == StopMode::Ask);

    std::vector<std::string> variables;
    const auto set = environmentOf(options, stopFile);
    for (char** e = environ; e && *e; ++e) {
        const std::string entry = *e;
        const std::string name = entry.substr(0, entry.find('='));
        if (std::none_of(set.begin(), set.end(), [&](const auto& s) { return s.first == name; })) variables.push_back(entry);
    }
    for (const auto& [name, value] : set)
        if (!value.empty()) variables.push_back(name + "=" + value);
    std::vector<char*> argv, envp;
    for (const std::string& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    for (const std::string& v : variables) envp.push_back(const_cast<char*>(v.c_str()));
    envp.push_back(nullptr);

    int ends[2] = {-1, -1};
    if (pipe(ends) != 0) {
        result.output = "Cannot start " + args[0] + ": " + std::strerror(errno);
        return result;
    }
    for (const int fd : ends) fcntl(fd, F_SETFD, FD_CLOEXEC);
    posix_spawn_file_actions_t files;
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_addopen(&files, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&files, ends[1], 1);
    posix_spawn_file_actions_adddup2(&files, ends[1], 2);
    // To be ended with whatever it starts it gets a process group of its own. The others stay in this one's, so that ending
    // this program's group (or Ctrl+C in a terminal) reaches them too
    const bool grouped = options.stop == StopMode::Kill;
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    if (grouped) {
        posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
        posix_spawnattr_setpgroup(&attributes, 0);
    }
    pid_t pid = -1;
    const int error = posix_spawnp(&pid, argv[0], &files, &attributes, argv.data(), envp.data());
    posix_spawn_file_actions_destroy(&files);
    posix_spawnattr_destroy(&attributes);
    close(ends[1]);
    if (error != 0) {
        close(ends[0]);
        result.output = "Cannot start " + args[0] + ": " + std::strerror(error);
        return result;
    }

    const Clock::time_point startedAt = Clock::now();
    OutputReader reader(options, result.output);
    char buffer[8192];
    bool open = true, exited = false, asked = false, killed = false;
    int status = 0;
    Clock::time_point exitedAt, askedAt;
    for (;;) {
        bool got = false;
        if (open) {
            pollfd wait{ends[0], POLLIN, 0};
            if (poll(&wait, 1, 50) > 0) {
                const ssize_t bytes = read(ends[0], buffer, sizeof buffer);
                if (bytes > 0) {
                    reader.feed(buffer, static_cast<std::size_t>(bytes));
                    got = true;
                } else if (bytes == 0 || errno != EINTR) {
                    open = false;
                }
            }
        } else if (!exited) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        const Clock::time_point now = Clock::now();
        if (!exited && waitpid(pid, &status, WNOHANG) == pid) {
            exited = true;
            exitedAt = now;
        }
        const bool killing = asked && grouped;
        if (killing && !killed && now - askedAt > kKillAfter) {
            kill(-pid, SIGKILL);
            killed = true;
        }
        // What was told to end gets its time to do so; a daemon left behind by a program that ended by itself isn't waited for
        if (exited && !open) break;
        if (exited && !got && now - exitedAt > kLeftBehind && (!killing || killed)) break;
        if (!asked && !exited && !reader.committed && endNow(options, startedAt, result)) {
            asked = true;
            askedAt = now;
            if (options.stop == StopMode::Ask) stopFile.create();
            else kill(-pid, SIGTERM);
        }
    }
    reader.finish();
    close(ends[0]);
    result.exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    result.stopped = asked && !result.timedOut && result.exitCode != 0;
    return result;
}

#endif

namespace {
const std::string& stopFilePath() {
    static const std::string path = [] {
        const char* value = std::getenv(kStopVariable);
        return std::string(value ? value : "");
    }();
    return path;
}
} // namespace

bool insideJob() { return !stopFilePath().empty(); }

bool jobStopRequested() {
    std::error_code ec;
    return insideJob() && std::filesystem::exists(mkcontract::pathOf(stopFilePath()), ec);
}

void reportProgress(const JobProgress& p) {
    if (!insideJob()) return;
    const int permille = p.fraction < 0.0f ? -1 : static_cast<int>(p.fraction * 1000.0f);
    std::printf("%s%llu %llu %d %s\n", kProgressLine, static_cast<unsigned long long>(p.done), static_cast<unsigned long long>(p.total), permille, p.what.c_str());
    std::fflush(stdout);
}

void reportCommit() {
    if (!insideJob()) return;
    std::printf("%s\n", kCommitLine);
    std::fflush(stdout);
}

} // namespace mkkit
