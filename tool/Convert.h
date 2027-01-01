#pragma once

// Clips the mixer doesn't play (MP3, FLAC) as WAV files, made once when they are taken in (third_party/dr_libs)
#include <cstdint>
#include <filesystem>
#include <vector>

namespace mkaudio::tool {

// Whether the file has to become a WAV before an event can name it (by its ending)
bool needsWav(const std::filesystem::path& file);

// The whole file as a PCM WAV with its own rate and channels: 24 bit for a FLAC with more than 16, else 16.
// False: it can't be read, is cut off (FLAC), holds no sound or would be longer than a WAV can say
bool convertToWav(const std::filesystem::path& file, std::vector<uint8_t>& wav);

} // namespace mkaudio::tool
