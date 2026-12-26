#include "capture/screen_capture.h"
#include "network/deepseek_protocol.h"
#include "network/sse_parser.h"
#include "platform/hotkey.h"
#include "platform/utf8.h"
#include "render/markdown_parser.h"
#include "render/math_formatter.h"
#include "render/math_layout.h"
#include "security/credential_store.h"
#include "storage/database.h"

#include <nlohmann/json.hpp>
#include <sqlite3.h>

#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

using namespace flashask;

namespace {

int g_passed = 0;
int g_failed = 0;

#define EXPECT_TRUE(expr)                                                     \
    do {                                                                      \
        if (!(expr)) {                                                        \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " -> "   \
                      << #expr << "\n";                                       \
            ++g_failed;                                                       \
            return;                                                           \
        }                                                                     \
    } while (0)

#define EXPECT_EQ(a, b)                                                       \
    do {                                                                      \
        if (!((a) == (b))) {                                                  \
            std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " -> "   \
                      << #a << " != " << #b << "\n";                          \
            ++g_failed;                                                       \
            return;                                                           \
        }                                                                     \
    } while (0)

void RunTest(const char* name, void (*fn)()) {
    int before_fail = g_failed;
    fn();
    if (g_failed == before_fail) {
        ++g_passed;
        std::cout << "[PASS] " << name << "\n";
    }
}

void TestUtf8AndUrlSafety() {
    EXPECT_TRUE(utf8::IsValid("Hello 世界 🚀"));
    EXPECT_TRUE(!utf8::IsValid(std::string("\xFF\xFE", 2)));
    EXPECT_TRUE(!utf8::IsValid(std::string("\xED\xA0\x80", 3)));  // UTF-16 surrogate

    std::string bad = "abc";
    bad.push_back(static_cast<char>(0xC3));
    bad.push_back('x');
    std::string clean = utf8::Sanitize(bad);
    EXPECT_TRUE(utf8::IsValid(clean));

    std::string partial_cn = "hi\xE4\xB8";
    EXPECT_EQ(utf8::TrailingIncompleteBytes(partial_cn), size_t{2});
    EXPECT_EQ(utf8::CodePointCount("你好世界"), size_t{4});
    EXPECT_EQ(utf8::TruncateCodePoints("你好世界", 2), std::string("你好"));

    EXPECT_TRUE(utf8::IsSafeHttpUrl("https://api.deepseek.com/"));
    EXPECT_TRUE(utf8::IsSafeHttpUrl("http://example.com/a?b=1"));
    EXPECT_TRUE(!utf8::IsSafeHttpUrl("javascript:alert(1)"));
    EXPECT_TRUE(!utf8::IsSafeHttpUrl("file:///C:/Windows/win.ini"));
    EXPECT_TRUE(!utf8::IsSafeHttpUrl("cmd://calc"));
}

void TestSseParserFragmentationAndUtf8() {
    std::vector<network::SseEvent> events;
    network::SseParser parser([&](const network::SseEvent& ev) {
        events.push_back(ev);
    });

    std::string wire =
        ": keep-alive\r\n"
        "\r\n"
        "data: {\"choices\":[{\"delta\":{\"content\":\"你好\"}}]}\r\n"
        "\r\n"
        "data: {\"choices\":[{\"delta\":{\"content\":\"世界\"}}]}\n\n"
        "data: [DONE]\n\n";

    for (size_t i = 0; i < wire.size(); ++i) {
        parser.Feed(std::string_view(&wire[i], 1));
    }
    parser.Flush();

    EXPECT_EQ(events.size(), size_t{3});
    EXPECT_EQ(parser.malformed_utf8_chunks(), size_t{0});
    EXPECT_EQ(events[2].data, std::string("[DONE]"));

    auto d1 = network::ParseStreamChunk(events[0].data);
    auto d2 = network::ParseStreamChunk(events[1].data);
    auto d3 = network::ParseStreamChunk(events[2].data);
    EXPECT_EQ(d1.content_delta, std::string("你好"));
    EXPECT_EQ(d2.content_delta, std::string("世界"));
    EXPECT_TRUE(d3.is_done);
}

void TestSseAbnormalTerminationAndCorruptJson() {
    std::vector<network::SseEvent> events;
    network::SseParser parser([&](const network::SseEvent& ev) {
        events.push_back(ev);
    });

    std::string raw = "data: {\"broken\": ";
    raw.push_back(static_cast<char>(0xFF));
    parser.Feed(raw);
    parser.Flush();

    EXPECT_EQ(events.size(), size_t{1});
    EXPECT_TRUE(parser.malformed_utf8_chunks() >= 1);
    auto d = network::ParseStreamChunk(events[0].data);
    EXPECT_TRUE(!d.parse_error.empty());
}

void TestDeepSeekProtocolRequestAndRoundTrip() {
    std::vector<Message> hist;

    Message u1;
    u1.role = MessageRole::User;
    u1.content = "为什么报错？";
    ImageAttachment img;
    img.mime_type = "image/png";
    img.base64_data = "iVBORw0KGgo=";
    u1.images.push_back(img);
    hist.push_back(u1);

    Message a1;
    a1.role = MessageRole::Assistant;
    a1.reasoning_content = "先看截图中的报错信息";
    a1.content = "这是一个编译错误。";
    a1.server_tool_calls_json = R"([{"index":0,"id":"srvtoolu_1","kind":"read_link","signature":"abc"}])";
    hist.push_back(a1);

    Message u2;
    u2.role = MessageRole::User;
    u2.content = "如何修复？";
    hist.push_back(u2);

    network::ChatRequestOptions opts;
    opts.thinking_enabled = true;
    opts.web_search_enabled = true;

    std::string body = network::BuildChatRequestJson(hist, opts);
    auto j = nlohmann::json::parse(body);

    EXPECT_EQ(std::string(network::kDeepSeekHost), std::string("api.deepseek.com"));
    EXPECT_EQ(network::kDeepSeekPort, uint16_t{443});
    EXPECT_EQ(std::string(network::kDeepSeekChatPath), std::string("/chat/completions"));
    EXPECT_EQ(j["model"].get<std::string>(), std::string("deepseek-flash"));
    EXPECT_EQ(j["stream"].get<bool>(), true);
    EXPECT_EQ(j["stream_options"]["include_usage"].get<bool>(), true);
    EXPECT_EQ(j["thinking"]["type"].get<std::string>(), std::string("enabled"));
    EXPECT_EQ(j["tools"].size(), size_t{2});
    EXPECT_EQ(j["tools"][0]["type"].get<std::string>(), std::string("deepseek_web_search"));
    EXPECT_EQ(j["tools"][1]["type"].get<std::string>(), std::string("deepseek_read_url"));

    EXPECT_TRUE(!j.contains("temperature"));
    EXPECT_TRUE(!j.contains("top_p"));

    EXPECT_TRUE(j["messages"][0]["content"].is_array());
    EXPECT_EQ(j["messages"][0]["content"][1]["type"].get<std::string>(), std::string("image_url"));
    EXPECT_EQ(j["messages"][0]["content"][1]["image_url"]["detail"].get<std::string>(), std::string("original"));

    EXPECT_EQ(j["messages"][1]["reasoning_content"].get<std::string>(), std::string("先看截图中的报错信息"));
    EXPECT_EQ(j["messages"][1]["server_tool_calls"][0]["signature"].get<std::string>(), std::string("abc"));

    Message stopped;
    stopped.role = MessageRole::Assistant;
    stopped.status = MessageStatus::Aborted;
    stopped.reasoning_content = "只有思考，没有回答";
    const auto without_tools = nlohmann::json::parse(network::BuildChatRequestJson({u1, a1, stopped, u2}, {}));
    EXPECT_TRUE(!without_tools.contains("tools"));
    EXPECT_EQ(without_tools["messages"].size(), size_t{3});
    EXPECT_TRUE(!without_tools["messages"][1].contains("reasoning_content"));
    EXPECT_EQ(without_tools["messages"][1]["server_tool_calls"], j["messages"][1]["server_tool_calls"]);
    EXPECT_EQ(without_tools["messages"][2]["content"].get<std::string>(), u2.content);

    // With tools, reasoning from every prior turn is preserved even if the
    // previous reply made no tool calls or the current turn disables thinking.
    Message no_calls = a1;
    no_calls.server_tool_calls_json.clear();
    auto tools_without_thinking = opts;
    tools_without_thinking.thinking_enabled = false;
    const auto with_tools = nlohmann::json::parse(
        network::BuildChatRequestJson({u1, no_calls, u2}, tools_without_thinking));
    EXPECT_EQ(with_tools["messages"][1]["reasoning_content"].get<std::string>(), no_calls.reasoning_content);

    const ImageAttachment large{"image/png", "QUJD", 1920, 1080, 3};
    const ImageAttachment small{"image/png", "REVG", 320, 180, 3};
    Message older = u1;
    older.images = {large, small};
    older.load_images = [large, small] { return std::vector<ImageAttachment>{large, small}; };
    for (auto& attachment : older.images) attachment.base64_data.clear();
    Message recent = u1;
    recent.images = {large};
    const std::vector<Message> history{older, a1, recent, a1, recent, a1, u2};
    auto low_detail = opts;
    low_detail.low_detail_history_images = true;
    const auto economy = nlohmann::json::parse(network::BuildChatRequestJson(history, low_detail));
    const auto standard = nlohmann::json::parse(network::BuildChatRequestJson(history, opts));
    EXPECT_EQ(economy["messages"].size(), standard["messages"].size());
    EXPECT_EQ(economy["messages"][0]["content"][1]["image_url"]["detail"].get<std::string>(), std::string("low"));
    EXPECT_EQ(economy["messages"][0]["content"][2]["image_url"]["detail"].get<std::string>(), std::string("original"));
    EXPECT_EQ(economy["messages"][0]["content"][1]["image_url"]["url"],
              standard["messages"][0]["content"][1]["image_url"]["url"]);
    for (size_t i = 1; i < history.size(); ++i) EXPECT_EQ(economy["messages"][i], standard["messages"][i]);
    EXPECT_EQ(network::BuildChatRequestJson({older, a1, recent, u2}, low_detail),
              network::BuildChatRequestJson({older, a1, recent, u2}, opts));

    std::string final_chunk = R"({
        "choices": [{
            "finish_reason": "stop",
            "delta": {
                "content": "",
                "annotations": [{
                    "type": "url_citation",
                    "url_citation": {
                        "url": "https://api-docs.deepseek.com/",
                        "title": "DeepSeek Docs",
                        "start_index": 0,
                        "end_index": 10
                    }
                }],
                "server_tool_calls": [{"index": 0, "kind": "search"}]
            }
        }],
        "usage": {
            "prompt_tokens": 100,
            "completion_tokens": 50,
            "total_tokens": 150,
            "prompt_cache_hit_tokens": 60,
            "prompt_cache_miss_tokens": 40,
            "completion_tokens_details": {"reasoning_tokens": 20},
            "server_tool_use": {"tool_search": 1, "tool_fetch": 2}
        }
    })";
    auto parsed = network::ParseStreamChunk(final_chunk);
    EXPECT_EQ(parsed.finish_reason, std::string("stop"));
    EXPECT_EQ(parsed.citations.size(), size_t{1});
    EXPECT_EQ(parsed.citations[0].url, std::string("https://api-docs.deepseek.com/"));
    EXPECT_TRUE(parsed.usage.has_value());
    EXPECT_EQ(parsed.usage->total_tokens, int64_t{150});
    EXPECT_EQ(parsed.usage->reasoning_tokens, int64_t{20});
    EXPECT_EQ(parsed.usage->tool_search_count, int64_t{1});
    EXPECT_EQ(parsed.usage->tool_fetch_count, int64_t{2});
}

