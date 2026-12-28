#pragma once

// "Used in" and "Rename or move" of an asset, the same window in every app (mkcontract/References.h): where the project names it, and a new
// path that is written in all these places at once. Needs mkcontract 0.19.0; without it a host's kit has no AssetRename.
#include <mkcontract/References.h>

#include <string>

namespace mkkit {

class AssetRename {
public:
    // asset: its path under assets ("models/tree.glb"), or a folder
    void openUses(const std::string& project, const std::string& asset);
    void openRename(const std::string& project, const std::string& asset);
    bool isOpen() const { return m_open; }
    // The two items of an asset's context menu, which open the window
    void menuItems(const std::string& project, const std::string& asset, bool iconFont);

    struct Result {
        enum class Kind {
            None,
            Renamed, // done says what moved and which files were written: read the open ones again
            Open,    // a use was double-clicked: use says which (openFile in Launch.h, for files the app doesn't show itself)
        } kind = Kind::None;
        mkcontract::AssetRename done;
        mkcontract::AssetUse use;
    };
    // Every frame. unsaved: the app has unsaved work, which a rename on disk would go past, so it has to be saved first.
    // canRename false: only the list, for a time in which files stay as they are (a game is playing)
    Result draw(bool unsaved, bool iconFont, bool canRename = true);

    // Takes the newest rename of the project back. notice: that it did, or why not. done as in Result, from and to swapped: what happened now
    static bool undo(const std::string& project, mkcontract::AssetRename& done, std::string& notice);
    // "Renamed a to b. Places changed: 5", for a notice
    static std::string sentence(const mkcontract::AssetRename& done);

private:
    void open(const std::string& project, const std::string& asset, bool rename);
    void look(); // reads the project
    bool m_open = false, m_rename = false, m_focus = false, m_anyway = false;
    double m_changed = -1.0; // when the path was typed last; < 0: m_plan is about it
    char m_to[512] = {};
    std::string m_project, m_asset, m_error;
    std::vector<mkcontract::AssetUse> m_uses;
    mkcontract::AssetRename m_plan;
};

} // namespace mkkit
