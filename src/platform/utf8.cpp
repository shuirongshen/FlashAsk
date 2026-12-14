#include "platform/utf8.h"

#include <algorithm>
#include <cctype>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace flashask::utf8 {

namespace {

// Decodes one UTF-8 code point starting at `data[pos]`.
// Returns sequence length (1..4) if valid, or 0 if invalid.
size_t DecodeNext(const uint8_t* data, size_t len, size_t pos, uint32_t& cp) noexcept {
    uint8_t b0 = data[pos];
    if (b0 < 0x80) {
        cp = b0;
        return 1;
    }
    if (b0 >= 0xC2 && b0 <= 0xDF) {
        if (pos + 1 >= len) return 0;
        uint8_t b1 = data[pos + 1];
        if ((b1 & 0xC0) != 0x80) return 0;
        cp = ((b0 & 0x1Fu) << 6) | (b1 & 0x3Fu);
        return 2;
    }
    if (b0 >= 0xE0 && b0 <= 0xEF) {
        if (pos + 2 >= len) return 0;
        uint8_t b1 = data[pos + 1];
        uint8_t b2 = data[pos + 2];
        if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80) return 0;
        if (b0 == 0xE0 && b1 < 0xA0) return 0;  // overlong
        if (b0 == 0xED && b1 >= 0xA0) return 0; // UTF-16 surrogate
        cp = ((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
        return 3;
    }
    if (b0 >= 0xF0 && b0 <= 0xF4) {
        if (pos + 3 >= len) return 0;
        uint8_t b1 = data[pos + 1];
        uint8_t b2 = data[pos + 2];
        uint8_t b3 = data[pos + 3];
        if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80 || (b3 & 0xC0) != 0x80) return 0;
        if (b0 == 0xF0 && b1 < 0x90) return 0;  // overlong
        if (b0 == 0xF4 && b1 > 0x8F) return 0;  // > U+10FFFF
        cp = ((b0 & 0x07u) << 18) | ((b1 & 0x3Fu) << 12) | ((b2 & 0x3Fu) << 6) | (b3 & 0x3Fu);
        return 4;
    }
    return 0;
}

}  // namespace

bool IsValid(std::string_view s) noexcept {
    const auto* data = reinterpret_cast<const uint8_t*>(s.data());
    size_t pos = 0;
    while (pos < s.size()) {
        uint32_t cp = 0;
        size_t step = DecodeNext(data, s.size(), pos, cp);
        if (step == 0) return false;
        pos += step;
    }
    return true;
}

std::string Sanitize(std::string_view s) {
    if (IsValid(s)) return std::string(s);
    std::string out;
    out.reserve(s.size() + 8);
    const auto* data = reinterpret_cast<const uint8_t*>(s.data());
    size_t pos = 0;
    while (pos < s.size()) {
        uint32_t cp = 0;
        size_t step = DecodeNext(data, s.size(), pos, cp);
        if (step > 0) {
            out.append(s.data() + pos, step);
            pos += step;
        } else {
            out.append("\xEF\xBF\xBD", 3);  // U+FFFD
            ++pos;
        }
    }
    return out;
}

size_t TrailingIncompleteBytes(std::string_view s) noexcept {
    if (s.empty()) return 0;
    const auto* data = reinterpret_cast<const uint8_t*>(s.data());
    size_t len = s.size();
    // Look back at most 3 bytes for a valid leading byte whose sequence extends past `len`.
    size_t max_lookback = std::min<size_t>(3, len);
    for (size_t back = 1; back <= max_lookback; ++back) {
        size_t idx = len - back;
        uint8_t b = data[idx];
        if ((b & 0xC0) == 0x80) continue;  // continuation byte
        size_t expected = 0;
        if (b >= 0xC2 && b <= 0xDF) expected = 2;
        else if (b >= 0xE0 && b <= 0xEF) expected = 3;
        else if (b >= 0xF0 && b <= 0xF4) expected = 4;
        else return 0;  // ASCII or invalid lead byte

        if (back < expected) {
            // Verify all existing trailing bytes are valid continuation bytes
            bool ok = true;
            for (size_t j = idx + 1; j < len; ++j) {
                if ((data[j] & 0xC0) != 0x80) {
                    ok = false;
                    break;
                }
            }
            if (ok) return back;
        }
        return 0;
    }
    return 0;
}

size_t CodePointCount(std::string_view s) noexcept {
    const auto* data = reinterpret_cast<const uint8_t*>(s.data());
    size_t count = 0;
    size_t pos = 0;
    while (pos < s.size()) {
        uint32_t cp = 0;
        size_t step = DecodeNext(data, s.size(), pos, cp);
        pos += (step > 0 ? step : 1);
        ++count;
    }
    return count;
}

std::string TruncateCodePoints(std::string_view s, size_t max_code_points) {
    const auto* data = reinterpret_cast<const uint8_t*>(s.data());
    size_t count = 0;
    size_t pos = 0;
    while (pos < s.size() && count < max_code_points) {
        uint32_t cp = 0;
        size_t step = DecodeNext(data, s.size(), pos, cp);
        pos += (step > 0 ? step : 1);
        ++count;
    }
    return std::string(s.substr(0, pos));
}

bool IsSafeHttpUrl(std::string_view url) noexcept {
    // Trim leading whitespace
    while (!url.empty() && std::isspace(static_cast<unsigned char>(url.front()))) {
        url.remove_prefix(1);
    }
    if (url.size() < 8 || url.size() > 8192) return false;

    auto starts_with_ci = [&](std::string_view prefix) {
        if (url.size() < prefix.size()) return false;
        for (size_t i = 0; i < prefix.size(); ++i) {
            if (std::tolower(static_cast<unsigned char>(url[i])) != prefix[i]) return false;
        }
        return true;
    };

    if (!starts_with_ci("https://") && !starts_with_ci("http://")) return false;
    // Reject control chars or whitespace inside URL
    for (unsigned char c : url) {
        if (c <= 0x1F || c == 0x7F) return false;
    }
    return true;
}

#ifdef _WIN32
std::wstring ToWide(std::string_view utf8_str) {
    if (utf8_str.empty()) return {};
    int needed = MultiByteToWideChar(
        CP_UTF8, 0, utf8_str.data(), static_cast<int>(utf8_str.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring result(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(
        CP_UTF8, 0, utf8_str.data(), static_cast<int>(utf8_str.size()), result.data(), needed);
    return result;
}

std::string FromWide(std::wstring_view wide_str) {
    if (wide_str.empty()) return {};
    int needed = WideCharToMultiByte(
        CP_UTF8, 0, wide_str.data(), static_cast<int>(wide_str.size()),
        nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string result(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(
        CP_UTF8, 0, wide_str.data(), static_cast<int>(wide_str.size()),
        result.data(), needed, nullptr, nullptr);
    return result;
}
#endif

}  // namespace flashask::utf8
