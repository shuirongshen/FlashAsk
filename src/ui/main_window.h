#pragma once

#ifdef _WIN32

#include "capture/screen_capture.h"
#include "network/winhttp_client.h"
#include "platform/hotkey.h"
#include "platform/tray.h"
#include "platform/win_raii.h"
#include "platform/window_focus.h"
#include "render/d2d_renderer.h"
#include "storage/database.h"
#include "storage/models.h"
#include "ui/theme.h"

#include <d2d1.h>
#include <dwrite.h>
#include <windows.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace flashask::ui {

enum class ChromeBtnId {
    None = 0,
    History,
    Settings,
    NewChat,
    Hide,
    CaptureToggle,
    ThinkToggle,
    SearchToggle,
    Send,
    ClearImage,
    DeleteConv
};

struct ChromeButton {
    ChromeBtnId id = ChromeBtnId::None;
    D2D1_RECT_F rect{};  // DIP coordinates relative to main window client area
    bool visible = true;
    bool active = false;
    bool subtle = false;  // Low-contrast left-rail icons
    bool circular = false;
    std::wstring tooltip;
};

// Main floating Win32 window for FlashAsk ("Everything for AI").
// - Minimalist rounded Direct2D chrome with vector icon buttons (zero classic Win32 buttons).
// - Quiet left vertical rail for History (top) & Settings (bottom); clean '×' Hide & New Chat icons at top-right.
// - Unified rounded composer card at bottom with icon-only toggles (Screenshot, Think, Web Search) & circular Send/Stop button.
// - Auto-captures the full active monitor BEFORE showing the window when waking from hidden.
// - IME-safe multi-line input; releases all Direct2D resources on hide for ultra-low idle RAM.
class MainWindow {
public:
    static constexpr UINT kMsgStreamTick = WM_APP + 201;
    static constexpr UINT kMsgStreamFinished = WM_APP + 202;
    static constexpr UINT kMsgWakeExisting = WM_APP + 203;
    static constexpr UINT kMsgCaptureEncoded = WM_APP + 204;
    static constexpr UINT kMsgFirstCaptureNotice = WM_APP + 205;
    static constexpr UINT_PTR kTimerStreamRepaint = 1;

    MainWindow(storage::Database& db);
    ~MainWindow();

    MainWindow(const MainWindow&) = delete;
    MainWindow& operator=(const MainWindow&) = delete;

    bool Create(HINSTANCE hinst, bool start_hidden);
    HWND hwnd() const noexcept { return hwnd_; }

    void ToggleVisibility();
    void ShowAndFocus();
    void HideToTray();
    void ExitApplication();

private:
    struct AsyncCaptureBridge {
        std::atomic<bool> alive{true};
        HWND hwnd = nullptr;
        std::mutex mutex;
        uint64_t completed_gen = 0;
        std::optional<ImageAttachment> completed_image;
        bool has_result = false;
    };

