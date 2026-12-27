#include "mkkit/CrashNotice.h"

#include "mkkit/KitText.h"
#include "mkkit/Launch.h"
#include "mkkit/Status.h"
#include "mkkit/Strings.h"

#include <mkcontract/Tool.h>
#include <mkcontract/User.h>

#include <SDL3/SDL.h>

#include <algorithm>

namespace mkkit {

void crashNotice(Notices& notices, const std::string& app, const std::string& report) {
    if (report.empty()) return;
    notices.warn(format(kitText(trn("%s ended unexpectedly the last time. Click to see the report.")), app.c_str()), [report] {
        const std::vector<mkcontract::ToolManifest> tools = mkcontract::findTools(mkcontract::toolSearchRoots());
        const auto qa = std::find_if(tools.begin(), tools.end(), [](const mkcontract::ToolManifest& t) { return t.name == "MkQA"; });
        std::string error;
        if (qa != tools.end() && launch({qa->exe, "--file", report}, error)) return;
        std::string folder = report.substr(0, report.find_last_of("/\\"));
        SDL_OpenURL(((folder.empty() || folder[0] != '/' ? "file:///" : "file://") + folder).c_str());
    });
}

} // namespace mkkit