void TestDeepSeekErrorCodes() {
    auto e401 = network::ParseApiError(401, R"({"error":{"message":"Invalid key"}})");
    EXPECT_EQ(e401.http_status, 401);
    EXPECT_TRUE(!e401.retryable);
    EXPECT_TRUE(e401.user_friendly_message.find("401") != std::string::npos);

    auto e402 = network::ParseApiError(402, R"({"error":{"message":"Insufficient Balance"}})");
    EXPECT_EQ(e402.http_status, 402);
    EXPECT_TRUE(e402.user_friendly_message.find("402") != std::string::npos);

    auto e429 = network::ParseApiError(429, "");
    EXPECT_TRUE(e429.retryable);

    auto e503 = network::ParseApiError(503, "");
    EXPECT_TRUE(e503.retryable);

    auto e0 = network::ParseApiError(0, "");
    EXPECT_TRUE(e0.retryable);
}

void TestMarkdownAndMathParser() {
    std::string md =
        "# 标题一\n\n"
        "这是 **粗体**、*斜体*、`行内代码`、$E=mc^2$ 以及 [安全链接](https://example.com) 和 [恶意](javascript:alert(1))。\n\n"
        "- 无序项\n"
        "1. 有序项\n\n"
        "> 引用内容\n\n"
        "| 指标 | 目标 |\n"
        "| --- | --- |\n"
        "| 内存 | <10MB |\n\n"
        "```cpp\nint x = 1;\n```\n\n"
        "$$\n\\frac{\\alpha + \\beta}{\\sqrt{x^2 + 1}}\n$$\n";

    auto doc = render::ParseMarkdown(md);
    EXPECT_TRUE(doc.blocks.size() >= 8);
    EXPECT_EQ(doc.blocks[0].type, render::BlockType::Heading);
    EXPECT_EQ(doc.blocks[0].heading_level, 1);

    bool found_safe_link = false;
    bool found_unsafe_link = false;
    for (const auto& sp : doc.blocks[1].spans) {
        if (sp.type == render::InlineSpanType::Link) {
            if (sp.url == "https://example.com") found_safe_link = true;
            if (sp.url.find("javascript:") != std::string::npos) found_unsafe_link = true;
        }
    }
    EXPECT_TRUE(found_safe_link);
    EXPECT_TRUE(!found_unsafe_link);

    const auto steps = render::ParseMarkdown("步骤如下：\n1. 打开文件\n2. 保存文件");
    EXPECT_EQ(steps.blocks.size(), 3u);
    if (steps.blocks.size() == 3) {
        EXPECT_EQ(steps.blocks[0].type, render::BlockType::Paragraph);
        EXPECT_EQ(steps.blocks[1].type, render::BlockType::OrderedListItem);
        EXPECT_EQ(steps.blocks[1].list_number, 1);
        EXPECT_EQ(steps.blocks[2].type, render::BlockType::OrderedListItem);
        EXPECT_EQ(steps.blocks[2].list_number, 2);
    }

    auto m1 = render::FormatLatexToUnicode(R"(\frac{\alpha + \beta}{\sqrt{x^2 + 1}})");
    EXPECT_TRUE(m1.display_text.find("α") != std::string::npos);
    EXPECT_TRUE(m1.display_text.find("√(") != std::string::npos);
    EXPECT_TRUE(!m1.is_fallback);

    auto m2 = render::FormatLatexToUnicode(R"(\begin{pmatrix} 1 & 2 \\ 3 & 4 \end{pmatrix})");
    EXPECT_TRUE(m2.is_fallback);
}

