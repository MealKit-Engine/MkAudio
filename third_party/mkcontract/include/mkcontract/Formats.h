#pragma once

#include "mkcontract/Write.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// The files of a project (docs/FORMATS.md): what they are, who reads and edits them, and what can be said about one without its own reader.
// What the lines mean is checked by the tool of the format (--check-files, Write.h), or by the engine.
namespace mkcontract {

struct Format {
    const char* files;    // "*.fx", or a name
    const char* folder;   // where, from the project folder ("assets/effects"), also in modules/<name>/ for one in assets; "": the project folder itself
    const char* kind;     // of the "@format <kind> <N>" line; "" for formats without one
    uint32_t version;     // the newest this knows
    const char* tool;     // that edits and checks it ("MkFx"); "" when the engine alone reads it
    const char* about;    // one line
    const char* magic = ""; // how a binary file starts; "" for text
    bool binary() const { return *magic != '\0'; }
};

const std::vector<Format>& formats();
// path: from the project folder, with /. The first that fits; null: a file nothing is known about
const Format* formatOf(std::string_view path);

// What is wrong with a file whatever its lines mean. Errors: it isn't UTF-8 text (or doesn't start as its binary format), it has the markers of a
// merge that wasn't finished, or its format line is broken or of another kind. Warnings: a version newer than this knows
std::vector<Finding> checkFormat(const Format& format, std::string_view bytes);

// checkFormat over every known file of a project and its source modules, in name order. Not build/, export/ and folders that start with "."
std::vector<CheckedFile> checkFormats(const std::string& project);

} // namespace mkcontract
