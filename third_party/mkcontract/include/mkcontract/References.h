#pragma once

#include <string>
#include <string_view>
#include <vector>

// Where a project names its assets, and renaming one everywhere at once (docs/CONTRACT.md "Asset references"). Assets are named by their path
// under assets ("models/tree.glb"), a source module's as "modules/<module>/ui/x.ui"; some kinds also by a short name ("effect spark").
//   <tool> --uses <asset> --project <folder>
//   <tool> --rename-asset <asset> --to <new path> --project <folder> [--dry-run] [--anyway]
//   <tool> --undo-rename --project <folder> [--dry-run]
// An asset may be a folder. Nothing here needs the engine or the game's code.
namespace mkcontract {

struct AssetUse {
    enum class Kind {
        Path,    // its path
        Name,    // its short name, where only this kind of asset can be meant
        Comment, // its path in a comment or a document: changed too, but nothing depends on it
        Maybe,   // the same word where it can mean something else: never changed
    } kind = Kind::Path;
    std::string file;   // from the project folder: "assets/scenes/arena.scene", "view/Hud.cpp"
    int line = 0;       // 0: not a text file
    std::string text;   // the line
    std::string asset;  // which asset is meant ("models/tree.glb")
    std::string byHand; // why a rename doesn't change this place. Empty: it does
};

// Every place in the project that names the asset, or an asset of the folder, by file and line
std::vector<AssetUse> assetUses(const std::string& project, const std::string& asset);
// The project's assets that this asset names ("models/tree.glb"), sorted
std::vector<std::string> assetsNamedBy(const std::string& project, const std::string& asset);

struct AssetRename {
    struct Move {
        std::string from, to; // from the project folder
    };
    struct Change {
        std::string file; // where it is before the rename, from the project folder
        std::string before, after;
        int places = 0;
    };
    std::string project, from, to;  // from and to: assets, or folders of them
    std::string error;              // why it can't be done
    std::vector<Move> moves;        // more than one: a folder, a voice in every language, what belongs to a screen or a material graph
    std::vector<Change> changes;
    std::vector<AssetUse> uses;     // of everything that moves

    int places() const;
    // Uses that would lead nowhere afterwards, because a rename can't change them
    std::vector<AssetUse> left() const;
};

// Reads the project and says what the rename would do. Writes nothing
AssetRename planRename(const std::string& project, const std::string& from, const std::string& to);
// Does it, all or nothing, and keeps what undoRename needs in <project>/build/undo-rename/ (the last 20). Uses that are left() stop it unless anyway.
// "" or why not: also when a file was changed since the plan was made
std::string applyRename(const AssetRename& plan, bool anyway = false);
// Takes the newest rename back, as long as what it wrote is still there. done: what it was (from and to as renamed then)
std::string undoRename(const std::string& project, AssetRename* done = nullptr, bool dryRun = false);

// The command lines above. -1: argv has none of them. Prints "USES ok|FAIL", "RENAME ok|preview|FAIL" or "UNDO ok|preview|FAIL" and the places,
// and gives the exit code
int runReferences(int argc, char** argv);

} // namespace mkcontract
