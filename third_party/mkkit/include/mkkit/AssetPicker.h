#pragma once

// Picking a file of the project's assets folder (engine docs/TOOL_DESIGN.md section 3.2 "Asset picker"): folders, a search, pictures of the
// files or a table of them. One AssetPicker is a docked panel (draw), a popup beside a field (assetField) or both. An asset is named by its
// path under assets ("textures/fire/smoke.png"), as everywhere in the contract.
#include "Table.h"
#include "Thumbnails.h"

#include <imgui.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <future>
#include <string>
#include <vector>

namespace mkkit {

// The payload of a dragged asset: its path under assets, without a zero at the end
inline constexpr const char* kAssetPayload = "MKKIT_ASSET";

struct AssetFile {
    std::string path;       // "textures/fire/smoke.png"
    std::uint64_t bytes = 0;
    long long time = 0;     // last write, seconds; only to compare
    std::string name() const { return path.substr(path.rfind('/') + 1); }
};
// The files under <project>/assets with one of the extensions (".png", lower case; empty: all), by path. Names that start with a dot and
// links to folders are left out
std::vector<AssetFile> assetFiles(const std::string& project, const std::vector<std::string>& extensions);
bool hasExtension(const std::string& path, const std::vector<std::string>& extensions); // without case; true for an empty list
const char* assetGlyph(const std::string& path); // the icon font's glyph for this kind of file

class AssetPicker {
public:
    // What the picker shows. The host may change them at any time
    std::string project;                 // the folder with mealkit.project
    std::vector<std::string> extensions; // {".png", ".jpg"}; empty: every file
    bool iconFont = true;
    // The picture of a file, by its full path; an ImTextureRef from an ImTextureID is fine. An empty one: not yet, or none, and the glyph of its
    // kind is drawn. size: the picture's, to keep its shape. Thumbnails::get fits
    std::function<ImTextureRef(const std::string& file, ImVec2& size)> thumbnail;
    std::function<void(const AssetFile&)> menu; // more items of a file's context menu
    std::function<std::string(const AssetFile&)> note; // text for the second line of a tile and the tooltip ("512 x 512")

    struct Result {
        const AssetFile* clicked = nullptr; // valid until the next draw
        const AssetFile* opened = nullptr;  // double click or Enter
    };
    // Fills the current window. Files are read on another thread and followed while it is drawn
    Result draw();
    // Between OpenPopup(id) and its end: true when a file was picked, then `picked` is its path and the popup closed
    bool popup(const char* id, std::string& picked);

    std::string selected;                // path; the host may set it
    void show(const std::string& path);  // selects it, opens its folder and scrolls there
    void refresh();                      // looks at the folder now (a file was just written)
    void focusSearch() { m_focusSearch = true; }
    const std::vector<AssetFile>& files() const { return m_files; } // what was read last, without the search
    bool reading() const { return m_reading.valid(); }

private:
    void follow();
    void arrange();
    void tiles(Result& result);
    void rows(Result& result);
    void item(const AssetFile& file, Result& result, bool pressed);
    std::vector<AssetFile> m_files;
    std::vector<int> m_shown;            // indexes into m_files after the folder and the search
    std::vector<TreeRow> m_folders;
    BigTree m_tree;
    BigTable m_table;
    std::future<std::vector<AssetFile>> m_reading;
    std::string m_readKey, m_shownKey;
    std::chrono::steady_clock::time_point m_started{}, m_next{};
    char m_search[128] = {};
    bool m_list = false, m_focusSearch = false, m_scroll = false;
    float m_tile = 96.0f; // at 100%
};

// A field for an asset path: the text, and a button that opens the picker. Accepts a dragged asset. True when the value changed
bool assetField(const char* id, std::string& value, AssetPicker& picker);
// After an item: takes a dropped asset with one of the extensions
bool acceptAsset(std::string& path, const std::vector<std::string>& extensions = {});

} // namespace mkkit
