#include "mkkit/AssetPicker.h"

#include "mkkit/AssetDrag.h"
#include "mkkit/Controls.h"
#include "mkkit/Fonts.h"
#include "mkkit/FuzzyMatch.h"
#include "mkkit/KitText.h"
#include "mkkit/Status.h"
#include "mkkit/Strings.h"
#include "mkkit/Style.h"

#include <mkcontract/Files.h>

#include <imgui_internal.h> // RenderTextEllipsis

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <map>

namespace mkkit {
namespace {

constexpr const char* kIconFolder = "\xEF\x90\x98"; // folder
constexpr const char* kIconGrid = "\xEF\x91\xA2";   // grid
constexpr const char* kIconTable = "\xEF\x9D\x9D";  // table
constexpr float kFoldersFrom = 460.0f;              // a narrower panel has no folder tree, at 100%

std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return s;
}
std::string folderOf(const std::string& path) {
    const std::size_t slash = path.rfind('/');
    return slash == std::string::npos ? std::string() : path.substr(0, slash);
}
std::string sizeText(std::uint64_t bytes) {
    if (bytes < 1024) return format("%d B", static_cast<int>(bytes));
    if (bytes < 1024 * 1024) return format("%.0f KB", static_cast<double>(bytes) / 1024.0);
    return format("%.1f MB", static_cast<double>(bytes) / 1024.0 / 1024.0);
}

} // namespace

bool hasExtension(const std::string& path, const std::vector<std::string>& extensions) {
    if (extensions.empty()) return true;
    const std::string p = lower(path);
    return std::any_of(extensions.begin(), extensions.end(), [&](const std::string& e) { return p.size() > e.size() && p.compare(p.size() - e.size(), e.size(), e) == 0; });
}

std::vector<AssetFile> assetFiles(const std::string& project, const std::vector<std::string>& extensions) {
    namespace fs = std::filesystem;
    std::vector<AssetFile> files;
    if (project.empty()) return files;
    const fs::path root = mkcontract::pathOf(mkcontract::joinPath(project, "assets"));
    std::error_code ec;
    fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
    while (!ec && it != end) {
        const fs::directory_entry& entry = *it;
        std::error_code e;
        const bool hidden = mkcontract::utf8Of(entry.path().filename()).rfind('.', 0) == 0;
        if (hidden && entry.is_directory(e)) it.disable_recursion_pending();
        if (!hidden && entry.is_regular_file(e)) {
            AssetFile f;
            const std::u8string relative = entry.path().lexically_relative(root).generic_u8string();
            f.path.assign(relative.begin(), relative.end());
            if (hasExtension(f.path, extensions)) {
                f.bytes = static_cast<std::uint64_t>(entry.file_size(e));
                f.time = static_cast<long long>(std::chrono::duration_cast<std::chrono::seconds>(entry.last_write_time(e).time_since_epoch()).count());
                files.push_back(std::move(f));
            }
        }
        it.increment(ec);
    }
    std::sort(files.begin(), files.end(), [](const AssetFile& a, const AssetFile& b) {
        const std::string x = lower(a.path), y = lower(b.path);
        return x != y ? x < y : a.path < b.path;
    });
    return files;
}

const char* assetGlyph(const std::string& path) {
    static const std::pair<std::vector<std::string>, const char*> kinds[] = {
        {{".png", ".jpg", ".jpeg", ".tga", ".bmp", ".hdr", ".exr", ".dds", ".ktx2", ".svg"}, "\xEF\x92\x88"}, // image
        {{".wav", ".ogg", ".mp3", ".flac", ".opus"}, "\xEE\xA1\x94"},                                         // music_note_2
        {{".sounds"}, "\xEE\xAD\x82"},                                                                        // speaker_2
        {{".glb", ".gltf", ".fbx", ".obj"}, "\xEF\x8C\xB5"},                                                  // cube
        {{".ui"}, "\xEF\xA2\xB5"},                                                                            // window
        {{".fx"}, "\xEE\xAC\xB3"},                                                                            // sparkle
        {{".table", ".csv"}, "\xEF\x9D\x9D"},                                                                 // table
        {{".ttf", ".otf", ".ttc"}, "\xEF\x9F\xA4"},                                                           // text_font
        {{".mp4", ".webm", ".ogv"}, "\xEF\xA1\x8C"},                                                          // video
        {{".hlsl", ".wat", ".wasm", ".json", ".matgraph"}, "\xEE\x87\x95"},                                   // braces
        {{".txt", ".md"}, "\xEE\x95\x97"},                                                                    // document_text
    };
    for (const auto& [extensions, glyph] : kinds)
        if (hasExtension(path, extensions)) return glyph;
    return "\xEF\x8D\xB8"; // document
}

