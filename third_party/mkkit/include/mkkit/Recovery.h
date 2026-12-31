#pragma once

// Unsaved work that survives a crash (engine docs/TOOL_DESIGN.md section 4 "Unsaved work"). While documents have unsaved changes,
// their text is kept in the user's folder every few seconds, never in the project. A clean end removes it; what a crash or a power
// cut left behind is offered at the next start with that project (Dialogs.h recoveryDialog). No Dear ImGui.
//   <user folder of the app>/recovery/<project>/<session>/   lock, index.txt, <n>.txt
// Each window has a session folder whose lock it holds. The system frees the lock when the program dies, so a second window with
// the same project is never taken for a crash.
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace mkkit {

struct RecoveryFile {
    std::string path; // under the project folder, with /: "assets/effects/hit.fx"
    std::string text; // the whole document as the app would open it
    bool changed = false; // found(): the file on disk isn't the one these edits were made on any more
};

class Recovery {
public:
    static constexpr double kSeconds = 10.0; // between two looks at the unsaved documents

    Recovery() = default;
    ~Recovery(); // leaves the files: only close() is a clean end
    Recovery(const Recovery&) = delete;
    Recovery& operator=(const Recovery&) = delete;

    // After a project was opened. userDir: the app's folder (CommonArgs::userDir); empty: nothing is kept or found.
    // MEALKIT_RECOVERY_DIR replaces it (tests, also with --frames)
    void open(const std::string& userDir, const std::string& project);
    // The end of the project's session with the user's word on every unsaved change (saved or dropped)
    void close();

    // What a session that ended without close() left, the newest one; empty when there is nothing (or it was answered)
    const std::vector<RecoveryFile>& found() const { return m_found; }
    const std::string& foundTime() const { return m_foundTime; } // "2026-12-26 21:40", local time
    // The answer: the app has them as unsaved edits now (they stay on disk until those are saved) / delete them / ask at the next start
    std::vector<RecoveryFile> take();
    void drop();
    void later();

    // Every frame. now: seconds; unsaved: the documents with unsaved changes, asked for every kSeconds. false once when writing fails
    bool update(double now, const std::function<std::vector<RecoveryFile>()>& unsaved);
    // The same at once, whatever the clock says: before a program has to end, such as after a lost graphics device.
    // False when nothing can be kept (no project open) or writing fails
    bool saveNow(const std::function<std::vector<RecoveryFile>()>& unsaved);

private:
    struct Lock {
        std::string dir;
        std::intptr_t handle = -1;
        bool take(const std::string& directory);
        void release();
    };
    bool keep(const std::vector<RecoveryFile>& files); // writes them unless they are the ones written
    bool write(const std::vector<RecoveryFile>& files);

    std::string m_root, m_project; // <recovery>/<project key>
    Lock m_session, m_old;         // this window's folder (made when there is something to keep), the one found() is from
    std::vector<RecoveryFile> m_found, m_written;
    std::string m_foundTime;
    unsigned m_next = 0;           // number of the next text file
    double m_at = 0.0;
    bool m_failed = false;
};

} // namespace mkkit
