#pragma once

// Assets dragged from one program of the suite to another: let go over the other window, the file arrives there like one dropped from the
// file manager (SDL_EVENT_DROP_FILE through runSdlApp). No system drag and drop: the program where the drag starts writes an offer into the
// MealKit user folder when the button goes up outside its window, and the one the mouse then enters takes it. Works the same on every OS.
#include <string>
#include <vector>

namespace mkkit {

// Inside BeginDragDropSource, every frame of the drag: these assets (paths under assets) of this project are being dragged
void offerAssets(const std::string& project, const std::vector<std::string>& assets);
// Once a frame after ImGui::NewFrame (runSdlApp does it)
void updateAssetDrag();

// The mouse came into the window: an offer made now is meant for it
void expectAssetDrop();
// Every frame: the full paths of the files that were dropped, once. Offers are taken by one program and are old after 2 seconds
std::vector<std::string> takeAssetDrop();

} // namespace mkkit
