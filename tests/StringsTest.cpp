// Every tr("...")/trf("...") text and panel title in tool/*.cpp has its Korean line in tool/Strings.cpp
// (engine docs/TOOL_DESIGN.md section 4: every visible string goes through tr() and has its Korean line), and so do the library's
// problem texts, which the Problems panel shows through trf(issueText(...))
#include "Strings.h"

#include <mkaudio/Check.h>
#include <mkkit/StringsTest.h>

int main() {
    int missing = 0;
    for (int i = 0; i <= static_cast<int>(mkaudio::Issue::Memory); ++i) {
        const char* text = mkaudio::issueText(static_cast<mkaudio::Issue>(i));
        if (mkaudio::tool::hasTranslation(text)) continue;
        std::printf("  FAIL Check.cpp: no Korean for \"%s\"\n", text);
        ++missing;
    }
    const int tool = mkkit::checkStrings(TOOL_SOURCE_DIR, &mkaudio::tool::hasTranslation);
    return missing ? 1 : tool;
}