bool acceptAsset(std::string& path, const std::vector<std::string>& extensions) {
    const ImGuiPayload* dragged = ImGui::GetDragDropPayload();
    if (!dragged || !dragged->IsDataType(kAssetPayload)) return false;
    const std::string asset(static_cast<const char*>(dragged->Data), static_cast<std::size_t>(dragged->DataSize));
    if (!hasExtension(asset, extensions) || !ImGui::BeginDragDropTarget()) return false;
    const bool dropped = ImGui::AcceptDragDropPayload(kAssetPayload) != nullptr;
    ImGui::EndDragDropTarget();
    if (dropped) path = asset;
    return dropped;
}

// ---------------------------------------------------------------- Files

void AssetPicker::refresh() { m_next = {}; }

void AssetPicker::follow() {
    std::string key = project;
    for (const std::string& e : extensions) key += "|" + e;
    const auto now = std::chrono::steady_clock::now();
    if (m_reading.valid() && goldenRun()) m_reading.wait();
    if (m_reading.valid() && m_reading.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        std::vector<AssetFile> files = m_reading.get();
        // A large folder is read less often: at most a twentieth of the time goes into it
        m_next = now + std::max<std::chrono::steady_clock::duration>(std::chrono::seconds(2), (now - m_started) * 20);
        const bool same = files.size() == m_files.size() && std::equal(files.begin(), files.end(), m_files.begin(), [](const AssetFile& a, const AssetFile& b) {
                              return a.path == b.path && a.bytes == b.bytes && a.time == b.time;
                          });
        if (!same && m_readKey == key) {
            m_files = std::move(files);
            m_shownKey.clear();
            // Folders with how many files are in and below them
            std::map<std::string, int> folders;
            for (const AssetFile& f : m_files)
                for (std::string d = folderOf(f.path); !d.empty(); d = folderOf(d)) ++folders[d];
            m_folders.clear();
            m_folders.push_back({"", kitText(trn("All folders")), 0, std::to_string(m_files.size())});
            std::vector<std::pair<std::string, int>> sorted(folders.begin(), folders.end());
            // "a/b" before "a b": a folder's children come right after it
            const auto order = [](std::string s) {
                for (char& c : s)
                    if (c == '/') c = '\x01';
                return s;
            };
            std::sort(sorted.begin(), sorted.end(), [&](const auto& a, const auto& b) { return order(a.first) < order(b.first); });
            for (const auto& [folder, count] : sorted)
                m_folders.push_back({folder, folder.substr(folder.rfind('/') + 1), 1 + static_cast<int>(std::count(folder.begin(), folder.end(), '/')), std::to_string(count)});
            m_tree.open("");
            m_tree.changed();
            if (!m_tree.selected.empty() && !folders.count(m_tree.selected)) m_tree.selected.clear();
        }
    }
    if (!m_reading.valid() && (now >= m_next || key != m_readKey)) {
        if (key != m_readKey) m_files.clear(), m_folders.clear(), m_shownKey.clear(), m_tree.changed();
        m_readKey = key;
        m_started = now;
        m_reading = std::async(std::launch::async, [folder = project, kinds = extensions] { return assetFiles(folder, kinds); });
    }
}

