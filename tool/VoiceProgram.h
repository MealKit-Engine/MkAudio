#pragma once

// Placeholder voices from a text-to-speech program the user has set up. Its settings are in the user's folder, never in a project: a project that
// could name a program to run would let a downloaded one run code. It is started directly with a list of arguments, no shell sees the text.
#include <algorithm>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

struct SDL_Process;

namespace mkaudio::tool {

struct VoiceProgram {
    std::string language;
    std::string program;                // file
    std::vector<std::string> arguments; // with {text} {textfile} {out} {lang} {speaker}
};
inline constexpr const char* kVoiceProgramFile = "voices.txt";

inline std::vector<VoiceProgram> readPrograms(std::string_view text) {
    std::vector<VoiceProgram> out;
    for (size_t at = 0; at < text.size();) {
        const size_t end = text.find('\n', at) == std::string_view::npos ? text.size() : text.find('\n', at);
        std::string line(text.substr(at, end - at));
        at = end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("language ", 0) == 0) out.push_back({line.substr(9), {}, {}});
        else if (!out.empty() && line.rfind("program ", 0) == 0) out.back().program = line.substr(8);
        else if (!out.empty() && line.rfind("argument ", 0) == 0) out.back().arguments.push_back(line.substr(9));
    }
    return out;
}
inline std::string writePrograms(const std::vector<VoiceProgram>& programs) {
    std::string out = "# Text-to-speech programs MkAudio starts for placeholder voices (Dialogue > Voice program)\n";
    for (const VoiceProgram& p : programs) {
        out += "language " + p.language + "\nprogram " + p.program + "\n";
        for (const std::string& a : p.arguments) out += "argument " + a + "\n";
    }
    return out;
}

// Why it isn't started, nullptr: it can be (Recordings.cpp has the texts for the translation). A name without its folder could find a program in the
// current folder, and .bat and .cmd go to cmd.exe, which reads the arguments once more: a text could run something there
inline constexpr const char* kProgramPath = "it needs the whole path of the program";
inline constexpr const char* kProgramFile = "there is no such file";
inline constexpr const char* kProgramBatch = ".bat and .cmd files can't be used: choose the program itself";
inline const char* programProblem(const std::string& program) {
    const std::filesystem::path p(std::u8string(program.begin(), program.end()));
    if (!p.is_absolute()) return kProgramPath;
    std::string name = program;
    while (!name.empty() && (name.back() == '.' || name.back() == ' ')) name.pop_back(); // Windows opens "a.bat. " as a.bat
    std::transform(name.begin(), name.end(), name.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    if (name.ends_with(".bat") || name.ends_with(".cmd")) return kProgramBatch;
    std::error_code ec;
    return std::filesystem::is_regular_file(p, ec) ? nullptr : kProgramFile;
}

// The program and its arguments. Each {name} is replaced once, so a text with "{out}" in it stays what it is
inline std::vector<std::string> commandOf(const VoiceProgram& p, const std::map<std::string, std::string>& values) {
    std::vector<std::string> out{p.program};
    for (const std::string& a : p.arguments) {
        std::string text;
        for (size_t at = 0; at < a.size();) {
            const size_t to = a[at] == '{' ? a.find('}', at) : std::string::npos;
            const auto value = to == std::string::npos ? values.end() : values.find(a.substr(at + 1, to - at - 1));
            if (value == values.end()) text += a[at++];
            else text += value->second, at = to + 1;
        }
        out.push_back(std::move(text));
    }
    return out;
}

// One run of it (VoiceProgram.cpp)
class VoiceRun {
public:
    enum class State { Running, Done, Failed, TimedOut };
    VoiceRun() = default;
    ~VoiceRun(); // ends it
    VoiceRun(const VoiceRun&) = delete;
    VoiceRun& operator=(const VoiceRun&) = delete;
    bool start(const std::vector<std::string>& command, std::string& error);
    State poll(); // once a frame. After kSeconds it is ended
    const std::string& output() const { return m_output; } // what it printed, the last 4 KB
    int exitCode() const { return m_exit; }
    static constexpr double kSeconds = 60.0;

private:
    void read();
    void end(bool kill);
    SDL_Process* m_process = nullptr;
    unsigned long long m_began = 0; // SDL_GetTicks
    std::string m_output;
    int m_exit = 0;
};

} // namespace mkaudio::tool
