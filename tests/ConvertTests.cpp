// MP3 and FLAC taken in as WAV (tool/Convert.h, tool/DropFiles.h). tests/data/*.mp3|flac are sines made by ffmpeg
#include "DropFiles.h"
#include "TestKit.h"
#include "mkaudio/Check.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace fs = std::filesystem;
using namespace mkaudio;
using namespace mkaudio::tool;

namespace {

uint32_t field(const std::vector<uint8_t>& wav, size_t at, int bytes) {
    uint32_t v = 0;
    for (int i = 0; i < bytes; ++i) v |= static_cast<uint32_t>(wav[at + static_cast<size_t>(i)]) << (8 * i);
    return v;
}

std::vector<char> bytesOf(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void write(const fs::path& p, const std::vector<char>& bytes) {
    std::ofstream(p, std::ios::binary | std::ios::trunc).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

void check(const char* name, uint32_t rate, uint32_t channels, uint32_t bits, double seconds) {
    std::vector<uint8_t> wav;
    CHECK(convertToWav(fs::path(MKAUDIO_TESTS_DIR) / "data" / name, wav));
    if (wav.size() < 44) return;
    CHECK(field(wav, 22, 2) == channels);
    CHECK(field(wav, 24, 4) == rate);
    CHECK(field(wav, 34, 2) == bits);
    // Nothing of the MP3 encoder's delay and padding stays
    CHECK(field(wav, 40, 4) == static_cast<uint32_t>(seconds * rate + 0.5) * channels * bits / 8);
    const fs::path out = std::string(name) + ".wav";
    write(out, std::vector<char>(wav.begin(), wav.end()));
    ClipInfo info;
    CHECK(readClipInfo(out.string(), info)); // the mixer's decoder reads it
    CHECK(std::fabs(info.seconds - seconds) < 0.001);
}

} // namespace

int main() {
    const fs::path data = fs::path(MKAUDIO_TESTS_DIR) / "data";
    check("tone.mp3", 22050, 2, 16, 0.1);
    check("tone16.flac", 22050, 1, 16, 0.05);
    check("tone24.flac", 48000, 2, 24, 0.05);

    const fs::path root = "convert_test";
    fs::remove_all(root);
    const fs::path assets = root / "assets", outside = root / "out";
    fs::create_directories(assets / "music");
    fs::create_directories(outside);
    fs::copy_file(data / "tone.mp3", outside / "door open.MP3");
    fs::copy_file(data / "tone16.flac", assets / "music" / "theme.flac");

    // From outside: a WAV in assets/sounds, with _ for the space; the same sound again is the same file
    Imported in = importFile(outside / "door open.MP3", assets);
    CHECK(in.name == "sounds/door_open.wav" && in.copied);
    in = importFile(outside / "door open.MP3", assets);
    CHECK(in.name == "sounds/door_open.wav" && !in.copied);
    // Another sound of the same name gets a number
    fs::copy_file(data / "tone16.flac", outside / "door open.flac");
    in = importFile(outside / "door open.flac", assets);
    CHECK(in.name == "sounds/door_open_2.wav" && in.copied);
    // Inside of assets/: the WAV goes beside it
    in = importFile(assets / "music" / "theme.flac", assets);
    CHECK(in.name == "music/theme.wav" && in.copied);

    // Broken, cut off and empty files leave nothing behind
    std::vector<char> cut = bytesOf(data / "tone16.flac");
    cut.resize(cut.size() - 400);
    write(outside / "cut.flac", cut);
    write(outside / "bad.mp3", std::vector<char>(2000, 'x'));
    write(outside / "empty.flac", {});
    for (const char* name : {"cut.flac", "bad.mp3", "empty.flac"}) {
        CHECK(importFile(outside / name, assets).name.empty());
    }
    size_t files = 0;
    for (const auto& e : fs::recursive_directory_iterator(assets)) files += e.is_regular_file();
    CHECK(files == 4); // two in sounds, theme.flac and theme.wav; no temporary file

    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