void TestSqliteDatabaseAndCorruptionRecovery() {
    std::filesystem::path tmp = std::filesystem::temp_directory_path() / "flashask_unit_test.db";
    std::error_code ec;
    std::filesystem::remove(tmp, ec);

    {
        storage::Database db;
        std::string err;
        EXPECT_TRUE(db.Open(tmp.string(), &err));
        EXPECT_EQ(db.GetSchemaVersion(), 1);

        // Fresh install default: auto_capture_enabled MUST be true
        auto defaults = db.LoadSettings();
        EXPECT_EQ(defaults.auto_capture_enabled, true);
        EXPECT_EQ(defaults.low_detail_history_images, false);
        EXPECT_EQ(defaults.capture_notice_shown, false);

        int64_t cid1 = db.CreateConversation("第一个对话");
        int64_t cid2 = db.CreateConversation("C++ 性能优化");
        EXPECT_TRUE(cid1 > 0 && cid2 > 0);

        Message m1;
        m1.conversation_id = cid1;
        m1.role = MessageRole::User;
        m1.content = "你好 DeepSeek";
        m1.images = {{"image/png", "QUJD", 640, 360, 3}, {"image/jpeg", "REVG", 100, 120, 3}};
        m1.id = db.InsertMessage(m1);
        EXPECT_TRUE(m1.id > 0);

        Message m2;
        m2.conversation_id = cid1;
        m2.role = MessageRole::Assistant;
        m2.content = "部分输出...";
        m2.status = MessageStatus::Streaming;
        m2.id = db.InsertMessage(m2);

        int recovered = db.RecoverInterruptedStreams();
        EXPECT_EQ(recovered, 1);

        auto msgs = db.GetMessages(cid1);
        EXPECT_EQ(msgs.size(), size_t{2});
        EXPECT_EQ(msgs[1].status, MessageStatus::Aborted);
        auto deferred = db.GetRecentMessages(cid1, 200, true);
        EXPECT_TRUE(deferred[0].load_images && deferred[0].images.size() == 2);
        EXPECT_TRUE(deferred[0].images[1].base64_data.empty());
        EXPECT_EQ(deferred[0].images[0].width, 640);
        const auto original = network::BuildChatRequestJson(msgs, {});
        EXPECT_TRUE(!original.empty());
        EXPECT_EQ(network::BuildChatRequestJson(deferred, {}), original);
        std::atomic<bool> cancelled{true};
        EXPECT_TRUE(network::BuildChatRequestJson(deferred, {}, &cancelled).empty());
        db.DeferImages(msgs[0]);
        EXPECT_TRUE(msgs[0].images.front().base64_data.empty());
        EXPECT_EQ(network::BuildChatRequestJson(msgs, {}), original);

        auto page = db.ListConversations(1, 0);
        EXPECT_EQ(page.size(), size_t{1});
        auto search = db.SearchConversations("DeepSeek", 10);
        EXPECT_EQ(search.size(), size_t{1});
        EXPECT_EQ(search[0].id, cid1);

        // Verify toggling auto_capture_enabled OFF is persisted across restarts
        AppSettings s;
        s.dark_theme = true;
        s.thinking_enabled = true;
        s.auto_capture_enabled = false;
        s.low_detail_history_images = true;
        s.capture_notice_shown = true;
        s.window_width = 720;
        EXPECT_TRUE(db.SaveSettings(s));
        auto loaded = db.LoadSettings();
        EXPECT_EQ(loaded.dark_theme, true);
        EXPECT_EQ(loaded.thinking_enabled, true);
        EXPECT_EQ(loaded.auto_capture_enabled, false);
        EXPECT_EQ(loaded.low_detail_history_images, true);
        EXPECT_EQ(loaded.capture_notice_shown, true);
        EXPECT_EQ(loaded.window_width, 720);

        db.ShrinkMemory();
        db.Close();
        // An in-flight request owns the reader even after the main window closes.
        EXPECT_EQ(network::BuildChatRequestJson(deferred, {}), original);
        EXPECT_TRUE(db.Open(tmp.string()));
        EXPECT_TRUE(db.DeleteMessage(m1.id));
        EXPECT_TRUE(network::BuildChatRequestJson(deferred, {}).empty());
    }

    // Corrupt DB file and verify auto-quarantine + recovery
    {
        std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
        ofs << "NOT A VALID SQLITE DATABASE FILE CORRUPT DATA 1234567890";
    }
    {
        storage::Database db;
        std::string err;
        EXPECT_TRUE(db.Open(tmp.string(), &err));
        EXPECT_EQ(db.GetSchemaVersion(), 1);
        EXPECT_EQ(db.ListConversations(10, 0).size(), size_t{0});
        db.Close();
    }

    // Avoid converting unrelated Windows temp filenames to the local code page.
    std::filesystem::remove(tmp, ec);
    const auto backup_prefix = (tmp.filename() += ".corrupt.").native();
    for (const auto& entry : std::filesystem::directory_iterator(tmp.parent_path(), ec)) {
        if (entry.path().filename().native().starts_with(backup_prefix)) {
            std::filesystem::remove(entry.path(), ec);
        }
    }
}

