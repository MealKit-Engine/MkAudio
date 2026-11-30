#pragma once

// The kit's own screen text (the command palette, the shortcuts list ...): English in the code, Korean in src/KitText.cpp,
// in the language of Strings.h. Apps don't repeat these lines in their tables.
namespace mkkit {

const char* kitText(const char* english); // the English itself when the kit has no line for it
bool hasKitText(const char* english);     // tests

} // namespace mkkit
