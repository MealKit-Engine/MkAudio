#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

// One text file of a project's assets changed from the command line of the tool it belongs to (docs/CONTRACT.md "Writing asset files"):
//   <tool> --write <file under assets> --from <text file> --project <folder> [--base <text file>] [--dry-run]
//   <tool> --undo-write <file under assets> --project <folder> [--dry-run]
// The new text is checked by the tool first, and an error it brings in keeps the file as it is. What was written can be taken back, newest first.
namespace mkcontract {

struct Finding {
    bool error = false; // false: a warning, which stops nothing
    int line = 0;       // 0: not about one line
    std::string text;
};

struct WriteJob {
    std::string project; // folder with mealkit.project
    std::string file;    // "scenes/arena.scene", under assets
    std::string from;    // file with the whole new text
    std::string base;    // file with the text the change was made from; empty: whatever is there now. Another text in the project fails
    bool dryRun = false;
    bool undo = false;

    // Takes --write, --undo-write, --from, --base and --dry-run and moves i past their values. --project is the tool's own
    bool take(int& i, int argc, char** argv);
    bool asked() const { return !file.empty(); }
};

struct WriteRules {
    std::vector<std::string> extensions; // what this tool writes: ".scene"
    // What is wrong with a text of job.file (\n line ends, no BOM). Called for the text that is there and for the new one: what both have
    // doesn't stop the change
    std::function<std::vector<Finding>(const std::string& text)> check;
};

// Does the job, prints "WRITE ok|preview|same|FAIL <file>...", the findings and the difference, and gives the exit code
int runWrite(const WriteJob& job, const WriteRules& rules);

// The lines that differ, as a unified diff without file names ("" when they are equal)
std::string lineDiff(std::string_view before, std::string_view after, int context = 2);

} // namespace mkcontract