void AssetPicker::arrange() {
    const std::string key = m_tree.selected + "\n" + m_search + "\n" + std::to_string(m_files.size());
    if (key == m_shownKey) return;
    m_shownKey = key;
    m_shown.clear();
    std::vector<int> scores;
    const std::string under = m_tree.selected.empty() ? std::string() : m_tree.selected + "/";
    for (std::size_t i = 0; i < m_files.size(); ++i) {
        const std::string& path = m_files[i].path;
        if (!under.empty() && path.compare(0, under.size(), under) != 0) continue;
        int score = 0;
        if (m_search[0]) {
            score = std::max(fuzzyScore(m_files[i].name(), m_search) * 2, fuzzyScore(path, m_search));
            if (score <= 0) continue;
        }
        m_shown.push_back(static_cast<int>(i));
        scores.push_back(score);
    }
    if (m_search[0]) { // the best match first
        std::vector<int> order(m_shown.size());
        for (std::size_t i = 0; i < order.size(); ++i) order[i] = static_cast<int>(i);
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return scores[static_cast<std::size_t>(a)] > scores[static_cast<std::size_t>(b)]; });
        std::vector<int> sorted;
        for (const int i : order) sorted.push_back(m_shown[static_cast<std::size_t>(i)]);
        m_shown = std::move(sorted);
    }
    m_table.changed();
}

void AssetPicker::show(const std::string& path) {
    selected = path;
    m_search[0] = '\0';
    m_scroll = true;
    if (!m_tree.selected.empty() && path.compare(0, m_tree.selected.size() + 1, m_tree.selected + "/") != 0) m_tree.selected.clear();
    for (std::string d = folderOf(path); !d.empty(); d = folderOf(d)) m_tree.open(d);
}

// ---------------------------------------------------------------- Drawing

// What every file does, in tiles and rows: call right after its item
void AssetPicker::item(const AssetFile& file, Result& result, bool pressed) {
    if (pressed) {
        selected = file.path;
        result.clicked = &file;
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) || ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))
            result.opened = &file;
    }
    if (ImGui::BeginDragDropSource()) {
        ImGui::SetDragDropPayload(kAssetPayload, file.path.data(), file.path.size());
        offerAssets(project, {file.path});
        ImGui::TextUnformatted(file.path.c_str());
        ImGui::EndDragDropSource();
    }
    if (menu && ImGui::BeginPopupContextItem("##menu")) {
        selected = file.path;
        menu(file);
        ImGui::EndPopup();
    }
}

