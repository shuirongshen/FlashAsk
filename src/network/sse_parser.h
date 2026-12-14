#pragma once

#include <functional>
#include <string>
#include <string_view>

namespace flashask::network {

struct SseEvent {
    std::string event;  // defaults to "message" if omitted
    std::string data;
    std::string id;
};

// Incremental Server-Sent Events (SSE) parser compliant with WHATWG EventSource spec.
// Handles:
// - Arbitrary network chunk fragmentation (splitting lines, \r\n, or multi-byte UTF-8 sequences)
// - Multiple events coalesced into one chunk
// - Comment/keep-alive lines (": keep-alive")
// - Abnormal stream termination (Flush() delivers any buffered event)
class SseParser {
public:
    using EventCallback = std::function<void(const SseEvent&)>;

    explicit SseParser(EventCallback on_event);

    // Feed raw bytes received from WinHTTP / socket.
    void Feed(std::string_view bytes);

    // Call on EOF to flush any trailing line/event without a terminating blank line.
    void Flush();

    // Reset internal state for reuse.
    void Reset();

    size_t malformed_utf8_chunks() const noexcept { return malformed_utf8_chunks_; }

private:
    void ProcessCompleteUtf8(std::string_view text);
    void ProcessLine(std::string_view line);
    void DispatchEvent();

    EventCallback on_event_;
    std::string utf8_carry_;
    std::string line_buffer_;
    std::string current_event_;
    std::string current_data_;
    std::string current_id_;
    bool has_data_ = false;
    bool prev_cr_ = false;
    size_t malformed_utf8_chunks_ = 0;
};

}  // namespace flashask::network
