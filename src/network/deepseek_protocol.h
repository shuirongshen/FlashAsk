#pragma once

#include "storage/models.h"

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace flashask::network {

inline constexpr const char* kDeepSeekHost = "api.deepseek.com";
inline constexpr uint16_t kDeepSeekPort = 443;
inline constexpr const char* kDeepSeekChatPath = "/chat/completions";
// Stable API alias. DeepSeek routes it to the current Flash model.
inline constexpr const char* kDeepSeekModel = "deepseek-flash";

struct ChatRequestOptions {
    bool thinking_enabled = false;
    bool web_search_enabled = false;
    bool low_detail_history_images = false;
};

struct StreamDelta {
    bool is_done = false;
    std::string content_delta;
    std::string reasoning_delta;
    std::string finish_reason;
    // Complete server_tool_calls JSON string (sent on final chunk when web tools used).
    std::string server_tool_calls_json;
    // Citations parsed from delta.annotations (url_citation).
    std::vector<Citation> citations;
    std::optional<UsageStats> usage;
    std::string parse_error;
};

struct StreamOutcome {
    bool done = false;
    bool invalid = false;
    bool truncated = false;

    void Observe(const StreamDelta& delta) {
        if (done) return;
        invalid |= !delta.parse_error.empty();
        truncated |= delta.finish_reason == "length" || delta.finish_reason == "content_filter" ||
                     delta.finish_reason == "insufficient_system_resource";
        done = delta.is_done;
    }
    const char* Failure(bool network_error, bool malformed_utf8) const {
        if (invalid || malformed_utf8) return "回复数据异常，内容可能不完整";
        if (truncated) return "服务端提前结束了回复，内容可能不完整";
        if (network_error || !done) return "连接中断，已保留收到的内容";
        return nullptr;
    }
};

struct ApiError {
    int http_status = 0;
    std::string code;
    std::string message;
    std::string user_friendly_message;
    bool retryable = false;
};

// Builds a Chat Completions JSON request body conforming to DeepSeek V4.1 Flash official API docs:
// - model: "deepseek-flash"
// - thinking: {"type": "enabled" | "disabled"} (uses official default effort; no temperature/top_p exposed)
// - tools: [{"type": "deepseek_web_search"}, {"type": "deepseek_read_url"}] when web_search_enabled
// - stream: true, stream_options: {"include_usage": true}
// - Sends previous reasoning when tools are declared, and preserves server_tool_calls for link context
// - Uses original image detail by default. The optional setting lowers detail for older large images.
// Returns an empty body on cancellation or if persisted images cannot be restored.
std::string BuildChatRequestJson(const std::vector<Message>& history,
                                 const ChatRequestOptions& options,
                                 const std::atomic<bool>* cancelled = nullptr);

// Parses one SSE data payload (either "[DONE]" or JSON chat.completion.chunk).
StreamDelta ParseStreamChunk(std::string_view sse_data);

// Parses a DeepSeek HTTP error response body and maps HTTP status codes (400/401/402/408/413/422/429/500/503/504)
// to clear, actionable user-facing messages.
ApiError ParseApiError(int http_status, std::string_view response_body);

// Generates a concise conversation title locally from the first user message (no extra AI API call).
std::string GenerateLocalTitle(std::string_view first_user_message, size_t max_chars = 28);

}  // namespace flashask::network