void AssetPicker::tiles(Result& result) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const float dpi = style.FontScaleDpi, picture = std::floor(m_tile * dpi), pad = std::floor(6.0f * dpi);
    ImGui::PushFont(nullptr, tokens::kCaption);
    const float line = ImGui::GetTextLineHeight();
    ImGui::PopFont();
    const ImVec2 tile(picture + pad * 2.0f, picture + pad * 3.0f + line);
    if (!ImGui::BeginChild("##tiles")) return ImGui::EndChild();
    const float gap = std::floor(4.0f * dpi);
    const int across = std::max(1, static_cast<int>((ImGui::GetContentRegionAvail().x + gap) / (tile.x + gap)));
    const int count = static_cast<int>(m_shown.size()), lines = (count + across - 1) / across;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
    int scrollTo = -1;
    if (m_scroll)
        for (int i = 0; i < count; ++i)
            if (m_files[static_cast<std::size_t>(m_shown[static_cast<std::size_t>(i)])].path == selected) scrollTo = i / across;
    ImGuiListClipper clipper;
    clipper.Begin(lines, tile.y + gap);
    if (scrollTo >= 0) clipper.IncludeItemByIndex(scrollTo);
    while (clipper.Step())
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
            for (int i = row * across; i < std::min(count, (row + 1) * across); ++i) {
                const AssetFile& file = m_files[static_cast<std::size_t>(m_shown[static_cast<std::size_t>(i)])];
                if (i > row * across) ImGui::SameLine();
                ImGui::PushID(file.path.c_str());
                const bool picked = file.path == selected;
                const bool pressed = ImGui::Selectable("##tile", picked, ImGuiSelectableFlags_AllowDoubleClick, tile);
                const ImVec2 min = ImGui::GetItemRectMin();
                if (picked && scrollTo == row) ImGui::SetScrollHereY(0.5f);
                const std::string extra = note && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip) ? note(file) : std::string();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip) && !ImGui::GetDragDropPayload())
                    nameTooltip(file.name().c_str(), (file.path + "\n" + sizeText(file.bytes) + (extra.empty() ? "" : "\n" + extra)).c_str(), "");
                item(file, result, pressed);
                ImDrawList* draw = ImGui::GetWindowDrawList();
                const ImVec2 at(min.x + pad, min.y + pad), end(at.x + picture, at.y + picture);
                draw->AddRectFilled(at, end, ImGui::GetColorU32(gray(1)), style.FrameRounding);
                ImVec2 size;
                const ImTextureRef texture = thumbnail ? thumbnail(mkcontract::joinPath(mkcontract::joinPath(project, "assets"), file.path), size) : ImTextureRef();
                if (size.x > 0.0f && size.y > 0.0f) {
                    const float scale = std::min({picture / size.x, picture / size.y, std::max(1.0f, dpi) * (std::max(size.x, size.y) <= 32.0f ? 2.0f : 1.0f)}); // small ones aren't blown up
                    const ImVec2 half(size.x * scale * 0.5f, size.y * scale * 0.5f), middle(at.x + picture * 0.5f, at.y + picture * 0.5f);
                    draw->AddImage(texture, ImVec2(middle.x - half.x, middle.y - half.y), ImVec2(middle.x + half.x, middle.y + half.y));
                } else if (iconFont) {
                    const char* glyph = assetGlyph(file.path);
                    ImGui::PushFont(nullptr, m_tile * 0.4f / textScale());
                    const ImVec2 g = ImGui::CalcTextSize(glyph);
                    draw->AddText(ImVec2(at.x + (picture - g.x) * 0.5f, at.y + (picture - g.y) * 0.5f), ImGui::GetColorU32(gray(9)), glyph);
                    ImGui::PopFont();
                }
                ImGui::PushFont(nullptr, tokens::kCaption);
                const std::string name = file.name();
                const float width = std::min(ImGui::CalcTextSize(name.c_str()).x, picture);
                ImGui::PushStyleColor(ImGuiCol_Text, picked ? textStrong() : gray(12));
                ImGui::RenderTextEllipsis(draw, ImVec2(at.x + (picture - width) * 0.5f, end.y + pad), ImVec2(end.x, end.y + pad + line), end.x, name.c_str(), name.c_str() + name.size(), nullptr);
                ImGui::PopStyleColor();
                ImGui::PopFont();
                ImGui::PopID();
            }
    m_scroll = m_scroll && scrollTo < 0 && m_files.empty(); // asked before the files were read: next time
    ImGui::PopStyleVar();
    ImGui::EndChild();
}

void AssetPicker::rows(Result& result) {
    const auto file = [this](int row) -> const AssetFile& { return m_files[static_cast<std::size_t>(m_shown[static_cast<std::size_t>(row)])]; };
    const std::vector<TableColumn> columns = {
        {.name = kitText(trn("Name")), .less = [&](int a, int b) { return lower(file(a).name()) < lower(file(b).name()); }},
        {.name = kitText(trn("Folder")), .less = [&](int a, int b) { return lower(folderOf(file(a).path)) < lower(folderOf(file(b).path)); }},
        {.name = kitText(trn("Size")), .width = 80.0f, .number = true, .less = [&](int a, int b) { return file(a).bytes < file(b).bytes; }},
    };
    m_table.dragged = [&](int row) {
        ImGui::SetDragDropPayload(kAssetPayload, file(row).path.data(), file(row).path.size());
        offerAssets(project, {file(row).path});
        ImGui::TextUnformatted(file(row).path.c_str());
    };
    if (menu) m_table.menu = [&](int row) { menu(file(row)); };
    for (int i = 0; i < static_cast<int>(m_shown.size()) && (m_scroll || m_table.selected().empty()); ++i)
        if (file(i).path == selected) {
            m_table.select(i, m_scroll);
            m_scroll = false;
            break;
        }
    const BigTable::Result r = m_table.draw("##files", columns, static_cast<int>(m_shown.size()), [&](int row, int column) {
        const AssetFile& f = file(row);
        if (column == 0) cellText((iconFont ? std::string(assetGlyph(f.path)) + "  " : std::string()) + f.name());
        else if (column == 1) cellText(folderOf(f.path), false, true);
        else cellText(sizeText(f.bytes), true, true);
    });
    m_table.dragged = m_table.menu = {}; // they hold references to this frame
    if (r.clicked >= 0) result.clicked = &file(r.clicked), selected = file(r.clicked).path;
    if (r.opened >= 0) result.opened = &file(r.opened);
}

