#pragma once

// Background jobs of the suite: other programs run without a window, with their progress, their output, a way to stop them,
// a queue behind the running one and a list of the last finished ones. No window and no SDL (library mkkit_jobs); the line
// that shows a running job is jobLine in Status.h.
//
// A program that knows it runs as a job (ours, and scripts/install.ps1 of the Manager) speaks through two things:
//   MKJOB progress <done> <total> <per mille> <what>   a line of its output: bytes so far, all bytes (0: not known), how far
//                                                      it is (-1: not known) and what it is doing. Not part of the output
//   MKJOB commit                                       from here on it can't be stopped any more (it swaps files in place)
//   MKKIT_JOB=<file>                                   in its environment: it should stop at the next safe point once the file exists
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace mkkit {

struct JobProgress {
    std::uint64_t done = 0, total = 0; // bytes; total 0: not known
    float fraction = -1.0f;            // 0..1 when the program says it another way than in bytes; below 0: not known
    std::string what;                  // "Downloading", in English for tr()
    // 0..1, below 0 when nobody knows
    float ratio() const {
        const float r = total > 0 ? static_cast<float>(static_cast<double>(done) / static_cast<double>(total)) : fraction;
        return r > 1.0f ? 1.0f : r;
    }
    bool known() const { return done > 0 || total > 0 || fraction >= 0.0f; }
};

// "34 KB", "210 MB", "1.4 GB"
inline std::string bytesText(std::uint64_t bytes) {
    constexpr double kKb = 1024.0, kMb = kKb * 1024.0, kGb = kMb * 1024.0;
    const double b = static_cast<double>(bytes);
    char text[32];
    if (b >= kGb) std::snprintf(text, sizeof text, "%.1f GB", b / kGb);
    else if (b >= kMb * 10.0) std::snprintf(text, sizeof text, "%.0f MB", b / kMb);
    else if (b >= kMb) std::snprintf(text, sizeof text, "%.1f MB", b / kMb);
    else std::snprintf(text, sizeof text, "%.0f KB", b / kKb);
    return text;
}
// "210 MB / 500 MB  42%", without the parts that aren't known
inline std::string progressText(const JobProgress& p) {
    std::string out;
    if (p.done > 0 || p.total > 0) out = bytesText(p.done);
    if (p.total > 0) out += " / " + bytesText(p.total);
    if (const float ratio = p.ratio(); ratio >= 0.0f) out += (out.empty() ? "" : "  ") + std::to_string(static_cast<int>(ratio * 100.0f)) + "%";
    return out;
}

enum class StopMode {
    None, // runs to its end: stopping it halfway would leave something broken
    Ask,  // it watches MKKIT_JOB and stops by itself where that is safe
    Kill, // it and everything it started are ended
};

struct RunOptions {
    StopMode stop = StopMode::None;
    unsigned timeoutSeconds = 0;                                      // with StopMode::Kill: ended when it takes longer; 0: no limit
    std::function<bool()> stopRequested;                              // asked about 20 times a second
    std::function<void(const JobProgress&)> progress;
    std::function<bool(const std::string& line, JobProgress&)> readProgress; // a program that shows progress its own way (git): true when the line was one
    std::function<void()> commit;                                     // it said MKJOB commit
    std::vector<std::pair<std::string, std::string>> environment;     // set for the program on top of this process's own
};
struct RunResult {
    int exitCode = -1;    // -1 when it couldn't be started: output says why
    bool stopped = false; // it ended because it was asked to
    bool timedOut = false; // it was ended because it ran past timeoutSeconds
    std::string output;   // stdout and stderr; of a line rewritten with CR only its last state
};
// Runs a program to its end on this thread, without a console window and with no input
RunResult runProgram(const std::vector<std::string>& args, const RunOptions& options = {});

// For the program that runs as a job
bool insideJob();
bool jobStopRequested();
void reportProgress(const JobProgress& progress); // prints the MKJOB line; nothing outside a job
void reportCommit();

struct JobSpec {
    std::string label;             // what the user sees
    std::vector<std::string> args;
    StopMode stop = StopMode::None;
    unsigned timeoutSeconds = 0;   // with StopMode::Kill: ended when it takes longer; 0: no limit
    std::string key;               // the app's own name for what this does ("engine 0.9.4"), to find it and to start it again
    std::string after;             // key of a job this one needs: dropped from the queue when that one doesn't succeed
    bool quiet = false;            // the app's own errand: not in the list of finished jobs
    std::function<bool(const std::string& line, JobProgress&)> readProgress;
};

enum class JobOutcome { Done, Failed, Stopped };
struct JobRecord {
    std::string label, key;
    std::string output;    // its last 64 KB
    JobOutcome outcome = JobOutcome::Done;
    int exitCode = 0;
    long long finished = 0; // unix seconds
    double seconds = 0.0;
};

// One job at a time, the others wait their turn. Everything is called from one thread (the UI's)
class Jobs {
public:
    static constexpr std::size_t kMostRecords = 20, kMostOutput = 64 * 1024;

    Jobs() = default;
    ~Jobs(); // lets the running job finish (call stop() before to end it instead); the waiting ones are dropped
    Jobs(const Jobs&) = delete;
    Jobs& operator=(const Jobs&) = delete;

    bool start(JobSpec spec);   // false while another one runs
    void enqueue(JobSpec spec); // now, or when the ones before it are done; the same key twice is one job
    // Once per finished job; the app then looks at label() .. output() and calls startNext()
    bool takeFinished();
    bool startNext();

    bool running() const { return m_active; } // until takeFinished
    void stop();
    bool canStop() const { return m_active && m_spec.stop != StopMode::None && !m_stop.load() && !m_committed.load() && !m_finished.load(); }
    bool stopping() const { return m_active && m_stop.load() && !m_committed.load(); }
    JobProgress progress() const;
    double seconds() const;

    // The running job, or the one takeFinished gave
    const std::string& label() const { return m_spec.label; }
    const std::string& key() const { return m_spec.key; }
    bool quiet() const { return m_spec.quiet; }
    int exitCode() const { return m_result.exitCode; }          // when it is finished, like the next two
    const std::string& output() const { return m_result.output; }
    bool stopped() const { return m_result.stopped; }
    bool timedOut() const { return m_result.timedOut; }
    unsigned timeoutSeconds() const { return m_spec.timeoutSeconds; }

    const std::vector<JobSpec>& waiting() const { return m_waiting; }
    bool isWaiting(const std::string& key) const;
    void removeWaiting(const std::string& key);
    void clearWaiting() { m_waiting.clear(); }

    // Newest first
    const std::vector<JobRecord>& history() const { return m_history; }
    void clearHistory();
    // Keeps the list in this file from now on. Names and passwords inside addresses (https://name:token@host) are not written
    void keepHistory(const std::string& file);

    std::function<void()> wake; // called on the job's thread when it ends (an idle window redraws)

private:
    void run();
    JobSpec m_spec;
    RunResult m_result;
    std::thread m_thread;
    bool m_active = false;
    std::atomic<bool> m_finished{false}, m_stop{false}, m_committed{false};
    mutable std::mutex m_mutex; // m_progress
    JobProgress m_progress;
    double m_started = 0.0, m_seconds = 0.0;
    std::vector<JobSpec> m_waiting;
    std::vector<JobRecord> m_history;
    std::string m_historyFile;
};

// The file keepHistory writes
std::string formatJobRecords(const std::vector<JobRecord>& records);
std::vector<JobRecord> parseJobRecords(const std::string& text); // up to the first thing it can't read
std::string withoutCredentials(std::string text);

} // namespace mkkit