void TestAutoCaptureAsyncStateMachine() {
    capture::PendingCaptureState st;
    EXPECT_TRUE(!st.HasAnyAttachment());

    // 1. User wakes via Alt+Space -> async encode starts
    uint64_t g1 = st.BeginAsyncCapture(2560, 1440);
    EXPECT_TRUE(st.IsEncoding());
    EXPECT_TRUE(st.HasAnyAttachment());
    EXPECT_TRUE(!st.HasReadyImage());

    // 2. User types "为什么报错？" and presses Enter BEFORE encoding finishes -> MUST WAIT, not drop!
    EXPECT_TRUE(st.RequestSendWaitIfEncoding());
    EXPECT_TRUE(st.IsSendWaiting());

    // 3. Background WIC encoder finishes -> triggers deferred Send immediately with encoded image
    ImageAttachment img1{"image/png", "AAAA", 1920, 1080, 12345};
    bool should_send = st.CompleteAsyncCapture(g1, img1);
    EXPECT_TRUE(should_send);
    EXPECT_TRUE(!st.IsEncoding());
    EXPECT_TRUE(st.HasReadyImage());

    auto taken = st.TakeReadyImage();
    EXPECT_TRUE(taken.has_value());
    EXPECT_EQ(taken->base64_data, std::string("AAAA"));
    EXPECT_TRUE(!st.HasAnyAttachment());

    // 4. Next wake replaces any leftover screenshot; stale completion from old gen is ignored
    ImageAttachment leftover{"image/png", "OLD", 1280, 720, 500};
    st.SetReadyImage(leftover);
    uint64_t g2 = st.BeginAsyncCapture(1920, 1080);
    EXPECT_TRUE(!st.HasReadyImage());  // Old screenshot immediately replaced
    EXPECT_TRUE(!st.CompleteAsyncCapture(g1, img1));  // Stale gen ignored
    EXPECT_TRUE(st.IsEncoding());

    // 5. User turns OFF screenshot toggle while encoding -> immediately clears & cancels wait
    EXPECT_TRUE(st.RequestSendWaitIfEncoding());
    st.Clear();
    EXPECT_TRUE(!st.HasAnyAttachment());
    EXPECT_TRUE(!st.IsEncoding());
    EXPECT_TRUE(!st.IsSendWaiting());
    EXPECT_TRUE(!st.CompleteAsyncCapture(g2, img1));  // Cancelled gen ignored
    EXPECT_TRUE(!st.HasAnyAttachment());

    // 6. Multi-image append, individual remove, cap at kMaxImages, and TakeReadyImages
    for (size_t i = 0; i < capture::PendingCaptureState::kMaxImages; ++i) {
        ImageAttachment extra{"image/png", "IMG_" + std::to_string(i), 800, 600, 1000};
        EXPECT_TRUE(st.AddReadyImage(extra));
    }
    EXPECT_EQ(st.ImageCount(), capture::PendingCaptureState::kMaxImages);
    ImageAttachment overflow{"image/png", "EXTRA", 800, 600, 1000};
    EXPECT_TRUE(!st.AddReadyImage(overflow));  // Capped at kMaxImages
    st.RemoveReadyImage(1);
    EXPECT_EQ(st.ImageCount(), capture::PendingCaptureState::kMaxImages - 1);
    auto all_imgs = st.TakeReadyImages();
    EXPECT_EQ(all_imgs.size(), capture::PendingCaptureState::kMaxImages - 1);
    EXPECT_TRUE(!st.HasAnyAttachment());
}

