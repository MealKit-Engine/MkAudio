#include "WaveEditor.h"

#include "Strings.h"

#include <mkkit/Form.h>
#include <mkkit/Style.h>

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace mkaudio::tool {
namespace form = mktool::form;

void FineWave::finish() {
    coarse.assign((peaks.size() + kCoarse - 1) / kCoarse, 0.0f);
    for (size_t i = 0; i < peaks.size(); ++i) coarse[i / kCoarse] = std::max(coarse[i / kCoarse], peaks[i]);
}

float FineWave::loudest(double from, double to) const {
    if (!ready() || to <= 0.0 || from >= seconds) return 0.0f;
    const double each = static_cast<double>(peaks.size()) / seconds;
    const size_t a = std::min(static_cast<size_t>(std::max(from, 0.0) * each), peaks.size() - 1);
    const size_t b = std::clamp(static_cast<size_t>(std::max(to, 0.0) * each), a + 1, peaks.size());
    if (b - a >= kCoarse * 2 && !coarse.empty()) return *std::max_element(coarse.begin() + static_cast<std::ptrdiff_t>(a / kCoarse), coarse.begin() + static_cast<std::ptrdiff_t>((b + kCoarse - 1) / kCoarse));
    return *std::max_element(peaks.begin() + static_cast<std::ptrdiff_t>(a), peaks.begin() + static_cast<std::ptrdiff_t>(b));
}

uint32_t sampleRateOf(const std::vector<uint8_t>& bytes) {
    const auto u32 = [&](size_t at) { return static_cast<uint32_t>(bytes[at]) | static_cast<uint32_t>(bytes[at + 1]) << 8 | static_cast<uint32_t>(bytes[at + 2]) << 16 | static_cast<uint32_t>(bytes[at + 3]) << 24; };
    const auto find = [&](const char* id, size_t length, size_t limit) {
        const auto end = bytes.begin() + static_cast<std::ptrdiff_t>(std::min(bytes.size(), limit));
        const auto at = std::search(bytes.begin(), end, id, id + length, [](uint8_t a, char b) { return a == static_cast<uint8_t>(b); });
        return at == end ? bytes.size() : static_cast<size_t>(at - bytes.begin());
    };
    if (bytes.size() < 12) return 0;
    if (std::memcmp(bytes.data(), "RIFF", 4) == 0 || std::memcmp(bytes.data(), "RF64", 4) == 0) {
        for (size_t at = 12; at + 16 <= bytes.size();) {
            if (std::memcmp(bytes.data() + at, "fmt ", 4) == 0) return u32(at + 12);
            const size_t size = u32(at + 4);
            if (size > bytes.size() - at - 8) return 0;
            at += 8 + size + (size & 1);
        }
        return 0;
    }
    const size_t at = find("\x01vorbis", 7, 512); // then the version (4) and the channels (1)
    return at + 16 <= bytes.size() ? u32(at + 12) : 0;
}

// The parts are of the size of a sample, without its sign: a crossing is where they are smallest between two larger ones
double snapToZero(const FineWave& w, double at, double range) {
    if (!w.ready()) return at;
    const double each = static_cast<double>(w.peaks.size()) / w.seconds;
    const auto count = static_cast<std::ptrdiff_t>(w.peaks.size());
    const std::ptrdiff_t middle = std::clamp(static_cast<std::ptrdiff_t>(std::llround(at * each)), std::ptrdiff_t{0}, count);
    const auto reach = static_cast<std::ptrdiff_t>(range * each);
    const auto value = [&](std::ptrdiff_t i) { return i < 0 || i >= count ? 0.0f : w.peaks[static_cast<size_t>(i)]; };
    const float loud = w.loudest(at - range * 2.0, at + range * 2.0);
    for (std::ptrdiff_t off = 0; off <= reach; ++off)
        for (const std::ptrdiff_t i : {middle - off, middle + off}) {
            if (i < 0 || i > count) continue;
            const float v = value(i);
            if (v <= value(i - 1) && v <= value(i + 1) && v <= loud * 0.2f) return std::min(static_cast<double>(i) / each, w.seconds);
        }
    return at;
}

namespace {

ImU32 faded(ImVec4 color, float alpha) {
    color.w *= alpha;
    return ImGui::GetColorU32(color);
}

} // namespace

WaveEdit waveEditor(WaveView& view, const FineWave* fine, const std::vector<float>& coarse, double seconds, WaveShape& shape, double playhead, float height, WaveMarks* marks) {
    using Drag = WaveView::Drag;
    WaveEdit out;
    const float d = form::dpi();
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 min = ImGui::GetCursorScreenPos(), size(std::max(ImGui::GetContentRegionAvail().x, 1.0f), std::floor(height * d)), max(min.x + size.x, min.y + size.y);
    ImGui::InvisibleButton("##waveEditor", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    draw.AddRectFilled(min, max, ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f * d);
    if (seconds <= 0.0) return out;
    const bool hovered = ImGui::IsItemHovered();

    // ---- Seconds to pixels
    if (view.end <= view.begin || view.end > seconds + 1e-9) view.begin = 0.0, view.end = seconds;
    const float left = min.x + 6.0f * d, right = std::max(max.x - 6.0f * d, left + 1.0f);
    const auto xOf = [&](double t) { return left + static_cast<float>((t - view.begin) / (view.end - view.begin)) * (right - left); };
    const auto timeAt = [&](float x) { return view.begin + static_cast<double>((x - left) / (right - left)) * (view.end - view.begin); };
    const auto look = [&](double begin, double length) {
        length = std::clamp(length, std::min(0.002, seconds), seconds);
        view.begin = std::clamp(begin, 0.0, seconds - length);
        view.end = view.begin + length;
    };
    if (hovered) {
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelX);
        const double length = view.end - view.begin;
        const float along = io.MouseWheelH != 0.0f ? io.MouseWheelH : io.KeyShift ? io.MouseWheel : 0.0f;
        if (along != 0.0f) {
            look(view.begin - static_cast<double>(along) * length * 0.1, length);
        } else if (io.MouseWheel != 0.0f) {
            const double under = timeAt(io.MousePos.x), next = std::clamp(length * std::pow(0.8, static_cast<double>(io.MouseWheel)), std::min(0.002, seconds), seconds);
            look(under - (under - view.begin) * next / length, next);
        }
    }
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f)) look(view.begin - static_cast<double>(io.MouseDelta.x / (right - left)) * (view.end - view.begin), view.end - view.begin);

    // ---- Handles, by where they are now
    const double to = shape.to > 0.0 ? std::min(shape.to, seconds) : seconds, from = std::min(shape.from, to);
    const double loopTo = shape.loopTo > 0.0 ? std::min(shape.loopTo, to) : to, loopFrom = shape.loopFrom > 0.0 ? shape.loopFrom : from;
    const float band = shape.loop ? 12.0f * d : 0.0f, grip = 5.0f * d; // the loop has a band at the bottom
    const float top = min.y + 4.0f * d, bottom = max.y - band - 4.0f * d, lineHeight = ImGui::GetTextLineHeight();
    const auto near = [&](double t) { return std::fabs(io.MousePos.x - xOf(t)) <= grip; };
    // Markers: by their name first, which is beside the edges of the clip and its fades, then by their line
    const auto seen = [](const WaveMark& m) { return m.at >= m.least - 0.001 && m.at <= m.most + 0.001; }; // the timeline writes whole milliseconds
    const auto markUnder = [&](bool byName) {
        if (marks && io.MousePos.y < max.y - band)
            for (size_t i = marks->items.size(); i-- > 0;) {
                const WaveMark& m = marks->items[i];
                if (!seen(m)) continue;
                const float x = xOf(m.at);
                if (byName ? io.MousePos.y >= bottom - lineHeight && io.MousePos.x >= x - 2.0f * d && io.MousePos.x <= x + 5.0f * d + ImGui::CalcTextSize(m.name.c_str()).x : near(m.at)) return static_cast<int>(i);
            }
        return -1;
    };
    int mark = -1;
    const auto under = [&]() -> Drag {
        const Drag handle = [&] {
            if (shape.loop && io.MousePos.y >= max.y - band - 2.0f * d) return near(loopTo) ? Drag::LoopTo : near(loopFrom) ? Drag::LoopFrom : Drag::Seek;
            if (mark = markUnder(true); mark >= 0) return Drag::Marker;
            if (!shape.trims) return Drag::Seek;
            if (io.MousePos.y <= min.y + 14.0f * d) {
                if (near(to - shape.fadeOut)) return Drag::FadeOut;
                if (near(from + shape.fadeIn)) return Drag::FadeIn;
            }
            return near(to) ? Drag::To : near(from) ? Drag::From : Drag::Seek;
        }();
        if (handle == Drag::Seek && (mark = markUnder(false)) >= 0) return Drag::Marker;
        return handle;
    };
    if (view.drag == Drag::Marker && (!marks || view.marker < 0 || view.marker >= static_cast<int>(marks->items.size()))) view.drag = Drag::None; // it was removed meanwhile
    const Drag hot = view.drag != Drag::None ? view.drag : hovered ? under() : Drag::None;
    const int hotMark = hot != Drag::Marker ? -1 : view.drag == Drag::Marker ? view.marker : mark;
    if (hot != Drag::None && hot != Drag::Seek) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (ImGui::IsItemActivated() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        view.drag = under();
        view.marker = mark;
        if (view.drag == Drag::Marker) view.grab = timeAt(io.MousePos.x) - marks->items[static_cast<size_t>(mark)].at;
    }
    const bool held = ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left);
    const double mouse = std::clamp(timeAt(io.MousePos.x), 0.0, seconds);
    out.at = mouse;
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) view.menuAt = mouse;
    if (view.drag == Drag::Seek) {
        out.pressed = ImGui::IsItemActivated();
        out.released = !held && !ImGui::IsItemActive();
        out.dragged = held && !out.pressed && io.MouseDelta.x != 0.0f;
    } else if (view.drag != Drag::None && held && !ImGui::IsItemActivated()) {
        out.holding = true;
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 1.0f)) {
            const WaveShape before = shape;
            const auto snapped = [&](double t) { return io.KeyAlt || !fine ? t : snapToZero(*fine, t); };
            constexpr double kLeast = 0.005; // what is left of a clip or its loop
            switch (view.drag) {
            case Drag::From: shape.from = std::clamp(snapped(mouse), 0.0, std::max(to - kLeast, 0.0)); break;
            case Drag::To: {
                const double t = std::clamp(snapped(mouse), std::min(from + kLeast, seconds), seconds);
                shape.to = t >= seconds - 1e-6 ? 0.0 : t;
                break;
            }
            case Drag::FadeIn: shape.fadeIn = std::clamp(mouse - from, 0.0, to - from); break;
            case Drag::FadeOut: shape.fadeOut = std::clamp(to - mouse, 0.0, to - from); break;
            case Drag::LoopFrom: shape.loopFrom = std::clamp(snapped(mouse), from, std::max(loopTo - kLeast, from)); break;
            case Drag::LoopTo: {
                const double t = std::clamp(snapped(mouse), std::min(loopFrom + kLeast, to), to);
                shape.loopTo = t >= to - 1e-6 ? 0.0 : t;
                break;
            }
            case Drag::Marker: {
                WaveMark& m = marks->items[static_cast<size_t>(view.marker)];
                double t = timeAt(io.MousePos.x) - view.grab;
                if (marks->snap && !io.KeyAlt && !io.KeyShift) t = marks->snap(t, 6.0 * static_cast<double>(d / (right - left)) * (view.end - view.begin));
                m.at = std::clamp(t, m.least, std::max(m.least, m.most));
                out.marker = view.marker;
                break;
            }
            default: break;
            }
            out.changed = !(shape == before);
        }
    }
    if (!held) view.drag = Drag::None;

    // ---- Picture
    draw.PushClipRect(ImVec2(left - 6.0f * d, min.y), ImVec2(right + 6.0f * d, max.y), true);
    const float middle = (top + bottom) * 0.5f, half = (bottom - top) * 0.5f;
    const float step = std::max(1.0f, std::floor(d));
    const bool close = fine && fine->ready();
    const ImU32 wave = ImGui::GetColorU32(mkkit::gray(11)), played = ImGui::GetColorU32(mkkit::accent());
    for (float x = left; x < right; x += step) {
        const double a = timeAt(x), b = timeAt(x + step);
        float peak = 0.0f;
        if (close) {
            peak = fine->loudest(a, b);
        } else if (!coarse.empty()) {
            const auto n = static_cast<double>(coarse.size());
            const size_t i = std::min(static_cast<size_t>(a / seconds * n), coarse.size() - 1), k = std::clamp(static_cast<size_t>(b / seconds * n), i + 1, coarse.size());
            peak = *std::max_element(coarse.begin() + static_cast<std::ptrdiff_t>(i), coarse.begin() + static_cast<std::ptrdiff_t>(k));
        }
        const float h = std::max(peak * half, 0.5f);
        draw.AddRectFilled(ImVec2(x, middle - h), ImVec2(x + step, middle + h), playhead >= 0.0 && a >= from && a < playhead ? played : wave);
    }
    const float x0 = xOf(from), x1 = xOf(to);
    if (shape.trims) {
        const ImU32 off = faded(ImVec4(0, 0, 0, 1), 0.55f), line = ImGui::GetColorU32(mkkit::textStrong());
        if (x0 > min.x) draw.AddRectFilled(min, ImVec2(x0, max.y), off); // what doesn't play
        if (x1 < max.x) draw.AddRectFilled(ImVec2(x1, min.y), max, off);
        const float in = xOf(from + shape.fadeIn), away = xOf(to - shape.fadeOut);
        const ImU32 dark = faded(ImVec4(0, 0, 0, 1), 0.4f);
        if (shape.fadeIn > 0.0) draw.AddTriangleFilled(ImVec2(x0, min.y), ImVec2(in, min.y), ImVec2(x0, bottom), dark), draw.AddLine(ImVec2(x0, bottom), ImVec2(in, min.y), line, d);
        if (shape.fadeOut > 0.0) draw.AddTriangleFilled(ImVec2(away, min.y), ImVec2(x1, min.y), ImVec2(x1, bottom), dark), draw.AddLine(ImVec2(away, min.y), ImVec2(x1, bottom), line, d);
        const auto edge = [&](float x, bool on) { draw.AddRectFilled(ImVec2(x - (on ? 1.5f : 0.75f) * d, min.y), ImVec2(x + (on ? 1.5f : 0.75f) * d, max.y - band), on ? played : line); };
        edge(x0, hot == Drag::From);
        edge(x1, hot == Drag::To);
        for (const auto& [x, on] : {std::pair{in, hot == Drag::FadeIn}, std::pair{away, hot == Drag::FadeOut}}) draw.AddCircleFilled(ImVec2(x, min.y + 5.0f * d), (on ? 5.0f : 4.0f) * d, on ? played : line);
    }
    if (shape.loop) {
        const float a = xOf(loopFrom), b = xOf(loopTo), y = max.y - band;
        draw.AddRectFilled(ImVec2(min.x, y), max, ImGui::GetColorU32(mkkit::gray(3)));
        draw.AddRectFilled(ImVec2(a, y + 2.0f * d), ImVec2(std::max(b, a + 1.0f), max.y - 2.0f * d), faded(mkkit::accent(), 0.6f), 2.0f * d);
        for (const auto& [x, on] : {std::pair{a, hot == Drag::LoopFrom}, std::pair{b, hot == Drag::LoopTo}}) {
            draw.AddRectFilled(ImVec2(x - 2.0f * d, y), ImVec2(x + 2.0f * d, max.y), ImGui::GetColorU32(on ? mkkit::accentHover() : mkkit::textStrong()), d);
            draw.AddLine(ImVec2(x, min.y), ImVec2(x, y), faded(mkkit::accentHover(), 0.8f), d);
        }
    }
    if (fine)
        for (const WavMarks::Mark& m : fine->marks.marks) {
            const float x = xOf(m.at);
            if (x < min.x || x > max.x) continue;
            if (marks && std::any_of(marks->items.begin(), marks->items.end(), [&](const WaveMark& o) { return o.name == m.name; })) continue; // copied: that one is shown
            const ImU32 color = ImGui::GetColorU32(mkkit::warning());
            draw.AddLine(ImVec2(x, min.y), ImVec2(x, bottom), color, d);
            draw.AddText(ImVec2(x + 3.0f * d, bottom - lineHeight), color, m.name.c_str());
        }
    if (marks)
        for (size_t i = 0; i < marks->items.size(); ++i) {
            const WaveMark& m = marks->items[i];
            const float x = xOf(m.at);
            if (!seen(m) || x < min.x || x > max.x) continue;
            const bool on = static_cast<int>(i) == hotMark;
            const ImU32 color = ImGui::GetColorU32(on ? mkkit::textStrong() : mkkit::accentHover());
            draw.AddLine(ImVec2(x, min.y), ImVec2(x, bottom), color, (on ? 2.0f : 1.0f) * d);
            draw.AddRectFilled(ImVec2(x, bottom - lineHeight), ImVec2(x + 6.0f * d + ImGui::CalcTextSize(m.name.c_str()).x, bottom), faded(ImVec4(0, 0, 0, 1), 0.55f), 2.0f * d);
            draw.AddText(ImVec2(x + 3.0f * d, bottom - lineHeight), color, m.name.c_str());
        }
    if (playhead >= 0.0) draw.AddRectFilled(ImVec2(xOf(playhead) - 0.5f * d, min.y), ImVec2(xOf(playhead) + 0.5f * d, max.y), ImGui::GetColorU32(mkkit::textStrong()));
    draw.PopClipRect();

    if (hovered || held) {
        const auto tip = [&](const char* what, double t) { ImGui::SetTooltip("%s", trf("%s %.3f s", what, t).c_str()); };
        switch (hot) {
        case Drag::Seek: ImGui::SetTooltip("%s", trf("Play from %s s", mkkit::format("%.3f", mouse).c_str()).c_str()); break;
        case Drag::From: tip(tr("Starts at"), shape.from); break;
        case Drag::To: tip(tr("Ends at"), shape.to > 0.0 ? shape.to : seconds); break;
        case Drag::FadeIn: tip(tr("Fade in"), shape.fadeIn); break;
        case Drag::FadeOut: tip(tr("Fade out"), shape.fadeOut); break;
        case Drag::LoopFrom: tip(tr("Loop from"), shape.loopFrom > 0.0 ? shape.loopFrom : from); break;
        case Drag::LoopTo: tip(tr("Loop to"), shape.loopTo > 0.0 ? shape.loopTo : to); break;
        case Drag::Marker:
            if (hotMark >= 0) tip(marks->items[static_cast<size_t>(hotMark)].name.c_str(), marks->items[static_cast<size_t>(hotMark)].at);
            break;
        case Drag::None: break;
        }
    }
    return out;
}

} // namespace mkaudio::tool
