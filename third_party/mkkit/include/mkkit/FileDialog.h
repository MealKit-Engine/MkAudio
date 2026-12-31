#pragma once

// The system's file dialogs. SDL answers from another thread and long after the call; a FileDialog keeps the answer until the app asks for it.
//   m_import.openFiles(window, {{"PNG, JPG", "png;jpg"}}, true);           a button
//   if (std::vector<std::string> files; m_import.take(files)) ...           every frame
#include "Thumbnails.h"

#include <memory>
#include <string>
#include <vector>

struct SDL_Window;

namespace mkkit {

struct FileFilter {
    std::string name;     // translated
    std::string patterns; // "png;jpg", "*" for everything
};

class FileDialog {
public:
    // While one is open another one isn't opened (isOpen)
    FileDialog();

    // start: the folder it opens in; empty: where this dialog was answered last, else the system's choice
    void openFiles(SDL_Window* window, const std::vector<FileFilter>& filters, bool many = false, const std::string& start = {});
    void openFolder(SDL_Window* window, const std::string& start = {});
    // name: what the field shows first, or a full path. An answer without an extension gets the first pattern's
    void saveFile(SDL_Window* window, const std::vector<FileFilter>& filters, const std::string& name = {});

    bool isOpen() const;  // asked and not answered yet: disable the button
    // True once after an answer with at least one file or folder; a canceled dialog gives nothing
    bool take(std::vector<std::string>& files);
    bool take(std::string& file); // the first
    std::string takeProblem();    // why no dialog could open (a Linux desktop without a portal and zenity), once; empty: none

private:
    struct Answer;
    void ask(int type, SDL_Window* window, const std::vector<FileFilter>& filters, const std::string& start, bool many);
    std::shared_ptr<Answer> m; // the dialog may outlive this object
    std::string m_last, m_extension;
};

// For Thumbnails::decode in a program without a picture library: PNG and BMP
bool sdlDecodePicture(const std::string& file, Pixels& out);

} // namespace mkkit
