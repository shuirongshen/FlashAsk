#include "network/sse_parser.h"
#include "platform/utf8.h"

namespace flashask::network {

SseParser::SseParser(EventCallback on_event) : on_event_(std::move(on_event)) {}

void SseParser::Reset() {
    utf8_carry_.clear();
    line_buffer_.clear();
    current_event_.clear();
    current_data_.clear();
    current_id_.clear();
    has_data_ = false;
    prev_cr_ = false;
    malformed_utf8_chunks_ = 0;
}

void SseParser::Feed(std::string_view bytes) {
    if (bytes.empty()) return;

    std::string combined;
    std::string_view working;
    if (utf8_carry_.empty()) {
        working = bytes;
    } else {
        combined.reserve(utf8_carry_.size() + bytes.size());
        combined.append(utf8_carry_);
        combined.append(bytes);
        utf8_carry_.clear();
        working = combined;
    }

    size_t incomplete = utf8::TrailingIncompleteBytes(working);
    if (incomplete > 0) {
        utf8_carry_.assign(working.data() + (working.size() - incomplete), incomplete);
        working.remove_suffix(incomplete);
    }

    if (working.empty()) return;

    if (!utf8::IsValid(working)) {
        ++malformed_utf8_chunks_;
        std::string clean = utf8::Sanitize(working);
        ProcessCompleteUtf8(clean);
    } else {
        ProcessCompleteUtf8(working);
    }
}

void SseParser::Flush() {
    if (!utf8_carry_.empty()) {
        ++malformed_utf8_chunks_;
        std::string clean = utf8::Sanitize(utf8_carry_);
        utf8_carry_.clear();
        ProcessCompleteUtf8(clean);
    }
    if (!line_buffer_.empty()) {
        ProcessLine(line_buffer_);
        line_buffer_.clear();
    }
    if (has_data_) {
        DispatchEvent();
    }
}

void SseParser::ProcessCompleteUtf8(std::string_view text) {
    for (char c : text) {
        if (prev_cr_) {
            prev_cr_ = false;
            if (c == '\n') continue;  // CRLF already handled on CR
        }
        if (c == '\r') {
            prev_cr_ = true;
            ProcessLine(line_buffer_);
            line_buffer_.clear();
        } else if (c == '\n') {
            ProcessLine(line_buffer_);
            line_buffer_.clear();
        } else {
            line_buffer_.push_back(c);
        }
    }
}

void SseParser::ProcessLine(std::string_view line) {
    if (line.empty()) {
        if (has_data_) {
            DispatchEvent();
        }
        return;
    }

    // Comment / keep-alive line (e.g., ": keep-alive")
    if (line.front() == ':') {
        return;
    }

    size_t colon = line.find(':');
    std::string_view field;
    std::string_view value;
    if (colon == std::string_view::npos) {
        field = line;
    } else {
        field = line.substr(0, colon);
        value = line.substr(colon + 1);
        if (!value.empty() && value.front() == ' ') {
            value.remove_prefix(1);
        }
    }

    if (field == "data") {
        if (has_data_) {
            current_data_.push_back('\n');
        }
        current_data_.append(value);
        has_data_ = true;
    } else if (field == "event") {
        current_event_.assign(value);
    } else if (field == "id") {
        if (value.find('\0') == std::string_view::npos) {
            current_id_.assign(value);
        }
    }
}

void SseParser::DispatchEvent() {
    SseEvent ev;
    ev.event = current_event_.empty() ? "message" : std::move(current_event_);
    ev.data = std::move(current_data_);
    ev.id = current_id_;

    current_event_.clear();
    current_data_.clear();
    has_data_ = false;

    if (on_event_) {
        on_event_(ev);
    }
}

}  // namespace flashask::network
