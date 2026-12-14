#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace flashask {

struct Citation {
    std::string url;
    std::string title;
    int start_index = -1;
    int end_index = -1;
};

struct ImageAttachment {
    std::string mime_type = "image/png";  // image/png or image/jpeg
    std::string base64_data;              // raw base64 (without data:... prefix)
    int width = 0;
    int height = 0;
    size_t raw_bytes = 0;
};

struct UsageStats {
    int64_t prompt_tokens = 0;
    int64_t completion_tokens = 0;
    int64_t total_tokens = 0;
    int64_t reasoning_tokens = 0;
    int64_t cache_hit_tokens = 0;
    int64_t cache_miss_tokens = 0;
    int64_t tool_search_count = 0;
    int64_t tool_fetch_count = 0;
};

enum class MessageRole {
    User,
    Assistant,
    System
};

enum class MessageStatus {
    Complete,
    Streaming,
    Aborted,
    Error
};

struct Message {
    int64_t id = 0;
    int64_t conversation_id = 0;
    MessageRole role = MessageRole::User;
    std::string content;
    std::string reasoning_content;
    // Raw JSON array of DeepSeek server_tool_calls (preserved verbatim for multi-turn round-trip).
    std::string server_tool_calls_json;
    std::vector<Citation> citations;
    std::vector<ImageAttachment> images;
    // Persisted messages may keep only dimensions and MIME types in memory.
    // The loader owns its read connection, independent of the UI lifetime.
    std::function<std::vector<ImageAttachment>()> load_images;
    UsageStats usage;
    MessageStatus status = MessageStatus::Complete;
    std::string error_message;
    int64_t created_at = 0;  // Unix epoch seconds
    bool thinking_expanded = false;
};

struct ConversationSummary {
    int64_t id = 0;
    std::string title;
    int64_t created_at = 0;
    int64_t updated_at = 0;
    int message_count = 0;
};

struct AppSettings {
    uint32_t hotkey_modifiers = 0x0001;  // MOD_ALT
    uint32_t hotkey_vk = 0x20;           // VK_SPACE
    bool dark_theme = false;
    bool follow_system_theme = true;
    bool autostart = false;
    bool thinking_enabled = false;
    bool web_search_enabled = false;
    bool low_detail_history_images = false;
    bool auto_capture_enabled = true;    // Default ON: auto-capture full screen on wake
    bool capture_notice_shown = false;   // Preserved for compatibility with earlier versions.
    int window_width = 680;
    int window_height = 480;
};

}  // namespace flashask