void TestCaptureFailuresAndOwnership() {
    capture::PendingCaptureState state;
    const ImageAttachment manual{"image/png", "clipboard", 100, 100, 4};
    const ImageAttachment automatic{"image/png", "screen", 200, 100, 5};
    EXPECT_TRUE(state.AddReadyImage(manual));
    auto first = state.BeginAsyncCapture(200,100);
    EXPECT_TRUE(state.RequestSendWaitIfEncoding());
    EXPECT_TRUE(!state.CompleteAsyncCapture(first, std::nullopt));
    EXPECT_TRUE(!state.IsSendWaiting() && !state.HasAutoCapture());
    EXPECT_EQ(state.FirstReadyImage()->base64_data, manual.base64_data);
    EXPECT_TRUE(!state.CompleteAsyncCapture(first, automatic));
    EXPECT_EQ(state.ImageCount(), size_t{1});

    auto second = state.BeginAsyncCapture(200,100);
    EXPECT_TRUE(state.RequestSendWaitIfEncoding());
    for (int i=0; i<4; ++i) EXPECT_TRUE(state.AddReadyImage(manual));
    EXPECT_TRUE(!state.IsSendWaiting() && !state.AddReadyImage(manual));
    EXPECT_TRUE(!state.CompleteAsyncCapture(second, automatic));
    EXPECT_EQ(state.ImageCount(), size_t{6});
    EXPECT_EQ(state.FirstReadyImage()->base64_data, automatic.base64_data);
    state.CancelAutoCapture();
    EXPECT_EQ(state.ImageCount(), size_t{5});
    EXPECT_TRUE(state.AddReadyImage(manual));
    EXPECT_EQ(state.BeginAsyncCapture(200,100), uint64_t{0});
    EXPECT_TRUE(!state.IsEncoding() && !state.HasAutoCapture());
    EXPECT_EQ(state.ImageCount(), size_t{6});
    for (const auto& image : state.ReadyImages()) EXPECT_EQ(image.base64_data, manual.base64_data);
}

