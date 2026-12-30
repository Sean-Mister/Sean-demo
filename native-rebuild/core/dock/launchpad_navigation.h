#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace lume::dock {
enum class Category { All, Apps, Folders, Documents, Pictures, Collections, Other, Count };

inline Category ClassifyEntry(const std::string& path, bool collection, bool directory) {
    if (collection) return Category::Collections;
    if (directory) return Category::Folders;
    const auto dot = path.find_last_of('.');
    if (dot == std::string::npos || path.size() - dot > 12) return Category::Other;
    auto ext = path.substr(dot + 1);
    for (auto& c : ext) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        if (!(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9') && c != '-') return Category::Other;
    }
    if (ext.empty()) return Category::Other;
    const auto token = "|" + ext + "|";
    const auto oneOf = [&](std::string_view set) { return set.find(token) != set.npos; };
    if (oneOf("|lnk|url|exe|appref|appref-ms|bat|cmd|msi|msix|msc|com|scr|")) return Category::Apps;
    if (oneOf("|doc|docx|docm|xls|xlsx|xlsm|csv|ppt|pptx|pdf|rtf|md|txt|wps|et|dps|odt|ods|odp|epub|pages|xmind|html|htm|")) return Category::Documents;
    if (oneOf("|jpg|jpeg|jpe|png|gif|webp|bmp|tiff|tif|avif|heif|heic|svg|ico|psd|ai|eps|raw|dng|")) return Category::Pictures;
    return Category::Other;
}

// A precision touchpad emits a burst of small wheel deltas, often on both
// axes. Latch the first dominant axis until the inertia tail settles.
struct PageGesture {
    std::uint32_t last = 0;
    int x = 0, y = 0, direction = 0;
    bool horizontal = false;
    int Feed(bool across, int delta, std::uint32_t now, bool reverse) {
        if (!delta) return 0;
        if (std::uint32_t(now - last) >= 175) *this = {};
        last = now;
        if (!across && !direction && (delta == 120 || delta == -120) && !x && !y) {
            // Preserve one page per conventional mouse wheel detent.
            return delta > 0 ? -1 : 1;
        }
        if (direction && horizontal != across) return 0;
        int& sum = across ? x : y;
        if ((sum > 0 && delta < 0) || (sum < 0 && delta > 0)) sum = 0;
        sum = std::clamp(sum + delta, -720, 720);
        const int threshold = direction ? 96 : 54;
        if (sum < threshold && sum > -threshold) return 0;
        int step = sum > 0 ? 1 : -1;
        if (!across || reverse) step = -step;
        if (step == direction) return 0;
        direction = step;
        horizontal = across;
        x = y = 0;
        return step;
    }
};
} // namespace lume::dock
