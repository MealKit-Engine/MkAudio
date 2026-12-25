#include "VoiceProgram.h"
#include "Strings.h"

#include <SDL3/SDL.h>

namespace mkaudio::tool {

VoiceRun::~VoiceRun() { end(true); }

bool VoiceRun::start(const std::vector<std::string>& command, std::string& error) {
    end(true);
    m_output.clear();
    m_exit = 0;
    if (const char* problem = programProblem(command.empty() ? std::string() : command.front())) { // the settings can be older than what is on the disk
        error = tr(problem);
        return false;
    }
    std::vector<const char*> args;
    for (const std::string& a : command) args.push_back(a.c_str());
    args.push_back(nullptr);
    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, args.data());
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
#ifdef SDL_PLATFORM_WINDOWS
    // No console window for each line. SDL reports 0 as the exit code of such a program then: whether it worked is told by the file it wrote
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true);
#endif
    m_process = SDL_CreateProcessWithProperties(props);
    if (!m_process) error = SDL_GetError();
    SDL_DestroyProperties(props);
    m_began = SDL_GetTicks();
    return m_process != nullptr;
}

// Its output doesn't block. It has to be read, or a program that prints a lot waits for ever
void VoiceRun::read() {
    SDL_IOStream* out = SDL_GetProcessOutput(m_process);
    if (!out) return;
    char bytes[1024];
    for (int n = 0; n < 64; ++n) {
        const size_t got = SDL_ReadIO(out, bytes, sizeof(bytes));
        if (!got) break;
        m_output.append(bytes, got);
    }
    if (m_output.size() > 4096) m_output.erase(0, m_output.size() - 4096);
}

VoiceRun::State VoiceRun::poll() {
    if (!m_process) return State::Failed;
    read();
    if (SDL_WaitProcess(m_process, false, &m_exit)) {
        read();
        end(false);
        return m_exit == 0 ? State::Done : State::Failed;
    }
    if (static_cast<double>(SDL_GetTicks() - m_began) < kSeconds * 1000.0) return State::Running;
    end(true);
    return State::TimedOut;
}

void VoiceRun::end(bool kill) {
    if (!m_process) return;
    if (kill) {
        SDL_KillProcess(m_process, true);
        SDL_WaitProcess(m_process, true, nullptr);
    }
    SDL_DestroyProcess(m_process);
    m_process = nullptr;
}

} // namespace mkaudio::tool