void TestStreamOutcome() {
    auto success = [](std::string_view bytes) {
        network::StreamOutcome outcome;
        network::SseParser parser([&](const auto& event) {
            outcome.Observe(network::ParseStreamChunk(event.data));
        });
        for (auto c : bytes) parser.Feed(std::string_view(&c,1));
        parser.Flush();
        return !outcome.Failure(false, parser.malformed_utf8_chunks() != 0);
    };
    const std::string partial = "data: {\"choices\":[{\"delta\":{\"content\":\"中文\"}}]}\n\n";
    EXPECT_TRUE(success(partial + "data: [DONE]\n\n"));
    EXPECT_TRUE(!success(partial));
    EXPECT_TRUE(!success(partial + "data: {bad}\n\ndata: [DONE]\n\n"));
    EXPECT_TRUE(!success(partial + "data: {\"error\":{\"message\":\"failed\"}}\n\ndata: [DONE]\n\n"));
    EXPECT_TRUE(!success(partial + "data: {\"choices\":[{\"finish_reason\":\"length\"}]}\n\ndata: [DONE]\n\n"));
}

void TestRecentMessagesAndTransientDbError() {
    storage::Database db;
    EXPECT_TRUE(db.Open(":memory:"));
    auto id = db.CreateConversation("长对话");
    Message m;
    m.conversation_id = id;
    for (int i=0;i<207;++i) {
        m.content = std::to_string(i);
        EXPECT_TRUE(db.InsertMessage(m) > 0);
    }
    auto recent = db.GetRecentMessages(id, 200);
    EXPECT_EQ(recent.size(), size_t{200});
    EXPECT_EQ(recent.front().content, std::string("7"));
    EXPECT_EQ(recent.back().content, std::string("206"));
    db.Close();

    // A valid database with a schema name collision must never be quarantined.
    auto tmp = std::filesystem::temp_directory_path() / "flashask_unit_test_schema.db";
    std::error_code ec;
    EXPECT_TRUE(!std::filesystem::exists(tmp));
    sqlite3* raw = nullptr;
    EXPECT_EQ(sqlite3_open(tmp.string().c_str(), &raw), SQLITE_OK);
    EXPECT_EQ(sqlite3_exec(raw, "CREATE TABLE conversations(id INTEGER);", nullptr,nullptr,nullptr), SQLITE_OK);
    sqlite3_close(raw);
    EXPECT_TRUE(!db.Open(tmp.string()));
    EXPECT_TRUE(std::filesystem::exists(tmp));
    std::filesystem::remove(tmp,ec);
}

void TestCaptureHelpersAndHotkeyAndMasking() {
    const uint8_t sample[] = {'H', 'i', '!'};
    EXPECT_EQ(capture::Base64Encode(sample, 3), std::string("SGkh"));
    auto dec = capture::Base64Decode("SGkh");
    EXPECT_EQ(dec.size(), size_t{3});
    EXPECT_EQ(dec[0], uint8_t{'H'});
    EXPECT_EQ(dec[2], uint8_t{'!'});

    auto d1 = capture::ComputeFitDimensions(3840, 2160, 1920);
    EXPECT_EQ(d1.width, 1920);
    EXPECT_EQ(d1.height, 1080);

    auto d2 = capture::ComputeFitDimensions(1280, 720, 1920);
    EXPECT_EQ(d2.width, 1280);
    EXPECT_EQ(d2.height, 720);

    platform::HotkeySpec hk{0x0001, 0x20};
    EXPECT_EQ(platform::FormatHotkey(hk), std::string("Alt + Space"));

    EXPECT_EQ(security::CredentialStore::MaskKeyForDisplay("sk-1234567890abcdef"),
              std::string("sk-1••••••••cdef"));
    EXPECT_EQ(network::GenerateLocalTitle("  第一行\n第二行  ", 10), std::string("第一行 第二行"));
}


