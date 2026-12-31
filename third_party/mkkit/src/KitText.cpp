#include "mkkit/KitText.h"

#include "mkkit/Strings.h"

#include <cstdlib>

namespace mkkit {

const char* kitText(const char* english) { return tr(english); }

bool goldenRun() {
#ifdef _MSC_VER
#pragma warning(suppress : 4996) // getenv
#endif
    static const bool golden = std::getenv("MKKIT_GOLDEN") != nullptr;
    return golden;
}

} // namespace mkkit
