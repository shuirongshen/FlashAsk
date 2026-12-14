#pragma once

#include "network/deepseek_protocol.h"
#include "storage/models.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace flashask::network {

struct StreamCallbacks {
    std::function<void(uint64_t gen, const StreamDelta&)> on_delta;
    std::function<void(uint64_t gen, const ApiError&)> on_error;
    std::function<void(uint64_t gen, bool cancelled)> on_complete;
};

// Lightweight, non-blocking WinHTTP HTTPS streaming client for DeepSeek API.
// - Strict TLS 1.2/1.3 certificate verification (never disabled).
// - Each request owns an independent shared StreamContext; workers NEVER touch `this`
//   and the UI thread NEVER blocks on std::thread::join(), preventing UI hangs and std::terminate.
// - Monotonic request generation IDs prevent stale callbacks from corrupting consecutive follow-ups.
class WinHttpClient {
public:
    WinHttpClient() = default;
    ~WinHttpClient();

    WinHttpClient(const WinHttpClient&) = delete;
    WinHttpClient& operator=(const WinHttpClient&) = delete;

    // Starts an asynchronous streaming Chat Completions request.
    // Cancels any previously active request non-blockingly and returns the new generation ID (0 on error).
    uint64_t StartChatStream(const std::string& api_key,
                             std::vector<Message> history,
                             const ChatRequestOptions& options,
                             StreamCallbacks callbacks);

    // Cancels the currently active request immediately without blocking the UI thread.
    void Cancel();

    bool IsActive() const noexcept;

private:
    struct StreamContext {
        uint64_t generation = 0;
        std::atomic<bool> cancelled{false};
        std::atomic<bool> active{true};
        std::mutex handle_mutex;
        void* session_handle = nullptr;
        void* connect_handle = nullptr;
        void* request_handle = nullptr;

        void AbortHandles();
    };

    static void WorkerLoop(std::shared_ptr<StreamContext> ctx,
                           std::string api_key,
                           std::vector<Message> history, ChatRequestOptions options,
                           StreamCallbacks callbacks);

    mutable std::mutex state_mutex_;
    uint64_t next_gen_ = 1;
    std::shared_ptr<StreamContext> current_ctx_;
};

}  // namespace flashask::network
