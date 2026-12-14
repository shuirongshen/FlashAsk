#pragma once

#include "storage/models.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace flashask::capture {

// Base64 encoder (cross-platform, unit-testable).
std::string Base64Encode(const uint8_t* data, size_t len);
std::vector<uint8_t> Base64Decode(std::string_view input);

// Computes target resize dimensions preserving aspect ratio so long edge <= max_edge
// while keeping small text, formulas, and code crisp (default max_edge = 1920).
struct Dimensions {
    int width = 0;
    int height = 0;
};
Dimensions ComputeFitDimensions(int src_w, int src_h, int max_edge = 1920);

// Deterministic state machine governing auto-capture-on-wake, async encoding,
// send-wait synchronization, generation replacement, and toggle-off clearing.
// Pure C++20 so it is 100% unit-testable cross-platform and used directly by MainWindow.
class PendingCaptureState {
public:
    static constexpr size_t kMaxImages = 6;

    // Begins a new async capture encoding job, replacing any previous auto-captured screenshot.
    // Returns the new monotonic generation ID.
    uint64_t BeginAsyncCapture(int raw_width, int raw_height);

    // Completes an async encoding job. Returns true if the generation matched (not stale/cancelled)
    // and a deferred Send was waiting for this image and should now proceed immediately.
    bool CompleteAsyncCapture(uint64_t generation, std::optional<ImageAttachment> encoded);

    // Replaces pending images with a single synchronously encoded image.
    void SetReadyImage(ImageAttachment img);

    // Appends a synchronously encoded image (e.g. clipboard paste or drag-and-drop) up to kMaxImages.
    bool AddReadyImage(ImageAttachment img);

    // Removes a single ready image by index.
    void RemoveReadyImage(size_t index);

    // Clears all pending images, invalidates any in-flight encode generation, and cancels pending send.
    void Clear();
    void CancelAutoCapture();
    void CancelSend() noexcept { send_waiting_ = false; }
    bool HasAutoCapture() const noexcept { return encoding_ || has_auto_capture_; }
    size_t AvailableSlots() const noexcept { return kMaxImages - ready_images_.size() - (encoding_ ? 1 : 0); }

    // Called when user presses Send.
    // Returns true if an async capture is currently encoding and Send must wait for it.
    bool RequestSendWaitIfEncoding();

    // Consumes and returns the first ready image (legacy helper) or all ready images.
    std::optional<ImageAttachment> TakeReadyImage();
    std::vector<ImageAttachment> TakeReadyImages();

    bool IsEncoding() const noexcept { return encoding_; }
    bool HasReadyImage() const noexcept { return !ready_images_.empty(); }
    bool HasAnyAttachment() const noexcept { return encoding_ || !ready_images_.empty(); }
    bool IsSendWaiting() const noexcept { return send_waiting_; }
    uint64_t Generation() const noexcept { return generation_; }
    int RawWidth() const noexcept { return raw_width_; }
    int RawHeight() const noexcept { return raw_height_; }
    size_t ImageCount() const noexcept { return ready_images_.size(); }
    const std::vector<ImageAttachment>& ReadyImages() const noexcept { return ready_images_; }
    const ImageAttachment* FirstReadyImage() const noexcept {
        return ready_images_.empty() ? nullptr : &ready_images_[0];
    }

private:
    uint64_t generation_ = 0;
    bool encoding_ = false;
    bool send_waiting_ = false;
    bool has_auto_capture_ = false;
    int raw_width_ = 0;
    int raw_height_ = 0;
    std::vector<ImageAttachment> ready_images_;
};

#ifdef _WIN32
// Move-only RAII wrapper for a raw captured screen HBITMAP so it can be captured synchronously
// BEFORE the assistant window is shown, then handed off to a background thread for WIC encoding.
struct RawScreenBitmap {
    HBITMAP hbm = nullptr;
    int width = 0;
    int height = 0;

    RawScreenBitmap() = default;
    RawScreenBitmap(HBITMAP b, int w, int h) noexcept : hbm(b), width(w), height(h) {}
    ~RawScreenBitmap() { Reset(); }

    RawScreenBitmap(const RawScreenBitmap&) = delete;
    RawScreenBitmap& operator=(const RawScreenBitmap&) = delete;

    RawScreenBitmap(RawScreenBitmap&& other) noexcept
        : hbm(std::exchange(other.hbm, nullptr)),
          width(std::exchange(other.width, 0)),
          height(std::exchange(other.height, 0)) {}
    RawScreenBitmap& operator=(RawScreenBitmap&& other) noexcept {
        if (this != &other) {
            Reset();
            hbm = std::exchange(other.hbm, nullptr);
            width = std::exchange(other.width, 0);
            height = std::exchange(other.height, 0);
        }
        return *this;
    }

    void Reset() noexcept {
        if (hbm) {
            DeleteObject(hbm);
            hbm = nullptr;
        }
        width = 0;
        height = 0;
    }

    explicit operator bool() const noexcept { return hbm != nullptr && width > 0 && height > 0; }
};

// On-demand full-screen capture & clipboard image helper.
// - No region selection UI; captures the full active monitor immediately.
// - Raw capture runs synchronously BEFORE showing the assistant window (avoids capturing self).
// - Compression & Base64 encoding run asynchronously on a worker thread without blocking wake.
// - Zero background screen polling/monitoring; all processing stays in memory.
class ScreenCapture {
public:
    // Fast synchronous raw capture of the foreground monitor (cursor fallback).
    // Call BEFORE showing the FlashAsk window so the assistant itself is never captured.
    static RawScreenBitmap CaptureRawFullScreen(HMONITOR monitor = nullptr);

    // Creates a small GDI thumbnail HBITMAP (caller owns via DeleteObject) for instant UI preview.
    static HBITMAP CreateThumbnailBitmap(HBITMAP src, int src_w, int src_h, int max_w, int max_h);

    // Encodes an HBITMAP into an in-memory PNG (or JPEG fallback if >3.5 MiB) via WIC.
    // Safe to call from a background worker thread (manages per-thread COM init).
    static std::optional<ImageAttachment> EncodeHBitmap(HBITMAP hbm);

    // Reads an image directly from the Windows clipboard (CF_BITMAP) if present.
    static std::optional<ImageAttachment> CaptureFromClipboard(HWND owner_hwnd);
    static std::vector<ImageAttachment> CaptureFilesFromClipboard(HWND owner_hwnd, size_t max_count);
    static std::optional<ImageAttachment> EncodeFromFile(const std::wstring& file_path);
};
#endif

}  // namespace flashask::capture