void Test2DMathLayoutAst() {
    // 1. Integration-by-parts equation with fractions, integrals, scripts, and \left[...\right]
    auto ast = render::ParseLatexMath(
        R"(\int e^{2x} \cos(3x)\, dx = \frac{1}{2}e^{2x}\cos(3x) + \frac{3}{2}\left[\frac{1}{2}e^{2x}\sin(3x) - \frac{3}{2}\int e^{2x}\cos(3x)\, dx\right])");
    EXPECT_EQ(ast.type, render::MathNodeType::Row);
    EXPECT_TRUE(render::Needs2DMathLayout(ast));

    bool found_frac = false;
    bool found_delim = false;
    bool found_large_op = false;
    bool found_script = false;
    for (const auto& ch : ast.children) {
        if (ch.type == render::MathNodeType::Fraction) found_frac = true;
        if (ch.type == render::MathNodeType::Delimited) {
            found_delim = true;
            EXPECT_EQ(ch.left_delim, std::string("["));
            EXPECT_EQ(ch.right_delim, std::string("]"));
        }
        if (ch.type == render::MathNodeType::Text && ch.style == render::MathTextStyle::LargeOp) {
            found_large_op = true;
        }
        if (ch.type == render::MathNodeType::Script) found_script = true;
    }
    EXPECT_TRUE(found_frac);
    EXPECT_TRUE(found_delim);
    EXPECT_TRUE(found_large_op);
    EXPECT_TRUE(found_script);

    // 2. Nth-root radical & summation limits
    auto root = render::ParseLatexMath(R"(\sqrt[3]{x^2 + 1})");
    EXPECT_EQ(root.type, render::MathNodeType::Sqrt);
    EXPECT_TRUE(root.first != nullptr);
    EXPECT_TRUE(root.second != nullptr);

    auto sum = render::ParseLatexMath(R"(\sum_{i=1}^{n} \frac{1}{i^2})");
    EXPECT_EQ(sum.type, render::MathNodeType::Row);
    EXPECT_TRUE(!sum.children.empty());
    EXPECT_EQ(sum.children[0].type, render::MathNodeType::Script);
    EXPECT_TRUE(sum.children[0].limits_above_below);

    // 3. Matrix environment
    auto mat = render::ParseLatexMath(R"(\begin{pmatrix} a & b \\ c & d \end{pmatrix})");
    EXPECT_EQ(mat.type, render::MathNodeType::Matrix);
    EXPECT_EQ(mat.left_delim, std::string("("));
    EXPECT_EQ(mat.right_delim, std::string(")"));
    EXPECT_EQ(mat.rows.size(), size_t{2});
    EXPECT_EQ(mat.rows[0].size(), size_t{2});
    EXPECT_EQ(mat.rows[1].size(), size_t{2});
}


void TestMarkdownStreamingStabilityRegression() {
    // 1. Exact v1.1.3 infinite-loop triggers: '#' without trailing space (partial streaming headings / C preprocessor)
    const char* tricky_inputs[] = {
        "#",
        "##",
        "###",
        "#######",
        "#include <windows.h>\n#define MAX_LEN 128",
        "正常文本\n##",
        "第一段\n###没有空格\n第二段",
        "99999999999999999999999999999. 超大编号不崩溃",
        "12345678901234567890. 另一条超大编号\n- 普通列表",
        "```\n未闭合代码块\n#inside_code",
        "$$\n\\frac{1}{2}\n",
        "\\[x^2 + y^2",
        "> 引用\n#",
        "| A | B |\n|---|---|\n#表后井号"
    };
    for (const char* s : tricky_inputs) {
        auto doc = render::ParseMarkdown(s);
        EXPECT_TRUE(!doc.blocks.empty());
        EXPECT_TRUE(doc.blocks.size() < 64);
    }

    // 2. Prefix-by-prefix streaming simulation (every single byte prefix, mimicking 33ms SSE frames)
    std::string full_reply =
        "### 第一步：分析报错\n\n"
        "在 `#include <vector>` 中，如果未加空格：\n"
        "## 核心原因\n"
        "1. 内存越界\n"
        "99999999999999999999. 边界编号\n\n"
        "$$\n\\int_0^\\infty e^{-x^2}\\,dx = \\frac{\\sqrt{\\pi}}{2}\n$$\n\n"
        "```cpp\n#include <iostream>\nint main() { return 0; }\n```\n";

    for (size_t len = 1; len <= full_reply.size(); ++len) {
        auto doc = render::ParseMarkdown(full_reply.substr(0, len));
        EXPECT_TRUE(doc.blocks.size() < 128);
    }

    // 3. Long reply stress (5,000+ chars across progressive streaming steps)
    std::string long_reply;
    long_reply.reserve(6000);
    for (int i = 1; i <= 40; ++i) {
        long_reply += "### 第 " + std::to_string(i) + " 节\n";
        long_reply += "这是连续长篇回答中的段落内容，包含 **加粗**、$f(x)=\\frac{x^2+" + std::to_string(i) + "}{2}$ 和 `code_var`。\n";
        long_reply += "- 要点 A\n- 要点 B\n\n";
    }
    EXPECT_TRUE(long_reply.size() > 4000);
    for (size_t step = 50; step <= long_reply.size(); step += 50) {
        auto doc = render::ParseMarkdown(long_reply.substr(0, step));
        EXPECT_TRUE(!doc.blocks.empty());
    }
}

