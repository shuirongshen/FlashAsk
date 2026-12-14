#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace flashask::utf8 {

// Returns true if `s` is strictly valid UTF-8 (no overlong encodings, surrogates, or >U+10FFFF).
bool IsValid(std::string_view s) noexcept;

// Replaces invalid byte sequences with U+FFFD (EF BF BD) so UI/JSON/SQLite never crash on corrupt input.
std::string Sanitize(std::string_view s);

// Counts trailing incomplete UTF-8 sequence bytes (0..3) at the end of a streaming buffer.
// Callers can hold back these bytes until the next network chunk arrives.
size_t TrailingIncompleteBytes(std::string_view s) noexcept;

// Counts Unicode code points in a valid UTF-8 string (used for DeepSeek citation start_index/end_index).
size_t CodePointCount(std::string_view s) noexcept;

// Truncates a UTF-8 string to at most `max_code_points` code points without splitting multi-byte sequences.
std::string TruncateCodePoints(std::string_view s, size_t max_code_points);

// Returns true if `url` uses a safe http:// or https:// scheme (blocks javascript:, file:, cmd:, etc.).
bool IsSafeHttpUrl(std::string_view url) noexcept;

#ifdef _WIN32
std::wstring ToWide(std::string_view utf8_str);
std::string FromWide(std::wstring_view wide_str);
#endif

}  // namespace flashask::utf8