    // Shared thread-safe streaming bridge: worker threads hold shared_ptr<StreamBridge>,
    // never raw MainWindow*, and every event is isolated by active_gen.
    struct StreamBridge {
        std::atomic<bool> alive{true};
        HWND hwnd = nullptr;
        std::mutex mutex;
        uint64_t active_gen = 0;
        bool dirty = false;
        std::string pending_content;
        std::string pending_reasoning;
        std::string pending_tool_calls;
        std::vector<Citation> pending_citations;
        std::optional<UsageStats> pending_usage;
        std::string pending_error;
        bool has_finished = false;
        uint64_t finished_gen = 0;
        bool finished_cancelled = false;
    };

    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK ChatViewportProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static LRESULT CALLBACK InputEditSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);
    void CreateChildControls(HINSTANCE hinst);
    void LayoutControls();
    void ApplyTheme();
    void UpdateButtonStates();
    void UpdateAttachmentBar();

    // Direct2D chrome & vector icon rendering
    bool EnsureChromeResources();
    void ReleaseChromeResources();
    void PaintChrome(HDC dc, const RECT& rc);
    void DrawVectorIcon(const ChromeButton& btn, ID2D1Brush* brush);
    ChromeBtnId HitTestButton(float dip_x, float dip_y) const;
    void HandleButtonClick(ChromeBtnId id);
    void UpdateHoverTooltip(ChromeBtnId hovered);

    // Conversation & history actions
    void StartNewConversation();
    void RefreshHistoryList(const std::string& search_query = {});
    void LoadConversation(int64_t conversation_id);
    void DeleteSelectedConversation();

    // Messaging & streaming
    void SendCurrentInput();
    void StopStreaming();
    void RegenerateLastReply();
    void StartStreamForCurrentConversation();
    void FlushPendingStreamDeltas();

    // Auto-capture on wake & async encoding
    void BeginAsyncEncodeCapture(capture::RawScreenBitmap raw);
    void HandleAsyncCaptureCompleted();
    void CaptureCurrentScreenWithBriefHide();
    void TryPasteClipboardImage();
    void HandleDroppedFiles(HDROP hdrop);
    void ClearPendingImage();
    void SetThumbnailBitmap(HBITMAP thumb);

    // Settings & Hotkey
    void OpenSettings();
    void RegisterConfiguredHotkey(bool show_conflict_alert);

    // Helpers
    void ScrollToBottom();
    void OpenImagePreview(const ImageAttachment& img, int64_t key_id);
    void CopyTextToClipboard(const std::string& utf8_text);

    storage::Database& db_;
    AppSettings settings_;
    ThemePalette palette_ = LightPalette();

    HINSTANCE hinst_ = nullptr;
    HWND hwnd_ = nullptr;
    HWND hwnd_chat_ = nullptr;
    HWND hwnd_input_ = nullptr;
    HWND hwnd_sidebar_list_ = nullptr;
    HWND hwnd_sidebar_search_ = nullptr;
    HWND hwnd_img_thumb_ = nullptr;
    HWND hwnd_tooltip_ = nullptr;

    WNDPROC orig_edit_proc_ = nullptr;
    HFONT ui_font_ = nullptr;
    HBRUSH bg_brush_ = nullptr;
    HBRUSH sidebar_brush_ = nullptr;
    HBRUSH input_brush_ = nullptr;
    HICON app_icon_ = nullptr;
    HBITMAP thumb_bitmap_ = nullptr;

    // Direct2D chrome resources (released on HideToTray for minimal idle RAM)
    platform::ComPtr<ID2D1Factory> chrome_d2d_factory_;
    platform::ComPtr<IDWriteFactory> chrome_dwrite_factory_;
    platform::ComPtr<ID2D1DCRenderTarget> chrome_rt_;
    platform::ComPtr<IDWriteTextFormat> chrome_fmt_title_;
    platform::ComPtr<IDWriteTextFormat> chrome_fmt_small_;
    platform::ComPtr<ID2D1StrokeStyle> stroke_round_;

    // Chrome layout geometry (in DIPs)
    std::vector<ChromeButton> buttons_;
    D2D1_RECT_F composer_rect_{};
    D2D1_RECT_F attach_rect_{};
    D2D1_RECT_F sidebar_search_rect_{};
    float rail_w_dip_ = 38.0f;
    float top_h_dip_ = 38.0f;
    float sidebar_w_dip_ = 0.0f;
    std::wstring attach_status_text_;

    ChromeBtnId hovered_btn_ = ChromeBtnId::None;
    ChromeBtnId pressed_btn_ = ChromeBtnId::None;
    bool mouse_tracking_ = false;
    bool input_focused_ = false;
    bool dwm_rounded_ = false;

    platform::HotkeyManager hotkey_;
    platform::TrayIcon tray_;
    platform::FocusRestorer focus_;
    render::ChatRenderer renderer_;
    network::WinHttpClient http_;

    bool visible_ = false;
    bool sidebar_open_ = false;
    bool ime_composing_ = false;
    bool exiting_ = false;

    int64_t active_conv_id_ = 0;
    std::vector<ConversationSummary> history_items_;
    std::vector<Message> messages_;

    capture::PendingCaptureState capture_state_;
    std::shared_ptr<AsyncCaptureBridge> capture_bridge_;

    float scroll_y_ = 0.0f;
    int pending_scroll_to_msg_ = -1;
    bool chat_selecting_ = false;
    float chat_down_x_ = 0.0f;
    float chat_down_y_ = 0.0f;
    float total_doc_height_ = 0.0f;
    bool auto_scroll_ = true;

    // Generation-isolated streaming state (worker threads only touch stream_bridge_)
    std::shared_ptr<StreamBridge> stream_bridge_;
    bool stream_running_ = false;
    bool stream_timer_active_ = false;
    uint64_t active_stream_gen_ = 0;
    int64_t streaming_conv_id_ = 0;
    size_t streaming_msg_idx_ = 0;
};

}  // namespace flashask::ui

#endif
