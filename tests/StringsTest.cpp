// Every tr("...")/trf("...") text and panel title in tool/*.cpp has its Korean line in tool/Strings.cpp
// (engine docs/TOOL_DESIGN.md section 4: every visible string goes through tr() and has its Korean line)
#include "Strings.h"

#include <mkkit/StringsTest.h>

int main() { return mkkit::checkStrings(TOOL_SOURCE_DIR, &mkaudio::tool::hasTranslation); }