AssetPicker::Result AssetPicker::draw() {
    Result result;
    follow();
    arrange();
    const ImGuiStyle& style = ImGui::GetStyle();
    const float button = ImGui::GetFrameHeight();
    ImGui::PushID("mkkit_assets");
    const float width = ImGui::GetContentRegionAvail().x;
    const bool folders = width >= kFoldersFrom * style.FontScaleDpi && m_folders.size() > 1;
    if (!folders) m_tree.selected.clear();
    if (searchField("##search", kitText(trn("Search files")), m_search, sizeof(m_search),
                    {.shown = static_cast<int>(m_shown.size()), .total = static_cast<int>(m_files.size()), .focus = m_focusSearch, .width = width - (button + style.ItemSpacing.x) * 1.0f}))
        arrange();
    m_focusSearch = false;
    ImGui::SameLine();
    if (iconButton(m_list ? kIconGrid : kIconTable, kitText(m_list ? trn("Show pictures") : trn("Show a table")), {.iconFont = iconFont})) {
        m_list = !m_list;
        m_table.select(-1);
        m_scroll = true;
    }
    if (folders) {
        if (m_tree.draw("##folders", m_folders, ImVec2(std::min(width * 0.3f, 220.0f * style.FontScaleDpi), 0.0f)).clicked >= 0) arrange();
        ImGui::SameLine();
    }
    ImGui::BeginChild("##shown");
    if (m_shown.empty()) {
        if (m_files.empty() && m_reading.valid()) spinner();
        else if (m_files.empty()) emptyState(kitText(trn("No files of this kind in the assets folder yet.")));
        else noMatches();
    } else if (m_list) {
        rows(result);
    } else {
        // Ctrl and the wheel: larger or smaller pictures
        if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && ImGui::GetIO().KeyCtrl && ImGui::GetIO().MouseWheel != 0.0f)
            m_tile = std::clamp(m_tile * std::pow(1.15f, ImGui::GetIO().MouseWheel), 48.0f, 192.0f);
        tiles(result);
    }
    ImGui::EndChild();
    ImGui::PopID();
    return result;
}

bool AssetPicker::popup(const char* id, std::string& picked) {
    const float font = ImGui::GetFontSize();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowSize(ImVec2(std::min(font * 40.0f, vp->WorkSize.x * 0.9f), std::min(font * 26.0f, vp->WorkSize.y * 0.7f)), ImGuiCond_Appearing);
    if (!ImGui::BeginPopup(id)) return false;
    if (ImGui::IsWindowAppearing()) {
        m_focusSearch = true;
        show(picked);
        refresh();
    }
    const Result r = draw();
    bool took = false;
    // One click picks: the popup is there for that
    if (const AssetFile* f = r.opened ? r.opened : r.clicked) picked = f->path, took = true, ImGui::CloseCurrentPopup();
    else if (cancelPressed() && !m_search[0]) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return took;
}

bool assetField(const char* id, std::string& value, AssetPicker& picker) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const float width = ImGui::CalcItemWidth(), button = ImGui::GetFrameHeight();
    ImGui::PushID(id);
    ImGui::SetNextItemWidth(std::max(button, width - button - style.ItemInnerSpacing.x));
    char text[512];
    std::snprintf(text, sizeof(text), "%s", value.c_str());
    bool changed = ImGui::InputText("##path", text, sizeof(text));
    if (changed) value = text;
    changed |= acceptAsset(value, picker.extensions);
    ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
    if (iconButton(kIconFolder, kitText(trn("Pick a file")), {.iconFont = picker.iconFont})) ImGui::OpenPopup("##pick");
    changed |= acceptAsset(value, picker.extensions);
    changed |= picker.popup("##pick", value);
    ImGui::PopID();
    return changed;
}

} // namespace mkkit
