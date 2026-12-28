#pragma once

// The kit's own screen text (the command palette, the shortcuts list ...): English in the code, the other languages in the
// kit's strings/ folder, in the language of Strings.h. Apps don't repeat these lines in their files.
namespace mkkit {

const char* kitText(const char* english); // the English itself when there is no line for it

} // namespace mkkit
