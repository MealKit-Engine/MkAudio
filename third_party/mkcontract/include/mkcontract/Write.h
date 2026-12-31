#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

// One text file of a project changed from the command line of the tool it belongs to (docs/CONTRACT.md "Writing asset files"). Under assets, or
// under the folder the tool's files are in (WriteRules::folder):
//   <tool> --write <file under assets> --from <text file> --project <folder> [--base <text file>] [--dry-run]
//   <tool> --undo-write <file under assets> --project <folder> [--dry-run]
// The new text is checked by the tool first, and an error it brings in keeps the file as it is. What was written can be taken back, newest first.
// The same check over what is there already, writing nothing (docs/CONTRACT.md "Checking files"):
//   <tool> --check-files --project <folder>              every file of the tool's kinds, also those of the project's source modules
//   <tool> --check-file <file> ... --project <folder>    only these, named like the files of --write
namespace mkcontract {

struct Finding {
    bool error = false; // false: a warning, which stops nothing
    int line = 0;       // 0: not about one line
    std::string text;
};

struct WriteJob {
    std::string project; // folder with mealkit.project
    std::string file;    // "scenes/arena.scene", under WriteRules::folder
    std::string from;    // file with the whole new text
    std::string base;    // file with the text the change was made from; empty: whatever is there now. Another text in the project fails
    bool dryRun = false;
    bool undo = false;
    bool check = false;              // --check-files: all of them
    std::vector<std::string> only;   // --check-file

    // Takes --write, --undo-write, --from, --base, --dry-run, --check-files and --check-file and moves i past their values. --project is the tool's own
    bool take(int& i, int argc, char** argv);
    bool asked() const { return !file.empty() || check || !only.empty(); }
};

struct WriteRules {
    std::vector<std::string> extensions; // what this tool writes: ".scene"
    // What is wrong with a text of job.file (\n line ends, no BOM). Called for the text that is there and for the new one: what both have
    // doesn't stop the change
    std::function<std::vector<Finding>(const std::string& text)> check;
    std::string folder = "assets"; // of the project: where the files are ("tests" for MkQA)
};

// Does the job, prints "WRITE ok|preview|same|FAIL <file>...", the findings and the difference, and gives the exit code.
// Checking files prints "CHECK ok|FAIL <file from the project folder>" and the findings of each, and "CHECKED <n> file(s), <n> error(s), <n> warning(s)".
// job.file is then the file whose text rules.check gets, one after the other: a check that needs the name reads it there
int runWrite(WriteJob& job, const WriteRules& rules);

// The lines runWrite prints for checked files, read back (what a program that ran a tool with --check-files gets)
struct CheckedFile {
    std::string file; // from the project folder: "assets/ui/menu.ui"
    std::vector<Finding> findings;
    bool failed() const;
};
// done: the last line was there, so the tool came to its end
std::vector<CheckedFile> parseChecked(std::string_view output, bool* done = nullptr);
// As runWrite prints one
std::string checkedText(const CheckedFile& file);
bool validUtf8(std::string_view text); // without a zero byte

// The lines that differ, as a unified diff without file names ("" when they are equal)
std::string lineDiff(std::string_view before, std::string_view after, int context = 2);

} // namespace mkcontract
