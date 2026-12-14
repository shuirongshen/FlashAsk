#include "network/winhttp_client.h"
#include "network/sse_parser.h"
#include "platform/crash_log.h"
#include "platform/utf8.h"

#include <exception>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#endif

namespace flashask::network {

void WinHttpClient::StreamContext::AbortHandles() {
    cancelled.store(true, std::memory_order_release);
#ifdef _WIN32
    std::lock_guard<std::mutex> lock(handle_mutex);
    if (request_handle) {
        WinHttpCloseHandle(static_cast<HINTERNET>(request_handle));
        request_handle = nullptr;
    }
    if (connect_handle) {
        WinHttpCloseHandle(static_cast<HINTERNET>(connect_handle));
        connect_handle = nullptr;
    }
    if (session_handle) {
        WinHttpCloseHandle(static_cast<HINTERNET>(session_handle));
        session_handle = nullptr;
    }
#endif
}

WinHttpClient::~WinHttpClient() {
    Cancel();
}

void WinHttpClient::Cancel() {
    std::shared_ptr<StreamContext> ctx;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        ctx = current_ctx_;
    }
    if (ctx) {
        ctx->AbortHandles();
    }
}

bool WinHttpClient::IsActive() const noexcept {
    std::lock_guard<std::mutex> lock(state_mutex_);
    return current_ctx_ && current_ctx_->active.load(std::memory_order_acquire);
}

uint64_t WinHttpClient::StartChatStream(const std::string& api_key,
                                        std::vector<Message> history,
                                        const ChatRequestOptions& options,
                                        StreamCallbacks callbacks) {
    Cancel();

    uint64_t gen = 0;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        gen = next_gen_++;
    }

    // The UI holds its bridge lock until generation publication. Never call back inline.
    if (api_key.empty()) return 0;

    auto ctx = std::make_shared<StreamContext>();
    ctx->generation = gen;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        current_ctx_ = ctx;
    }

    try {
        std::thread([ctx, key = api_key, history = std::move(history), options, cb = std::move(callbacks)]() mutable {
            WorkerLoop(std::move(ctx), std::move(key), std::move(history), options, std::move(cb));
        }).detach();
    } catch (const std::exception& ex) {
        ctx->active.store(false, std::memory_order_release);
        platform::LogDiagnostic("winhttp_thread_spawn", ex.what());
        return 0;
    }

    return gen;
}

