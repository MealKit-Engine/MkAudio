#include "MixerImpl.h"

#if defined(_WIN32) && defined(MA_WIN32_DESKTOP) && !defined(MA_NO_WIN32_FILEIO)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace mkaudio {

// miniaudio lets nobody write a file it reads. A stream keeps its file open as long as it plays, so no program could save a sound that is heard
void shareFile(ma_vfs_file& file) {
    const HANDLE shared = ReOpenFile(static_cast<HANDLE>(file), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0);
    if (shared == INVALID_HANDLE_VALUE) return; // stays as it was opened
    CloseHandle(static_cast<HANDLE>(file));
    file = shared;
}

} // namespace mkaudio
#else
namespace mkaudio {
void shareFile(ma_vfs_file&) {} // others can write it anyway
} // namespace mkaudio
#endif
