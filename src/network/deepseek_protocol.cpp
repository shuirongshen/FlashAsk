#include "network/deepseek_protocol.h"
#include "platform/utf8.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>

namespace flashask::network {

using json = nlohmann::json;

namespace {

std::string SafeJsonString(const json& obj, const char* key, const std::string& fallback = {}) {
    auto it = obj.find(key);
    if (it != obj.end() && it->is_string()) {
        return it->get<std::string>();
    }
    return fallback;
}

int SafeJsonInt(const json& obj, const char* key, int fallback = 0) {
    auto it = obj.find(key);
    if (it != obj.end() && it->is_number_integer()) {
        return it->get<int>();
    }
    return fallback;
}

int64_t SafeJsonInt64(const json& obj, const char* key, int64_t fallback = 0) {
    auto it = obj.find(key);
    if (it != obj.end() && it->is_number_integer()) {
        return it->get<int64_t>();
    }
    return fallback;
}

// Keep the two most recent image-bearing user messages sharp for follow-ups
// and comparisons. Text-only turns do not age out the screenshots.
size_t OriginalImageDetailFrom(const std::vector<Message>& history) {
    int remaining = 2;
    for (size_t i = history.size(); i > 0; --i) {
        const auto& msg = history[i - 1];
        if (msg.role == MessageRole::User && !msg.images.empty() && --remaining == 0) return i - 1;
    }
    return 0;
}

}  // namespace

std::string BuildChatRequestJson(const std::vector<Message>& history,
                                 const ChatRequestOptions& options,
                                 const std::atomic<bool>* cancelled) {
    json req;
    req["model"] = kDeepSeekModel;
    req["stream"] = true;
    req["stream_options"] = {{"include_usage", true}};
    req["thinking"] = {{"type", options.thinking_enabled ? "enabled" : "disabled"}};

    if (options.web_search_enabled) {
        req["tools"] = json::array({
            {{"type", "deepseek_web_search"}},
            {{"type", "deepseek_read_url"}}
        });
    }

    // Emit one message at a time. Only the final HTTP body scales with the
    // entire image history, not a second JSON tree of all data URLs.
    std::string body = req.dump();
    body.pop_back();
    body += R"(,"messages":[)";
    bool first = true;
    const size_t original_from = options.low_detail_history_images ? OriginalImageDetailFrom(history) : 0;
    for (size_t i = 0; i < history.size(); ++i) {
        if (cancelled && cancelled->load(std::memory_order_relaxed)) return {};
        const auto& msg = history[i];
        json jmsg;
        if (msg.role == MessageRole::System) {
            jmsg["role"] = "system";
            jmsg["content"] = utf8::Sanitize(msg.content);
        } else if (msg.role == MessageRole::User) {
            jmsg["role"] = "user";
            if (msg.images.empty()) {
                jmsg["content"] = utf8::Sanitize(msg.content);
            } else {
                json parts = json::array();
                if (!msg.content.empty()) {
                    parts.push_back({
                        {"type", "text"},
                        {"text", utf8::Sanitize(msg.content)}
                    });
                }
                std::vector<ImageAttachment> loaded;
                if (msg.load_images) {
                    loaded = msg.load_images();
                    if (loaded.size() != msg.images.size()) return {};
                }
                for (const auto& img : msg.load_images ? loaded : msg.images) {
                    if (msg.load_images && img.base64_data.empty()) return {};
                    if (img.base64_data.empty()) continue;
                    std::string mime = img.mime_type.empty() ? "image/png" : img.mime_type;
                    const bool low_detail = i < original_from && img.width > 0 && img.height > 0 &&
                                            static_cast<int64_t>(img.width) * img.height > 512LL * 512;
                    parts.push_back({
                        {"type", "image_url"},
                        {"image_url", {
                            {"url", "data:" + mime + ";base64," + img.base64_data},
                            {"detail", low_detail ? "low" : "original"}
                        }}
                    });
                }
                if (parts.empty()) {
                    parts.push_back({{"type", "text"}, {"text", ""}});
                }
                jmsg["content"] = std::move(parts);
            }
        } else {
            jmsg["role"] = "assistant";
            jmsg["content"] = utf8::Sanitize(msg.content);

            // DeepSeek ignores previous reasoning without tools. Keep it in
            // local history so it can be replayed when tools are enabled again.
            if (options.web_search_enabled && !msg.reasoning_content.empty()) {
                jmsg["reasoning_content"] = utf8::Sanitize(msg.reasoning_content);
            }

            // Per DeepSeek Web Tools docs (Chat Completions):
            // Pass server_tool_calls back unchanged so read_link signatures restore page context.
            if (!msg.server_tool_calls_json.empty()) {
                auto parsed = json::parse(msg.server_tool_calls_json, nullptr, false);
                if (!parsed.is_discarded() && parsed.is_array() && !parsed.empty()) {
                    jmsg["server_tool_calls"] = std::move(parsed);
                }
            }
            // A stopped reply may contain only reasoning.
            if (msg.content.empty() && !jmsg.contains("reasoning_content") &&
                !jmsg.contains("server_tool_calls")) continue;
        }
        if (!first) body += ',';
        first = false;
        body += jmsg.dump(-1, ' ', false, json::error_handler_t::replace);
    }

    body += "]}";
    return body;
}

StreamDelta ParseStreamChunk(std::string_view sse_data) {
    StreamDelta out;
    // Trim surrounding whitespace
    while (!sse_data.empty() && std::isspace(static_cast<unsigned char>(sse_data.front()))) {
        sse_data.remove_prefix(1);
    }
    while (!sse_data.empty() && std::isspace(static_cast<unsigned char>(sse_data.back()))) {
        sse_data.remove_suffix(1);
    }

    if (sse_data.empty()) return out;
    if (sse_data == "[DONE]") {
        out.is_done = true;
        return out;
    }

    json j = json::parse(sse_data, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        out.parse_error = "Malformed SSE JSON chunk";
        return out;
    }

    // Inline error object inside stream (rare server-side mid-stream error)
    if (j.contains("error") && j["error"].is_object()) {
        const auto& err = j["error"];
        std::string msg = SafeJsonString(err, "message", "Unknown streaming error");
        out.parse_error = msg;
        return out;
    }

    if (j.contains("choices") && j["choices"].is_array() && !j["choices"].empty()) {
        const auto& choice = j["choices"][0];
        if (choice.contains("finish_reason") && choice["finish_reason"].is_string()) {
            out.finish_reason = choice["finish_reason"].get<std::string>();
        }
        if (choice.contains("delta") && choice["delta"].is_object()) {
            const auto& delta = choice["delta"];
            if (delta.contains("content") && delta["content"].is_string()) {
                out.content_delta = delta["content"].get<std::string>();
            }
            if (delta.contains("reasoning_content") && delta["reasoning_content"].is_string()) {
                out.reasoning_delta = delta["reasoning_content"].get<std::string>();
            }
            if (delta.contains("server_tool_calls") && delta["server_tool_calls"].is_array()) {
                out.server_tool_calls_json = delta["server_tool_calls"].dump();
            }
            if (delta.contains("annotations") && delta["annotations"].is_array()) {
                for (const auto& ann : delta["annotations"]) {
                    if (!ann.is_object()) continue;
                    // Support both OpenAI/DeepSeek url_citation nested object and flat citation shape
                    Citation c;
                    if (ann.contains("url_citation") && ann["url_citation"].is_object()) {
                        const auto& uc = ann["url_citation"];
                        c.url = SafeJsonString(uc, "url");
                        c.title = SafeJsonString(uc, "title");
                        c.start_index = SafeJsonInt(uc, "start_index", -1);
                        c.end_index = SafeJsonInt(uc, "end_index", -1);
                    } else if (ann.contains("url") && ann["url"].is_string()) {
                        c.url = SafeJsonString(ann, "url");
                        c.title = SafeJsonString(ann, "title");
                        c.start_index = SafeJsonInt(ann, "start_index", -1);
                        c.end_index = SafeJsonInt(ann, "end_index", -1);
                    }
                    if (!c.url.empty() && utf8::IsSafeHttpUrl(c.url)) {
                        out.citations.push_back(std::move(c));
                    }
                }
            }
        }
    }

    if (j.contains("usage") && j["usage"].is_object()) {
        const auto& u = j["usage"];
        UsageStats stats;
        stats.prompt_tokens = SafeJsonInt64(u, "prompt_tokens", 0);
        stats.completion_tokens = SafeJsonInt64(u, "completion_tokens", 0);
        stats.total_tokens = SafeJsonInt64(u, "total_tokens", 0);
        stats.cache_hit_tokens = SafeJsonInt64(u, "prompt_cache_hit_tokens", 0);
        stats.cache_miss_tokens = SafeJsonInt64(u, "prompt_cache_miss_tokens", 0);
        if (u.contains("completion_tokens_details") && u["completion_tokens_details"].is_object()) {
            stats.reasoning_tokens = SafeJsonInt64(u["completion_tokens_details"], "reasoning_tokens", 0);
        }
        if (u.contains("server_tool_use") && u["server_tool_use"].is_object()) {
            stats.tool_search_count = SafeJsonInt64(u["server_tool_use"], "tool_search", 0);
            stats.tool_fetch_count = SafeJsonInt64(u["server_tool_use"], "tool_fetch", 0);
        }
        out.usage = stats;
    }

    return out;
}

ApiError ParseApiError(int http_status, std::string_view response_body) {
    ApiError err;
    err.http_status = http_status;

    if (!response_body.empty()) {
        auto j = json::parse(response_body, nullptr, false);
        if (!j.is_discarded() && j.is_object() && j.contains("error") && j["error"].is_object()) {
            const auto& je = j["error"];
            if (je.contains("message") && je["message"].is_string()) {
                err.message = je["message"].get<std::string>();
            }
            if (je.contains("code") && je["code"].is_string()) {
                err.code = je["code"].get<std::string>();
            } else if (je.contains("type") && je["type"].is_string()) {
                err.code = je["type"].get<std::string>();
            }
        }
    }

    switch (http_status) {
        case 400:
            err.user_friendly_message = "请求格式错误 (400)";
            break;
        case 401:
            err.user_friendly_message = "API Key 无效或未授权 (401)，请在设置中检查密钥";
            break;
        case 402:
            err.user_friendly_message = "DeepSeek 账户余额不足 (402)，请前往 platform.deepseek.com 充值";
            break;
        case 408:
            err.user_friendly_message = "请求超时 (408)，请检查网络后重试";
            err.retryable = true;
            break;
        case 413:
            err.user_friendly_message = "请求内容过大 (413)，请减少图片大小或缩短上下文";
            break;
        case 422:
            err.user_friendly_message = "请求参数无效 (422)";
            break;
        case 429:
            err.user_friendly_message = "请求过于频繁或达到并发上限 (429)，请稍后重试";
            err.retryable = true;
            break;
        case 500:
            err.user_friendly_message = "DeepSeek 服务器内部错误 (500)，请稍后重试";
            err.retryable = true;
            break;
        case 503:
            err.user_friendly_message = "DeepSeek 服务繁忙 (503)，请稍后重试";
            err.retryable = true;
            break;
        case 504:
            err.user_friendly_message = "网关超时 (504)，请稍后重试";
            err.retryable = true;
            break;
        default:
            if (http_status == 0) {
                err.user_friendly_message = "网络连接失败，请检查网络或代理设置";
                err.retryable = true;
            } else {
                err.user_friendly_message = "API 请求失败 (HTTP " + std::to_string(http_status) + ")";
                err.retryable = (http_status >= 500);
            }
            break;
    }

    if (!err.message.empty()) {
        err.user_friendly_message += "：" + err.message;
    }
    return err;
}

std::string GenerateLocalTitle(std::string_view first_user_message, size_t max_chars) {
    std::string clean = utf8::Sanitize(first_user_message);
    // Collapse newlines and leading/trailing whitespace
    std::string normalized;
    normalized.reserve(clean.size());
    bool in_ws = true;
    for (char c : clean) {
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
            if (!in_ws) {
                normalized.push_back(' ');
                in_ws = true;
            }
        } else {
            normalized.push_back(c);
            in_ws = false;
        }
    }
    while (!normalized.empty() && normalized.back() == ' ') {
        normalized.pop_back();
    }
    if (normalized.empty()) {
        return "新对话";
    }
    if (utf8::CodePointCount(normalized) <= max_chars) {
        return normalized;
    }
    return utf8::TruncateCodePoints(normalized, max_chars) + "…";
}

}  // namespace flashask::network