void TestMathLayoutMalformedAndDeepNesting() {
    std::string roots;
    for (int i=0;i<1400;++i) roots += "\\sqrt";
    auto ast = render::ParseLatexMath(roots+"x");
    EXPECT_TRUE(render::Needs2DMathLayout(ast));
    std::string deep;
    for (int i=0;i<1400;++i) deep += "\\sqrt{";
    EXPECT_TRUE(!render::FormatLatexToUnicode(deep+"x"+std::string(1400,'}')).display_text.empty());
    // Incomplete / malformed streaming LaTeX must always terminate cleanly
    const char* incomplete[] = {
        "",
        "\\",
        "\\frac{1}{2",
        "\\frac{1}",
        "\\frac",
        "\\sqrt[3]{x^2 + 1",
        "\\sqrt{",
        "\\left[\\frac{1}{2}",
        "\\right]",
        "\\begin{pmatrix} a & b \\\\ c",
        "\\begin{unknown}",
        "x^{2^{3",
        "x_{i",
        "\\text{unclosed",
        "\\sum_{i=1}^{",
        "\\overline{"
    };
    for (const char* expr : incomplete) {
        auto ast = render::ParseLatexMath(expr);
        (void)ast;
    }

    // Deep nesting guard (120 nested braces & nested fractions must not stack-overflow)
    std::string deep_braces(120, '{');
    deep_braces += "x";
    deep_braces.append(120, '}');
    auto ast1 = render::ParseLatexMath(deep_braces);
    EXPECT_EQ(ast1.type, render::MathNodeType::Row);

    std::string deep_frac;
    for (int i = 0; i < 80; ++i) deep_frac += "\\frac{1}{";
    deep_frac += "x";
    deep_frac.append(80, '}');
    auto ast2 = render::ParseLatexMath(deep_frac);
    (void)ast2;

    // Prefix-by-prefix streaming of a real 2D equation
    std::string eq = R"(\int e^{2x}\cos(3x)\,dx = \frac{1}{2}e^{2x}\cos(3x) + \frac{3}{2}\left[\frac{1}{2}e^{2x}\sin(3x)\right])";
    for (size_t len = 1; len <= eq.size(); ++len) {
        auto ast = render::ParseLatexMath(eq.substr(0, len));
        (void)ast;
    }
}

void TestDeepSeekProtocolNullJsonFields() {
    // DeepSeek SSE chunks frequently emit JSON null for optional fields (content, reasoning_content, citation title/indices, usage subfields)
    std::string null_chunk = R"({
        "choices": [{
            "finish_reason": null,
            "delta": {
                "content": null,
                "reasoning_content": null,
                "annotations": [{
                    "type": "url_citation",
                    "url_citation": {
                        "url": "https://example.com/doc",
                        "title": null,
                        "start_index": null,
                        "end_index": null
                    }
                }]
            }
        }],
        "usage": {
            "prompt_tokens": 10,
            "completion_tokens": null,
            "total_tokens": 10,
            "prompt_cache_hit_tokens": null,
            "prompt_cache_miss_tokens": null,
            "completion_tokens_details": {"reasoning_tokens": null},
            "server_tool_use": {"tool_search": null, "tool_fetch": null}
        }
    })";
    auto parsed = network::ParseStreamChunk(null_chunk);
    EXPECT_TRUE(parsed.parse_error.empty());
    EXPECT_EQ(parsed.content_delta, std::string(""));
    EXPECT_EQ(parsed.reasoning_delta, std::string(""));
    EXPECT_EQ(parsed.citations.size(), size_t{1});
    EXPECT_EQ(parsed.citations[0].url, std::string("https://example.com/doc"));
    EXPECT_EQ(parsed.citations[0].title, std::string(""));
    EXPECT_EQ(parsed.citations[0].start_index, -1);
    EXPECT_TRUE(parsed.usage.has_value());
    EXPECT_EQ(parsed.usage->prompt_tokens, int64_t{10});
    EXPECT_EQ(parsed.usage->completion_tokens, int64_t{0});
    EXPECT_EQ(parsed.usage->reasoning_tokens, int64_t{0});

    // Error body with null message
    auto err = network::ParseApiError(500, R"({"error":{"message":null}})");
    EXPECT_EQ(err.http_status, 500);
    EXPECT_TRUE(err.retryable);
}

}  // namespace

int main() {
    std::cout << "=== FlashAsk Automated Unit Tests ===\n";
    RunTest("UTF-8 Validation & URL Safety", TestUtf8AndUrlSafety);
    RunTest("SSE Fragmentation & Split UTF-8", TestSseParserFragmentationAndUtf8);
    RunTest("SSE Abnormal Termination & Corrupt JSON", TestSseAbnormalTerminationAndCorruptJson);
    RunTest("DeepSeek V4.1 Flash Protocol & Multi-turn Round-trip", TestDeepSeekProtocolRequestAndRoundTrip);
    RunTest("DeepSeek HTTP Error Mapping", TestDeepSeekErrorCodes);
    RunTest("Markdown & LaTeX Math Parser", TestMarkdownAndMathParser);
    RunTest("2D LaTeX Math AST Engine", Test2DMathLayoutAst);
    RunTest("SQLite Migrations, Search & Corruption Recovery", TestSqliteDatabaseAndCorruptionRecovery);
    RunTest("Attachment ownership and capture failure", TestCaptureFailuresAndOwnership);
    RunTest("Stream completion and partial results", TestStreamOutcome);
    RunTest("Recent messages and failed migration", TestRecentMessagesAndTransientDbError);
    RunTest("Auto-Capture Async State Machine & Send-Wait", TestAutoCaptureAsyncStateMachine);
    RunTest("Capture Scaling, Base64, Hotkey & Key Masking", TestCaptureHelpersAndHotkeyAndMasking);
    RunTest("Markdown Streaming Stability & Infinite-Loop Regression", TestMarkdownStreamingStabilityRegression);
    RunTest("2D Math Layout Malformed & Deep Nesting Guard", TestMathLayoutMalformedAndDeepNesting);
    RunTest("DeepSeek Protocol JSON Null Field Safety", TestDeepSeekProtocolNullJsonFields);

    std::cout << "=== Summary: " << g_passed << " passed, " << g_failed << " failed ===\n";
    return g_failed == 0 ? 0 : 1;
}