void WinHttpClient::WorkerLoop(std::shared_ptr<StreamContext> ctx,
                               std::string api_key,
                               std::vector<Message> history, ChatRequestOptions options,
                               StreamCallbacks callbacks) {
    const uint64_t gen = ctx->generation;

    auto finish = [&](bool cancelled) {
#ifdef _WIN32
        if (!api_key.empty()) {
            SecureZeroMemory(api_key.data(), api_key.size());
        }
#endif
        ctx->AbortHandles();
        ctx->active.store(false, std::memory_order_release);
        if (callbacks.on_complete) {
            try {
                callbacks.on_complete(gen, cancelled);
            } catch (const std::exception& ex) {
                platform::LogDiagnostic("winhttp_on_complete", ex.what());
            } catch (...) {
                platform::LogDiagnostic("winhttp_on_complete", "unknown exception");
            }
        }
    };

    try {
#ifdef _WIN32
        if (ctx->cancelled.load()) { finish(true); return; }
        std::string request_body = BuildChatRequestJson(history, options, &ctx->cancelled);
        history.clear();
        if (ctx->cancelled.load()) { finish(true); return; }
        if (request_body.empty()) {
            ApiError err;
            err.user_friendly_message = "无法读取历史图片，本次未发送";
            if (callbacks.on_error) callbacks.on_error(gen, err);
            finish(false);
            return;
        }
        HINTERNET raw_session = WinHttpOpen(
            L"FlashAsk/1.1 (Windows Native)",
            WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
            WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS,
            0);
        if (!raw_session) {
            raw_session = WinHttpOpen(
                L"FlashAsk/1.1 (Windows Native)",
                WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                WINHTTP_NO_PROXY_NAME,
                WINHTTP_NO_PROXY_BYPASS,
                0);
        }
        if (!raw_session) {
            if (!ctx->cancelled.load(std::memory_order_acquire) && callbacks.on_error) {
                callbacks.on_error(gen, ParseApiError(0, ""));
            }
            finish(ctx->cancelled.load(std::memory_order_acquire));
            return;
        }
        {
            std::unique_lock lock(ctx->handle_mutex);
            if (ctx->cancelled.load(std::memory_order_acquire)) {
                lock.unlock();  // finish() also locks handle_mutex
                WinHttpCloseHandle(raw_session);
                finish(true);
                return;
            }
            ctx->session_handle = raw_session;
        }

        DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
        if (!WinHttpSetOption(raw_session, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
            protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
            WinHttpSetOption(raw_session, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
        }

        // Timeouts: resolve 15s, connect 15s, send 30s, receive 90s
        WinHttpSetTimeouts(raw_session, 15000, 15000, 30000, 90000);

        std::wstring whost = utf8::ToWide(kDeepSeekHost);
        std::wstring wpath = utf8::ToWide(kDeepSeekChatPath);

        HINTERNET raw_connect = WinHttpConnect(
            raw_session, whost.c_str(), static_cast<INTERNET_PORT>(kDeepSeekPort), 0);
        if (!raw_connect) {
            bool cancelled = ctx->cancelled.load(std::memory_order_acquire);
            if (!cancelled && callbacks.on_error) {
                callbacks.on_error(gen, ParseApiError(0, ""));
            }
            finish(cancelled);
            return;
        }
        {
            std::unique_lock lock(ctx->handle_mutex);
            if (ctx->cancelled.load(std::memory_order_acquire)) {
                lock.unlock();  // finish() also locks handle_mutex
                WinHttpCloseHandle(raw_connect);
                finish(true);
                return;
            }
            ctx->connect_handle = raw_connect;
        }

        HINTERNET raw_req = WinHttpOpenRequest(
            raw_connect,
            L"POST",
            wpath.c_str(),
            nullptr,
            WINHTTP_NO_REFERER,
            WINHTTP_DEFAULT_ACCEPT_TYPES,
            WINHTTP_FLAG_SECURE);
        if (!raw_req) {
            bool cancelled = ctx->cancelled.load(std::memory_order_acquire);
            if (!cancelled && callbacks.on_error) {
                callbacks.on_error(gen, ParseApiError(0, ""));
            }
            finish(cancelled);
            return;
        }
        {
            std::unique_lock lock(ctx->handle_mutex);
            if (ctx->cancelled.load(std::memory_order_acquire)) {
                lock.unlock();  // finish() also locks handle_mutex
                WinHttpCloseHandle(raw_req);
                finish(true);
                return;
            }
            ctx->request_handle = raw_req;
        }

        DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        if (!WinHttpSetOption(raw_req, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy))) {
            if (callbacks.on_error) callbacks.on_error(gen, ParseApiError(0, {}));
            finish(ctx->cancelled.load());
            return;
        }
        std::wstring headers =
            L"Content-Type: application/json\r\n"
            L"Accept: text/event-stream\r\n"
            L"Authorization: Bearer " + utf8::ToWide(api_key) + L"\r\n";

        BOOL sent = WinHttpSendRequest(
            raw_req,
            headers.c_str(),
            static_cast<DWORD>(headers.size()),
            request_body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(request_body.data()),
            static_cast<DWORD>(request_body.size()),
            static_cast<DWORD>(request_body.size()),
            0);

        SecureZeroMemory(headers.data(), headers.size() * sizeof(wchar_t));

        if (!sent || !WinHttpReceiveResponse(raw_req, nullptr)) {
            bool cancelled = ctx->cancelled.load(std::memory_order_acquire);
            DWORD gle = GetLastError();
            if (!cancelled && callbacks.on_error) {
                int code = (gle == ERROR_WINHTTP_TIMEOUT) ? 408 : 0;
                callbacks.on_error(gen, ParseApiError(code, ""));
            }
            finish(cancelled);
            return;
        }

        std::string{}.swap(request_body);
        DWORD status_code = 0;
        DWORD status_size = sizeof(status_code);
        WinHttpQueryHeaders(
            raw_req,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX,
            &status_code,
            &status_size,
            WINHTTP_NO_HEADER_INDEX);

        if (status_code != 200) {
            std::string err_body;
            char buf[4096];
            DWORD avail = 0;
            while (!ctx->cancelled.load(std::memory_order_acquire) &&
                   WinHttpQueryDataAvailable(raw_req, &avail) && avail > 0) {
                DWORD to_read = (avail < sizeof(buf)) ? avail : static_cast<DWORD>(sizeof(buf));
                DWORD read = 0;
                if (!WinHttpReadData(raw_req, buf, to_read, &read) || read == 0) break;
                err_body.append(buf, read);
                if (err_body.size() > 65536) break;
            }
            bool cancelled = ctx->cancelled.load(std::memory_order_acquire);
            if (!cancelled && callbacks.on_error) {
                callbacks.on_error(gen, ParseApiError(static_cast<int>(status_code), err_body));
            }
            finish(cancelled);
            return;
        }

        StreamOutcome outcome;
        SseParser parser([&](const SseEvent& ev) {
            if (ctx->cancelled.load(std::memory_order_acquire) || outcome.done) return;
            StreamDelta delta = ParseStreamChunk(ev.data);
            outcome.Observe(delta);
            if (delta.is_done || !delta.parse_error.empty()) return;
            if (callbacks.on_delta) {
                callbacks.on_delta(gen, delta);
            }
        });

        char buf[8192];
        bool network_error = false;
        while (!ctx->cancelled.load(std::memory_order_acquire) && !outcome.done) {
            DWORD read = 0;
            if (!WinHttpReadData(raw_req, buf, sizeof(buf), &read)) {
                if (!ctx->cancelled.load(std::memory_order_acquire)) {
                    network_error = true;
                }
                break;
            }
            if (read == 0) {
                break;
            }
            parser.Feed(std::string_view(buf, read));
        }

        if (!ctx->cancelled.load(std::memory_order_acquire)) {
            parser.Flush();
        }

        bool cancelled = ctx->cancelled.load(std::memory_order_acquire);
        if (auto failure = outcome.Failure(network_error, parser.malformed_utf8_chunks() != 0);
            failure && !cancelled && callbacks.on_error) {
            ApiError err;
            err.user_friendly_message = failure;
            err.retryable = true;
            callbacks.on_error(gen, err);
        }
        finish(cancelled);
#else
        (void)history; (void)options;
        if (callbacks.on_error) {
            callbacks.on_error(gen, ParseApiError(0, R"({"error":{"message":"WinHTTP 仅在 Windows 平台可用"}})"));
        }
        finish(false);
#endif
    } catch (const std::exception& ex) {
        platform::LogDiagnostic("winhttp_worker_exception", ex.what());
        if (!ctx->cancelled.load(std::memory_order_acquire) && callbacks.on_error) {
            callbacks.on_error(gen, ParseApiError(0, R"({"error":{"message":"流式处理内部异常"}})"));
        }
        finish(ctx->cancelled.load(std::memory_order_acquire));
    } catch (...) {
        platform::LogDiagnostic("winhttp_worker_exception", "unknown exception");
        if (!ctx->cancelled.load(std::memory_order_acquire) && callbacks.on_error) {
            callbacks.on_error(gen, ParseApiError(0, R"({"error":{"message":"流式处理未知异常"}})"));
        }
        finish(ctx->cancelled.load(std::memory_order_acquire));
    }
}

}  // namespace flashask::network
