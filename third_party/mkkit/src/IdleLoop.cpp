#include "mkkit/IdleLoop.h"

#include <imgui.h>

#include <cstring>

namespace mkkit {
namespace {

std::uint64_t mix(std::uint64_t h, const void* data, size_t bytes) {
    const char* p = static_cast<const char*>(data);
    const auto add = [&h](std::uint64_t word) { h = (h ^ word) * 0x9E3779B97F4A7C15ull, h ^= h >> 32; };
    for (; bytes >= 8; p += 8, bytes -= 8) {
        std::uint64_t word = 0;
        std::memcpy(&word, p, 8);
        add(word);
    }
    std::uint64_t rest = 0;
    std::memcpy(&rest, p, bytes);
    add(rest ^ bytes << 56);
    return h;
}

} // namespace

std::uint64_t drawDataHash(const ImDrawData& data) {
    std::uint64_t h = 1;
    h = mix(h, &data.DisplaySize, sizeof(data.DisplaySize));
    for (const ImDrawList* list : data.CmdLists) {
        h = mix(h, list->VtxBuffer.Data, static_cast<size_t>(list->VtxBuffer.size_in_bytes()));
        h = mix(h, list->IdxBuffer.Data, static_cast<size_t>(list->IdxBuffer.size_in_bytes()));
        for (const ImDrawCmd& c : list->CmdBuffer) {
            h = mix(h, &c.ClipRect, sizeof(c.ClipRect));
            const std::uint64_t texture = static_cast<std::uint64_t>(c.GetTexID());
            h = mix(h, &texture, sizeof(texture));
        }
    }
    return h;
}

} // namespace mkkit
