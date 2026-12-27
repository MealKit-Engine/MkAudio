#include "mkkit/Jobs.h"

#include <mkcontract/Files.h>

#include <algorithm>
#include <chrono>
#include <sstream>

namespace mkkit {
namespace {

constexpr const char* kHeader = "@format jobs 1\n";

double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

const char* outcomeName(JobOutcome o) { return o == JobOutcome::Done ? "done" : o == JobOutcome::Stopped ? "stopped" : "failed"; }

// The end of a long output, from the start of a line
std::string tail(const std::string& text, std::size_t most) {
    if (text.size() <= most) return text;
    const std::size_t from = text.size() - most;
    const std::size_t line = text.find('\n', from);
    if (line != std::string::npos && line + 1 < text.size()) return text.substr(line + 1);
    std::size_t at = from; // one huge line: at least not in the middle of a character
    while (at < text.size() && (static_cast<unsigned char>(text[at]) & 0xC0) == 0x80) ++at;
    return text.substr(at);
}

std::string oneLine(std::string text) {
    for (char& c : text)
        if (c == '\n' || c == '\r') c = ' ';
    return text;
}

} // namespace

std::string withoutCredentials(std::string text) {
    for (std::size_t at = 0; (at = text.find("://", at)) != std::string::npos;) {
        at += 3;
        const std::size_t end = text.find_first_of("/ \t\r\n\"'<>", at);
        const std::size_t sign = text.rfind('@', end == std::string::npos ? std::string::npos : end);
        if (sign != std::string::npos && sign >= at) text.erase(at, sign - at + 1);
    }
    return text;
}

std::string formatJobRecords(const std::vector<JobRecord>& records) {
    std::string out = kHeader;
    for (const JobRecord& r : records) {
        const std::string output = withoutCredentials(tail(r.output, Jobs::kMostOutput));
        out += std::string("job ") + outcomeName(r.outcome) + " " + std::to_string(r.exitCode) + " " + std::to_string(r.finished) + " " +
               std::to_string(static_cast<long long>(r.seconds)) + " " + std::to_string(output.size()) + "\n";
        const std::string key = oneLine(r.key);
        // A key with a password in it could only start the job again wrongly without it
        out += "label " + withoutCredentials(oneLine(r.label)) + "\nkey " + (withoutCredentials(key) == key ? key : std::string()) + "\n" + output + "\n";
    }
    return out;
}

std::vector<JobRecord> parseJobRecords(const std::string& text) {
    std::vector<JobRecord> out;
    std::size_t at = std::string(kHeader).size();
    if (text.compare(0, at, kHeader) != 0) return out;
    const auto line = [&](const char* word, std::string& rest) {
        const std::size_t end = text.find('\n', at), skip = std::char_traits<char>::length(word);
        if (end == std::string::npos || text.compare(at, skip, word) != 0 || at + skip > end) return false;
        rest = text.substr(at + skip, end - at - skip);
        at = end + 1;
        return true;
    };
    while (out.size() < Jobs::kMostRecords) {
        JobRecord r;
        std::string head, outcome;
        std::size_t size = 0;
        if (!line("job ", head)) break;
        std::istringstream in(head);
        if (!(in >> outcome >> r.exitCode >> r.finished >> r.seconds >> size)) break;
        if (!line("label ", r.label) || !line("key ", r.key) || size > text.size() - at) break;
        r.outcome = outcome == "done" ? JobOutcome::Done : outcome == "stopped" ? JobOutcome::Stopped : JobOutcome::Failed;
        r.output = text.substr(at, size);
        at += size;
        if (at < text.size()) ++at; // the line end after it
        out.push_back(std::move(r));
    }
    return out;
}

Jobs::~Jobs() {
    if (m_thread.joinable()) m_thread.join();
}

bool Jobs::start(JobSpec spec) {
    if (m_active) return false;
    if (m_thread.joinable()) m_thread.join();
    m_spec = std::move(spec);
    m_result = {};
    m_progress = {};
    m_started = now();
    m_finished = false;
    m_stop = false;
    m_committed = false;
    m_active = true;
    m_thread = std::thread([this] { run(); });
    return true;
}

void Jobs::run() {
    RunOptions options;
    options.stop = m_spec.stop;
    options.timeoutSeconds = m_spec.timeoutSeconds;
    options.stopRequested = [this] { return m_stop.load(); };
    options.commit = [this] { m_committed = true; };
    options.readProgress = m_spec.readProgress;
    options.progress = [this](const JobProgress& p) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_progress = p;
    };
    m_result = runProgram(m_spec.args, options);
    m_finished = true;
    if (wake) wake();
}

void Jobs::enqueue(JobSpec spec) {
    if (!spec.key.empty() && ((m_active && !m_finished && m_spec.key == spec.key) || isWaiting(spec.key))) return;
    if (!m_active && m_waiting.empty()) start(std::move(spec));
    else m_waiting.push_back(std::move(spec));
}

bool Jobs::takeFinished() {
    if (!m_active || !m_finished.load()) return false;
    if (m_thread.joinable()) m_thread.join();
    m_active = false;
    m_seconds = now() - m_started;
    const bool ok = m_result.exitCode == 0;
    if (!ok && !m_spec.key.empty()) std::erase_if(m_waiting, [&](const JobSpec& w) { return w.after == m_spec.key; });
    if (!m_spec.quiet) {
        JobRecord r;
        r.label = m_spec.label;
        r.key = m_spec.key;
        r.output = tail(m_result.output, kMostOutput);
        r.outcome = ok ? JobOutcome::Done : m_result.stopped ? JobOutcome::Stopped : JobOutcome::Failed;
        r.exitCode = m_result.exitCode;
        r.finished = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        r.seconds = m_seconds;
        m_history.insert(m_history.begin(), std::move(r));
        if (m_history.size() > kMostRecords) m_history.resize(kMostRecords);
        if (!m_historyFile.empty()) mkcontract::writeFile(m_historyFile, formatJobRecords(m_history));
    }
    return true;
}

bool Jobs::startNext() {
    if (m_active || m_waiting.empty()) return false;
    JobSpec next = std::move(m_waiting.front());
    m_waiting.erase(m_waiting.begin());
    return start(std::move(next));
}

void Jobs::stop() {
    if (canStop()) m_stop = true;
}

JobProgress Jobs::progress() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_progress;
}

double Jobs::seconds() const { return m_active ? now() - m_started : m_seconds; }

bool Jobs::isWaiting(const std::string& key) const {
    return std::any_of(m_waiting.begin(), m_waiting.end(), [&](const JobSpec& w) { return w.key == key; });
}

void Jobs::removeWaiting(const std::string& key) {
    std::erase_if(m_waiting, [&](const JobSpec& w) { return w.key == key || w.after == key; });
}

void Jobs::clearHistory() {
    m_history.clear();
    if (!m_historyFile.empty()) mkcontract::writeFile(m_historyFile, formatJobRecords(m_history));
}

void Jobs::keepHistory(const std::string& file) {
    m_historyFile = file;
    std::string text;
    if (mkcontract::readFile(file, text)) m_history = parseJobRecords(text);
}

} // namespace mkkit
