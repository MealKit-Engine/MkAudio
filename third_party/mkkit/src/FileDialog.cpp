#include "mkkit/FileDialog.h"

#include <mkcontract/Files.h>

#include <SDL3/SDL.h>

#include <cstring>
#include <filesystem>
#include <mutex>
#include <utility>

namespace mkkit {

struct FileDialog::Answer {
    std::mutex mutex;
    bool open = false, done = false;
    std::vector<std::string> files;
    std::string problem;
    // SDL reads these until it answers
    std::vector<FileFilter> texts;
    std::vector<SDL_DialogFileFilter> filters;
    std::string start;
};

FileDialog::FileDialog() : m(std::make_shared<Answer>()) {}

void FileDialog::ask(int type, SDL_Window* window, const std::vector<FileFilter>& filters, const std::string& start, bool many) {
    if (isOpen()) return;
    m = std::make_shared<Answer>();
    m->open = true;
    m->texts = filters;
    for (const FileFilter& f : m->texts) m->filters.push_back({f.name.c_str(), f.patterns.c_str()});
    m->start = start;
    auto* keep = new std::shared_ptr<Answer>(m);
    const SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_WINDOW_POINTER, window);
    if (!m->filters.empty()) {
        SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_FILTERS_POINTER, m->filters.data());
        SDL_SetNumberProperty(props, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER, static_cast<Sint64>(m->filters.size()));
    }
    if (!m->start.empty()) SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_LOCATION_STRING, m->start.c_str());
    SDL_SetBooleanProperty(props, SDL_PROP_FILE_DIALOG_MANY_BOOLEAN, many);
    SDL_ShowFileDialogWithProperties(
        static_cast<SDL_FileDialogType>(type),
        [](void* user, const char* const* list, int) {
            const std::unique_ptr<std::shared_ptr<Answer>> answer(static_cast<std::shared_ptr<Answer>*>(user));
            Answer& a = **answer;
            std::lock_guard<std::mutex> lock(a.mutex);
            if (!list) a.problem = SDL_GetError();
            for (; list && *list; ++list) a.files.emplace_back(*list);
            a.open = false;
            a.done = true;
        },
        keep, props);
    SDL_DestroyProperties(props);
}

void FileDialog::openFiles(SDL_Window* window, const std::vector<FileFilter>& filters, bool many, const std::string& start) {
    m_extension.clear();
    ask(SDL_FILEDIALOG_OPENFILE, window, filters, start.empty() ? m_last : start, many);
}

void FileDialog::openFolder(SDL_Window* window, const std::string& start) {
    m_extension.clear();
    ask(SDL_FILEDIALOG_OPENFOLDER, window, {}, start.empty() ? m_last : start, false);
}

void FileDialog::saveFile(SDL_Window* window, const std::vector<FileFilter>& filters, const std::string& name) {
    m_extension = filters.empty() ? std::string() : filters.front().patterns.substr(0, filters.front().patterns.find(';'));
    if (m_extension == "*") m_extension.clear();
    ask(SDL_FILEDIALOG_SAVEFILE, window, filters, m_last.empty() || mkcontract::pathOf(name).is_absolute() ? name : mkcontract::joinPath(m_last, name), false);
}

bool FileDialog::isOpen() const {
    std::lock_guard<std::mutex> lock(m->mutex);
    return m->open;
}

bool FileDialog::take(std::vector<std::string>& files) {
    std::lock_guard<std::mutex> lock(m->mutex);
    if (!m->done || m->files.empty()) return false;
    m->done = false;
    files = std::move(m->files);
    m->files.clear();
    if (!m_extension.empty() && mkcontract::pathOf(files.front()).extension().empty()) files.front() += "." + m_extension;
    m_last = mkcontract::utf8Of(mkcontract::pathOf(files.front()).parent_path());
    return true;
}

bool FileDialog::take(std::string& file) {
    std::vector<std::string> files;
    if (!take(files)) return false;
    file = files.front();
    return true;
}

std::string FileDialog::takeProblem() {
    std::lock_guard<std::mutex> lock(m->mutex);
    return std::exchange(m->problem, {});
}

bool sdlDecodePicture(const std::string& file, Pixels& out) {
    SDL_Surface* read = SDL_LoadSurface(file.c_str()); // PNG and BMP
    if (!read) return false;
    SDL_Surface* rgba = SDL_ConvertSurface(read, SDL_PIXELFORMAT_RGBA32);
    SDL_DestroySurface(read);
    if (!rgba) return false;
    out.width = rgba->w, out.height = rgba->h;
    const std::size_t line = static_cast<std::size_t>(rgba->w) * 4;
    out.rgba.resize(line * static_cast<std::size_t>(rgba->h));
    for (int y = 0; y < rgba->h; ++y)
        std::memcpy(&out.rgba[line * static_cast<std::size_t>(y)], static_cast<const unsigned char*>(rgba->pixels) + static_cast<std::ptrdiff_t>(y) * rgba->pitch, line);
    SDL_DestroySurface(rgba);
    return true;
}

} // namespace mkkit
