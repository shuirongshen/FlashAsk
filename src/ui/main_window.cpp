#include "ui/main_window.h"

#ifdef _WIN32

#include "network/deepseek_protocol.h"
#include "platform/crash_log.h"
#include "platform/utf8.h"
#include "security/credential_store.h"
#include "ui/settings_dialog.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <imm.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <array>
#include <random>
#include <filesystem>
#include <fstream>
#include <chrono>
#include <cmath>
#include <thread>

namespace flashask::ui {

namespace {

constexpr const wchar_t* kMainWndClass = L"FlashAskMainWindow";
constexpr const wchar_t* kChatWndClass = L"FlashAskChatViewport";

constexpr int kIdInputEdit = 2009;
constexpr int kIdSidebarList = 2010;
constexpr int kIdSidebarSearch = 2011;
constexpr int kHistoryOpenClick = 100;
using Id = ChromeBtnId;
bool IsRemove(Id id) { return id >= Id::Remove1 && id <= Id::Remove6; }
bool Contains(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && y >= r.top && x < r.right && y < r.bottom;
}

constexpr int kHistoryPageSize = 50;

constexpr std::array kGreetings{
    L"今天想聊点什么？",
    L"你好，有什么想聊的？",
    L"嗨，我在。",
    L"这次想看看什么？",
    L"最近在琢磨什么？",
    L"有什么我能帮忙的？",
    L"今天从哪儿聊起？",
    L"有想法了？说来听听。",
    L"想到什么了？",
    L"想一起看看吗？",
    L"今天有什么新想法？",
    L"有什么想弄明白的？",
    L"想聊聊手头的事吗？",
    L"我们从哪儿开始？",
    L"想一起理理思路吗？",
};

int HistoryRowAt(HWND list, POINT point) {
    auto hit = SendMessageW(list, LB_ITEMFROMPOINT, 0, MAKELPARAM(point.x, point.y));
    int row = LOWORD(hit);
    RECT rect{};
    if (HIWORD(hit) || SendMessageW(list, LB_GETITEMRECT, row, reinterpret_cast<LPARAM>(&rect)) == LB_ERR ||
        !PtInRect(&rect, point)) return -1;
    return row;
}

std::filesystem::path PreviewDirectory() {
    PWSTR local = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)) || !local) return {};
    std::filesystem::path root(local);
    CoTaskMemFree(local);
    return root / L"FlashAsk" / L"preview_cache";
}

// Restrict both eviction and explicit clearing to our own shot_<id> files.
bool PrunePreviews(const std::filesystem::path& dir, size_t keep) {
    if (dir.empty()) return false;
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec)) return !ec;
    auto attrs = GetFileAttributesW(dir.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> list;
    std::filesystem::directory_iterator iter(dir, ec);
    for (; !ec && iter != std::filesystem::directory_iterator{}; iter.increment(ec)) {
        const auto& p = iter->path();
        if (p.extension() != L".png" && p.extension() != L".jpg") continue;
        auto stem = p.stem().wstring();
        if (!stem.starts_with(L"shot_") || stem.size() <= 5 ||
            stem.find_first_not_of(L"-0123456789", 5) != std::wstring::npos) continue;
        if (!iter->is_regular_file(ec)) continue;
        auto stamp = iter->last_write_time(ec);
        if (!ec) list.emplace_back(stamp, p);
    }
    if (ec) return false;
    std::sort(list.begin(), list.end());
    bool ok = true;
    for (size_t i = 0; i + keep < list.size(); ++i) {
        std::filesystem::remove(list[i].second, ec);
        if (ec) ok = false;
    }
    return ok;
}

int64_t NowSec() {
    using namespace std::chrono;
    return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
}

}  // namespace

MainWindow::MainWindow(storage::Database& db) : db_(db), greeting_index_(kGreetings.size()) {
    settings_ = db_.LoadSettings();
    if (settings_.follow_system_theme) {
        settings_.dark_theme = platform::IsSystemDarkMode();
    }
    palette_ = settings_.dark_theme ? DarkPalette() : LightPalette();
    capture_bridge_ = std::make_shared<AsyncCaptureBridge>();
    stream_bridge_ = std::make_shared<StreamBridge>();
}

MainWindow::~MainWindow() {
    if (capture_bridge_) {
        capture_bridge_->alive.store(false, std::memory_order_release);
    }
    if (stream_bridge_) {
        stream_bridge_->alive.store(false, std::memory_order_release);
    }
    http_.Cancel();
    tray_.Destroy();
    hotkey_.Unregister();
    ReleaseChromeResources();
    renderer_.ReleaseDeviceResources();
    SetThumbnailBitmap(nullptr);
    if (edit_font_) DeleteObject(edit_font_);
    if (ui_font_) DeleteObject(ui_font_);
    if (bg_brush_) DeleteObject(bg_brush_);
    if (sidebar_brush_) DeleteObject(sidebar_brush_);
    if (input_brush_) DeleteObject(input_brush_);
}

bool MainWindow::Create(HINSTANCE hinst, bool start_hidden) {
    hinst_ = hinst;

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_WIN95_CLASSES | ICC_BAR_CLASSES};
    InitCommonControlsEx(&icc);

    app_icon_ = static_cast<HICON>(LoadImageW(
        hinst_, MAKEINTRESOURCEW(101), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_SHARED));
    if (!app_icon_) {
        app_icon_ = LoadIconW(nullptr, IDI_APPLICATION);
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = StaticWndProc;
    wc.hInstance = hinst_;
    wc.hIcon = app_icon_;
    wc.hIconSm = static_cast<HICON>(LoadImageW(hinst_, MAKEINTRESOURCEW(101), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kMainWndClass;
    RegisterClassExW(&wc);

    WNDCLASSEXW cvc{};
    cvc.cbSize = sizeof(cvc);
    cvc.lpfnWndProc = ChatViewportProc;
    cvc.hInstance = hinst_;
    cvc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cvc.hbrBackground = nullptr;
    cvc.lpszClassName = kChatWndClass;
    RegisterClassExW(&cvc);

    hwnd_ = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        kMainWndClass,
        L"",
        WS_POPUP | WS_THICKFRAME | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT,
        settings_.window_width, settings_.window_height,
        nullptr, nullptr, hinst_, this);
    if (!hwnd_) return false;

    capture_bridge_->hwnd = hwnd_;
    stream_bridge_->hwnd = hwnd_;

    key_configured_ = security::CredentialStore::HasApiKey();
    CreateChildControls(hinst_);
    ApplyTheme();
    UpdateWindowShape();
    LayoutControls();

    tray_.Create(hwnd_, wc.hIconSm ? wc.hIconSm : app_icon_, L"FlashAsk");
    RegisterConfiguredHotkey(true);

    if (!start_hidden) {
        ShowAndFocus();
    } else {
        visible_ = false;
        ShowWindow(hwnd_, SW_HIDE);
    }
    return true;
}

void MainWindow::CreateChildControls(HINSTANCE hinst) {
    auto mk = [&](const wchar_t* cls, const wchar_t* txt, DWORD style, DWORD ex, int id) {
        return CreateWindowExW(ex, cls, txt, style, 0, 0, 10, 10, hwnd_,
                               reinterpret_cast<HMENU>(static_cast<intptr_t>(id)), hinst, nullptr);
    };

    // Borderless themed sidebar search & list (rounded search pill drawn by Direct2D chrome)
    hwnd_sidebar_search_ = mk(L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL, 0, kIdSidebarSearch);
    search_hint_.Attach(hwnd_sidebar_search_, palette_, L"搜索历史…");
    hwnd_sidebar_list_ = mk(L"LISTBOX", L"",
                            WS_CHILD | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | WS_VSCROLL,
                            0, kIdSidebarList);
    SetWindowSubclass(hwnd_sidebar_list_, HistoryListSubclassProc, 0, reinterpret_cast<DWORD_PTR>(this));

    hwnd_chat_ = CreateWindowExW(
        0, kChatWndClass, L"",
        WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
        0, 0, 100, 100, hwnd_, nullptr, hinst, this);



    // Borderless multi-line input (no WS_EX_CLIENTEDGE, no glaring white WS_VSCROLL bar)
    hwnd_input_ = mk(L"EDIT", L"",
                     WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
                     0, kIdInputEdit);
    SendMessageW(hwnd_input_, EM_SETLIMITTEXT, 131072, 0);
    SetWindowLongPtrW(hwnd_input_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    orig_edit_proc_ = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(hwnd_input_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(InputEditSubclassProc)));

    // Native tooltip window for icon buttons
    hwnd_tooltip_ = CreateWindowExW(
        WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
        WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
        CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
        hwnd_, nullptr, hinst, nullptr);
    if (hwnd_tooltip_) {
        TOOLINFOW ti{};
        ti.cbSize = sizeof(ti);
        ti.uFlags = TTF_SUBCLASS;
        ti.hwnd = hwnd_;
        ti.uId = 1;
        ti.lpszText = const_cast<wchar_t*>(L"");
        GetClientRect(hwnd_, &ti.rect);
        SendMessageW(hwnd_tooltip_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
        SendMessageW(hwnd_tooltip_, TTM_SETDELAYTIME, TTDT_INITIAL, 350);
    }

    DragAcceptFiles(hwnd_, TRUE);
    if (hwnd_chat_) DragAcceptFiles(hwnd_chat_, TRUE);
    UpdateButtonStates();
    UpdateAttachmentBar();
}

void MainWindow::ApplyTheme() {
    palette_ = settings_.dark_theme ? DarkPalette() : LightPalette();
    renderer_.SetTheme(palette_);

    if (bg_brush_) DeleteObject(bg_brush_);
    if (sidebar_brush_) DeleteObject(sidebar_brush_);
    if (input_brush_) DeleteObject(input_brush_);
    bg_brush_ = CreateSolidBrush(ToColorRef(palette_.bg_window));
    sidebar_brush_ = CreateSolidBrush(ToColorRef(palette_.bg_sidebar));
    input_brush_ = CreateSolidBrush(ToColorRef(palette_.bg_input));

    UINT dpi = platform::GetWindowDpiSafe(hwnd_);
    if (ui_font_) DeleteObject(ui_font_);
    ui_font_ = CreateFontW(-MulDiv(14, static_cast<int>(dpi), 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");

    if (edit_font_) DeleteObject(edit_font_);
    edit_font_ = CreateFontW(-MulDiv(16, dpi, 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
    SendMessageW(hwnd_input_, WM_SETFONT, reinterpret_cast<WPARAM>(edit_font_), TRUE);
    SendMessageW(hwnd_sidebar_list_, LB_SETITEMHEIGHT, 0, MulDiv(40, dpi, 96));
    HWND ctrls[] = {hwnd_sidebar_search_, hwnd_sidebar_list_};
    for (HWND c : ctrls) {
        if (c) SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);
    }

    InvalidateRect(hwnd_, nullptr, FALSE);
    if (hwnd_chat_) InvalidateRect(hwnd_chat_, nullptr, FALSE);
    if (hwnd_input_) InvalidateRect(hwnd_input_, nullptr, TRUE);
}

void MainWindow::UpdateButtonStates() {
    for (auto& b : buttons_) {
        switch (b.id) {
            case Id::CaptureToggle:
                b.active = settings_.auto_capture_enabled;
                b.tooltip = b.active ? L"关闭自动截图，移除本次自动截图" : L"开启自动截图，下次唤醒时生效";
                break;
            case Id::ThinkToggle:
                b.active = settings_.thinking_enabled;
                b.tooltip = b.active ? L"关闭深度思考" : L"开启深度思考";
                break;
            case Id::SearchToggle:
                b.active = settings_.web_search_enabled;
                b.tooltip = b.active ? L"关闭联网搜索" : L"开启联网搜索";
                break;
            case Id::Send:
                b.tooltip = stream_running_ ? L"停止生成" : capture_state_.IsSendWaiting()
                    ? L"取消等待" : L"发送 (Enter)";
                break;
            default: break;
        }
    }
    if (visible_) {
        InvalidateRect(hwnd_, nullptr, FALSE);
        if (!size_drag_ && !GetWindowTextLengthW(hwnd_input_)) InvalidateRect(hwnd_input_, nullptr, TRUE);
    }
}

void MainWindow::SetThumbnailBitmap(HBITMAP thumb) {
    if (thumb_bitmap_) DeleteObject(thumb_bitmap_);
    thumb_bitmap_ = thumb;
}

void MainWindow::UpdateAttachmentBar() {
    if (capture_state_.HasAnyAttachment()) hold_attachment_space_ = false;
    if (visible_) FitWindow();
    LayoutControls();
}

// Keep the bottom edge steady as capture and the reading area open or close.
void MainWindow::FitWindow() {
    RECT r{};
    if (!GetWindowRect(hwnd_, &r)) return;
    bool compact = messages_.empty() && !sidebar_open_;
    if (!compact && !compact_) return;
    compact_ = compact;
    int dips = compact ? compact_height_ + (capture_state_.HasAnyAttachment() || hold_attachment_space_ ? 42 : 0)
                       : settings_.window_height;
    int height = MulDiv(dips, platform::GetWindowDpiSafe(hwnd_), 96);
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &mi)) return;
    height = std::min<int>(height, mi.rcWork.bottom - mi.rcWork.top);
    int y = std::clamp<int>(r.bottom - height, mi.rcWork.top, mi.rcWork.bottom - height);
    if (r.bottom - r.top != height || y != r.top)
        SetWindowPos(hwnd_, nullptr, r.left, y, r.right - r.left, height,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
}

void MainWindow::UpdateWindowShape() {
    RECT rect{};
    GetClientRect(hwnd_, &rect);
    const SIZE size{rect.right, rect.bottom};
    const int diameter = MulDiv(32, platform::GetWindowDpiSafe(hwnd_), 96);
    if (size.cx <= 0 || size.cy <= 0) return;
    if (size.cx == shape_size_.cx && size.cy == shape_size_.cy && diameter == shape_diameter_) return;

    HRGN region = CreateRoundRectRgn(0, 0, size.cx, size.cy, diameter, diameter);
    if (!region) return;
    // SetWindowRgn takes ownership on success, and may send window-position messages.
    shape_size_ = size;
    shape_diameter_ = diameter;
    // bRedraw must stay FALSE. An interactive resize sends WM_SIZE per mouse
    // move, and letting each one redraw the whole window produced the flicker.
    if (!SetWindowRgn(hwnd_, region, FALSE)) {
        DeleteObject(region);
        shape_size_ = {};
        return;
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

// While the user drags an edge, keep the window rectangular. A rounded region
// applied on every WM_SIZE lags one step behind the pointer, which reads as a
// flickering window and as a top edge that refuses to follow the drag. The
// shape is restored in WM_EXITSIZEMOVE.
void MainWindow::ClearWindowShape() {
    if (!SetWindowRgn(hwnd_, nullptr, FALSE)) return;
    shape_size_ = {};
    shape_diameter_ = 0;
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::LayoutControls() {
    if (!hwnd_input_ || !hwnd_chat_) return;
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    float scale = platform::GetWindowDpiSafe(hwnd_) / 96.0f;
    auto P = [scale](float v) { return static_cast<int>(std::lround(v * scale)); };
    auto place = [&](HWND child, int x, int y, int width, int height) {
        RECT current{};
        GetWindowRect(child, &current);
        MapWindowPoints(nullptr, hwnd_, reinterpret_cast<POINT*>(&current), 2);
        const RECT next{x, y, x + width, y + height};
        if (!EqualRect(&current, &next)) {
            // During sizing, paint only after all children and the chat target
            // have their final bounds. Never blit the old editor over the chat.
            UINT flags = SWP_NOZORDER | SWP_NOACTIVATE;
            if (size_drag_) flags |= SWP_NOREDRAW | SWP_NOCOPYBITS;
            SetWindowPos(child, nullptr, x, y, width, height, flags);
        }
    };
    float W = rc.right / scale, H = rc.bottom / scale;
    if (W <= 0 || H <= 0) return;
    buttons_.clear();
    attachment_slots_.clear();
    auto add = [&](Id id, float x, float y, float w, float h, const wchar_t* tip,
                   const wchar_t* label = L"", bool active = false) {
        buttons_.push_back({id, D2D1::RectF(x, y, x + w, y + h), active, tip, label});
    };
    const float bottom = H - (compact_ ? 6.0f : 12.0f);
    const float toolbar_y = bottom - 36.0f;
    float nav_x = W - 42.0f;
    if (!sidebar_open_) {
        add(Id::Send, W-48, toolbar_y, 32, 32, L"");
        nav_x = W - 80.0f;
    }
    add(Id::Hide, nav_x, toolbar_y, 28, 32, L"收起并返回原窗口 (Esc)");
    nav_x -= 30;
    add(Id::Settings, nav_x, toolbar_y, 28, 32, key_configured_ ? L"设置" : L"设置 · 配置密钥");
    nav_x -= 30;
    add(Id::History, nav_x, toolbar_y, 28, 32,
        sidebar_open_ ? L"返回 (Esc)" : L"历史记录 (Ctrl+H)", L"", sidebar_open_);
    if (!messages_.empty() || sidebar_open_) {
        nav_x -= 30;
        add(Id::NewChat, nav_x, toolbar_y, 28, 32, L"新对话，保留当前草稿 (Ctrl+N)");
    }

    auto show = [](HWND child, bool wanted) {
        if (((GetWindowLongW(child, GWL_STYLE) & WS_VISIBLE) != 0) != wanted)
            ShowWindow(child, wanted ? SW_SHOWNA : SW_HIDE);
    };
    show(hwnd_sidebar_search_, sidebar_open_);
    show(hwnd_sidebar_list_, sidebar_open_ && !history_items_.empty());
    show(hwnd_input_, !sidebar_open_);
    bool reading = !sidebar_open_ && !messages_.empty();
    show(hwnd_chat_, reading);
    if (sidebar_open_) {
        sidebar_search_rect_ = D2D1::RectF(18, drag_strip_dip_, W-18, drag_strip_dip_+38);
        place(hwnd_sidebar_search_, P(32), P(drag_strip_dip_+8), P(W-64), P(22));
        place(hwnd_sidebar_list_, P(18), P(drag_strip_dip_+47), P(W-36),
              P(std::max(1.f, toolbar_y - drag_strip_dip_ - 53)));
    } else {
        const bool room_for_attachments = capture_state_.HasAnyAttachment() || hold_attachment_space_;
        float top = reading ? bottom - 114 - (room_for_attachments ? 42 : 0) : 0.0f;
        composer_rect_ = D2D1::RectF(12, top, W-12, bottom);
        if (reading) {
            int h = std::max(1, P(top-6) - P(drag_strip_dip_));
            place(hwnd_chat_, 1, P(drag_strip_dip_), rc.right-2, h);
            renderer_.Resize(hwnd_chat_, rc.right-2, h, scale);
        }
        float edit_top = reading ? top + 14 : drag_strip_dip_;
        if (capture_state_.HasAnyAttachment()) {
            const auto& state = capture_state_;
            size_t n = state.ImageCount() + (state.IsEncoding() ? 1 : 0);
            float sx = reading ? 25.0f : 16.0f, sy = reading ? top + 12 : drag_strip_dip_;
            float slot = std::min(n == 1 ? 171.f : 113.f, (W - 56 - static_cast<float>(n - 1)*5) / static_cast<float>(n));
            for (size_t i=0; i<n; ++i) {
                attachment_slots_.push_back(D2D1::RectF(sx, sy, sx+slot, sy+34));
                add(static_cast<Id>(static_cast<int>(Id::Remove1)+i), sx+slot-27, sy+4,
                    26, 26, i == 0 && state.HasAutoCapture() ? L"仅移除本次截图" : L"移除这张图片");
                sx += slot+5;
            }
            edit_top += 42;
        }
        const float edit_x = reading ? 25.0f : 13.0f;
        place(hwnd_input_, P(edit_x), P(edit_top), P(W - 2*edit_x),
                   P(std::max(24.f, toolbar_y - 6 - edit_top)));
        const float tool_x = reading ? 20.0f : 8.0f;
        add(Id::CaptureToggle, tool_x, toolbar_y, 63, 32, L"每次唤醒时截取前台窗口所在整屏", L"截图");
        add(Id::ThinkToggle, tool_x + 66, toolbar_y, 63, 32, L"切换深度思考", L"思考");
        add(Id::SearchToggle, tool_x + 132, toolbar_y, 63, 32, L"切换联网搜索", L"联网");
        footer_status_rect_ = D2D1::RectF(tool_x+204, toolbar_y, nav_x-6, toolbar_y+32);
    }
    UpdateButtonStates();

    if (chrome_rt_) {
        chrome_rt_->SetDpi(96.0f * scale, 96.0f * scale);
    }
    if (hwnd_tooltip_) {
        TOOLINFOW ti{};
        ti.cbSize = sizeof(ti);
        ti.hwnd = hwnd_;
        ti.uId = 1;
        GetClientRect(hwnd_, &ti.rect);
        SendMessageW(hwnd_tooltip_, TTM_NEWTOOLRECTW, 0, reinterpret_cast<LPARAM>(&ti));
    }

    InvalidateRect(hwnd_, nullptr, FALSE);
    InvalidateRect(hwnd_chat_, nullptr, FALSE);
}

// ---------------------------------------------------------------------------
// Direct2D Chrome & Vector Icon Rendering
// ---------------------------------------------------------------------------

bool MainWindow::EnsureChromeResources() {
    if (chrome_rt_) return true;

    if (!chrome_d2d_factory_) {
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, chrome_d2d_factory_.Put()))) {
            return false;
        }
    }
    if (!chrome_dwrite_factory_) {
        if (FAILED(DWriteCreateFactory(
                DWRITE_FACTORY_TYPE_SHARED,
                __uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown**>(chrome_dwrite_factory_.Put())))) {
            return false;
        }
    }
    if (!chrome_fmt_small_) {
        chrome_dwrite_factory_->CreateTextFormat(
            L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            13.0f, L"zh-cn", chrome_fmt_small_.Put());
        if (chrome_fmt_small_) {
            chrome_fmt_small_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            chrome_fmt_small_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
    }
    if (!stroke_round_) {
        D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
            D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
            D2D1_LINE_JOIN_ROUND);
        chrome_d2d_factory_->CreateStrokeStyle(props, nullptr, 0, stroke_round_.Put());
    }

    UINT dpi = platform::GetWindowDpiSafe(hwnd_);
    float scale = static_cast<float>(dpi) / 96.0f;

    D2D1_RENDER_TARGET_PROPERTIES rt_props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        96.0f * scale,
        96.0f * scale,
        D2D1_RENDER_TARGET_USAGE_NONE,
        D2D1_FEATURE_LEVEL_DEFAULT);

    if (FAILED(chrome_d2d_factory_->CreateDCRenderTarget(&rt_props, chrome_rt_.Put())) || !chrome_rt_) {
        return false;
    }
    chrome_rt_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    chrome_rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    return true;
}

void MainWindow::ReleaseChromeResources() {
    chrome_rt_.Reset();
    chrome_fmt_small_.Reset();
    stroke_round_.Reset();
}

void MainWindow::DrawVectorIcon(const ChromeButton& btn, ID2D1Brush* brush) {
    if (!chrome_rt_ || !brush) return;
    // Glyph coordinates are relative to the optical centre in DIPs.
    const float x = btn.label.empty() ? (btn.rect.left + btn.rect.right)*.5f : btn.rect.left+17;
    const float y = (btn.rect.top + btn.rect.bottom)*.5f;
    auto point = [=](float a, float b) { return D2D1::Point2F(x+a,y+b); };
    auto line = [&](float a, float b, float c, float d, float w = 1.55f) {
        chrome_rt_->DrawLine(point(a,b), point(c,d), brush, w, stroke_round_.Get());
    };
    auto ring = [&](float a, float b, float radius) {
        chrome_rt_->DrawEllipse(D2D1::Ellipse(point(a,b),radius,radius),brush,1.5f);
    };
    auto dot = [&](float a, float b, float radius) {
        chrome_rt_->FillEllipse(D2D1::Ellipse(point(a,b),radius,radius),brush);
    };
    if (IsRemove(btn.id)) {
        line(-3,-3,3,3); line(3,-3,-3,3);
        return;
    }
    switch (btn.id) {
        case Id::Hide:
            line(-6,-2,0,3,1.8f); line(0,3,6,-2,1.8f);
            break;
        case Id::History:
            if (btn.active) {
                line(-6,0,6,0); line(-6,0,-1,-5); line(-6,0,-1,5);
            } else {
                ring(0,0,6);
                line(0,-3,0,0); line(0,0,2.5f,1.5f);
            }
            break;
        case Id::Settings:
            line(-7,-4,-5,-4); ring(-2.5f,-4,2.25f); line(0,-4,7,-4);
            line(-7,4,0,4); ring(2.5f,4,2.25f); line(5,4,7,4);
            break;
        case Id::NewChat:
            line(-6,6,-5,2); line(-5,2,3,-6); line(3,-6,6,-3);
            line(6,-3,-2,5); line(-2,5,-6,6); line(1,-4,4,-1);
            line(2,6,7,6);
            break;
        case Id::CaptureToggle:
            for (float u : {-1.f,1.f}) for (float v : {-1.f,1.f}) {
                line(7*u,2.5f*v,7*u,6*v); line(7*u,6*v,3.5f*u,6*v);
            }
            dot(0,0,2.6f);
            break;
        case Id::ThinkToggle:
            line(-1,-6,1,-1); line(1,-1,5,1); line(5,1,1,3); line(1,3,-1,7);
            line(-1,7,-3,3); line(-3,3,-7,1); line(-7,1,-3,-1); line(-3,-1,-1,-6);
            line(4,-5,8,-5); line(6,-7,6,-3);
            break;
        case Id::SearchToggle:
            ring(0,0,6);
            chrome_rt_->DrawEllipse(D2D1::Ellipse(point(0,0),2.6f,6),brush,1.3f);
            line(-6,0,6,0,1.3f);
            break;
        case Id::Send:
            if (stream_running_) {
                chrome_rt_->FillRoundedRectangle(D2D1::RoundedRect({x-5,y-5,x+5,y+5},1.5f,1.5f),brush);
            } else if (capture_state_.IsSendWaiting()) {
                line(-4,-4,4,4,2); line(-4,4,4,-4,2);
            } else {
                line(0,5,0,-5,1.8f);
                line(-4,-1,0,-5,1.8f); line(0,-5,4,-1,1.8f);
            }
            break;
        default: break;
    }
}

void MainWindow::PaintChrome(HDC dc, const RECT& rc) {
    auto paint_background = [&] { FillRect(dc, &rc, bg_brush_); };
    if (!EnsureChromeResources()) {
        paint_background();
        return;
    }

    UINT dpi = platform::GetWindowDpiSafe(hwnd_);
    float scale = static_cast<float>(dpi) / 96.0f;
    // The viewport owns its own surface. Limit the chrome backing bitmap to
    // the composer so it stays the same size during vertical resize.
    RECT band = rc;
    if (!compact_ && !sidebar_open_ && composer_rect_.top > drag_strip_dip_) {
        band.top = static_cast<LONG>(std::floor(composer_rect_.top * scale));
        RECT above{0, 0, rc.right, band.top};
        FillRect(dc, &above, bg_brush_);
    }
    chrome_rt_->SetDpi(96.0f * scale, 96.0f * scale);
    if (FAILED(chrome_rt_->BindDC(dc, &band))) {
        ReleaseChromeResources();
        paint_background();
        return;
    }

    float W = static_cast<float>(rc.right - rc.left) / scale;

    platform::ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(chrome_rt_->CreateSolidColorBrush(ToD2DColor(palette_.text_primary), brush.Put()))) {
        paint_background();
        return;
    }
    auto ink = [&](uint32_t rgb) {
        brush->SetColor(ToD2DColor(rgb));
        return brush.Get();
    };
    auto label = [&](std::wstring_view s, D2D1_RECT_F r, uint32_t color) {
        auto fmt = chrome_fmt_small_.Get();
        if (fmt && !s.empty() && r.right > r.left)
            chrome_rt_->DrawText(s.data(), static_cast<UINT32>(s.size()), fmt, r, ink(color),
                                 D2D1_DRAW_TEXT_OPTIONS_CLIP | D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
    };
    auto fill = [&](D2D1_RECT_F r, float corner, uint32_t rgb) {
        chrome_rt_->FillRoundedRectangle(D2D1::RoundedRect(r,corner,corner), ink(rgb));
    };
    const auto& p = palette_;
    const uint32_t on_accent = p.bg_window;
    chrome_rt_->BeginDraw();
    chrome_rt_->SetTransform(D2D1::Matrix3x2F::Translation(0, -band.top / scale));
    chrome_rt_->Clear(ToD2DColor(p.bg_window));

    if (sidebar_open_) {
        fill(sidebar_search_rect_, 10, p.bg_input);
        if (history_items_.empty())
            label(L"没有匹配的对话", {22,drag_strip_dip_+47,W-18,drag_strip_dip_+85}, p.text_secondary);
    } else {
        if (!compact_) fill(composer_rect_, 14, p.bg_input);
        for (size_t i=0; i<attachment_slots_.size(); ++i) {
            auto r = attachment_slots_[i];
            fill(r, 8, p.bg_surface);
            bool screen = i == 0 && capture_state_.HasAutoCapture();
            bool preview = screen && thumb_bitmap_ && r.right-r.left >= 110;
            std::wstring text = screen ? (capture_state_.IsEncoding() ? L"处理中" : L"屏幕") :
                L"图 " + std::to_wstring(i + 1);
            if (screen && attachment_slots_.size() == 1)
                text = capture_state_.IsEncoding() ? L"正在准备截图" : L"当前屏幕";
            label(text, {r.left+(preview ? 56.f : 8.f),r.top,r.right-24,r.bottom},p.text_primary);
        }
        bool waiting = capture_state_.IsSendWaiting();
        if (!notice_.empty()) {
            label(notice_, footer_status_rect_, p.danger);
        } else if (waiting || stream_running_) {
            label(waiting ? L"等待截图" : L"正在回答", footer_status_rect_, p.text_secondary);
        }
    }
    for (const auto& b : buttons_) {
        bool hover = b.id == hovered_btn_ || b.id == pressed_btn_;
        if (b.id == Id::Send) {
            bool enabled = stream_running_ || capture_state_.HasAnyAttachment() || GetWindowTextLengthW(hwnd_input_);
            uint32_t color = stream_running_ ? p.text_primary :
                !enabled ? p.bg_hover : hover ? p.accent_hover : p.accent;
            fill(b.rect, 12, color);
            DrawVectorIcon(b, ink(!enabled ? p.icon_normal : on_accent));
            continue;
        }
        const bool toggle = b.id == Id::CaptureToggle || b.id == Id::ThinkToggle || b.id == Id::SearchToggle;
        if (toggle && b.active) {
            fill({b.rect.left, b.rect.top + 2, b.rect.right, b.rect.bottom - 2}, 6, p.bg_active_pill);
        } else if (!toggle && (b.active || hover)) {
            fill(b.rect, 16, b.active ? p.bg_active_pill : p.bg_hover);
        }
        uint32_t color = b.active ? p.accent : hover ? p.text_primary : p.icon_normal;
        if (IsRemove(b.id) && hover) color = p.danger;
        if (b.id == Id::Settings && !key_configured_) color = p.accent;
        DrawVectorIcon(b, ink(color));
        auto r = b.rect;
        r.left += 31;
        label(b.label, r, color);
    }
    HRESULT hr = chrome_rt_->EndDraw();
    if (FAILED(hr)) {
        ReleaseChromeResources();
        paint_background();
        return;
    }
    // The full strip is draggable. The dots only mark its centre.
    RECT grip{0, MulDiv(4,dpi,96), rc.right, MulDiv(static_cast<int>(drag_strip_dip_),dpi,96)};
    if (int saved = SaveDC(dc)) {
        SelectObject(dc, edit_font_);
        SetTextColor(dc, ToColorRef(p.icon_muted));
        SetBkMode(dc, TRANSPARENT);
        DrawTextW(dc, L"•\u2009•\u2009•", -1, &grip, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        RestoreDC(dc, saved);
    }
    if (thumb_bitmap_ && !attachment_slots_.empty() &&
        capture_state_.HasAutoCapture() && attachment_slots_[0].right-attachment_slots_[0].left >= 110) {
        BITMAP bm{};
        platform::UniqueMemDC src(CreateCompatibleDC(dc));
        if (src && GetObjectW(thumb_bitmap_, sizeof(bm), &bm)) {
            auto old = SelectObject(src.Get(), thumb_bitmap_);
            const auto& r = attachment_slots_[0];
            float ratio = std::min(44*scale/bm.bmWidth, 24*scale/bm.bmHeight);
            int w = std::max(1, static_cast<int>(bm.bmWidth*ratio));
            int h = std::max(1, static_cast<int>(bm.bmHeight*ratio));
            int saved = SaveDC(dc);
            if (saved) {
                SetStretchBltMode(dc, HALFTONE);
                SetBrushOrgEx(dc, 0, 0, nullptr);
            }
            StretchBlt(dc, static_cast<int>((r.left+28)*scale)-w/2, static_cast<int>((r.top+17)*scale)-h/2,
                       w,h,src.Get(),0,0,bm.bmWidth,bm.bmHeight,SRCCOPY);
            if (saved) RestoreDC(dc, saved);
            SelectObject(src.Get(),old);
        }
    }
}

ChromeBtnId MainWindow::HitTestButton(float dip_x, float dip_y) const {
    for (const auto& b : buttons_) {
        if (dip_x >= b.rect.left && dip_x <= b.rect.right &&
            dip_y >= b.rect.top && dip_y <= b.rect.bottom) {
            return b.id;
        }
    }
    return ChromeBtnId::None;
}

void MainWindow::UpdateHoverTooltip(ChromeBtnId hovered) {
    if (!hwnd_tooltip_) return;
    hover_text_.clear();
    for (const auto& b : buttons_) {
        if (b.id == hovered) {
            hover_text_ = b.tooltip;
            break;
        }
    }
    TOOLINFOW ti{};
    ti.cbSize = sizeof(ti);
    ti.hwnd = hwnd_;
    ti.uId = 1;
    ti.lpszText = hover_text_.data();
    SendMessageW(hwnd_tooltip_, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&ti));
}

void MainWindow::HandleButtonClick(ChromeBtnId id) {
    if (IsRemove(id)) {
        RemoveAttachment(static_cast<int>(id)-static_cast<int>(Id::Remove1));
        return;
    }
    if (id != Id::Send && id != Id::Hide) capture_state_.CancelSend();
    switch (id) {
        case ChromeBtnId::NewChat:
            StartNewConversation();
            break;
        case ChromeBtnId::History:
            SetHistoryOpen(!sidebar_open_);
            break;
        case ChromeBtnId::Settings:
            OpenSettings();
            break;
        case ChromeBtnId::Hide:
            HideToTray();
            break;
        case ChromeBtnId::ThinkToggle:
            settings_.thinking_enabled = !settings_.thinking_enabled;
            db_.SaveSettings(settings_);
            UpdateButtonStates();
            break;
        case ChromeBtnId::SearchToggle:
            settings_.web_search_enabled = !settings_.web_search_enabled;
            db_.SaveSettings(settings_);
            UpdateButtonStates();
            break;
        case ChromeBtnId::CaptureToggle:
            settings_.auto_capture_enabled = !settings_.auto_capture_enabled;
            db_.SaveSettings(settings_);
            if (!settings_.auto_capture_enabled && capture_state_.HasAutoCapture()) {
                capture_state_.CancelAutoCapture();
                SetThumbnailBitmap(nullptr);
                // Removing the last automatic attachment must not resize the panel or chat.
                hold_attachment_space_ = !capture_state_.HasAnyAttachment();
                notice_.clear();
                UpdateAttachmentBar();
            } else {
                if (!settings_.auto_capture_enabled && notice_ == L"截图失败") notice_.clear();
                UpdateButtonStates();
            }
            UpdateHoverTooltip(hovered_btn_);
            break;
        case Id::Send:
            if (stream_running_) StopStreaming();
            else if (capture_state_.IsSendWaiting()) {
                capture_state_.CancelSend();
                UpdateButtonStates();
            } else SendCurrentInput();
            if (visible_) SetFocus(hwnd_input_);
            break;
        default:
            break;
    }
}

// ---------------------------------------------------------------------------
// Auto-Capture on Wake & Async Encoding
// ---------------------------------------------------------------------------

void MainWindow::CaptureFailed() {
    capture_state_.CancelAutoCapture();
    SetThumbnailBitmap(nullptr);
    notice_ = L"截图失败";
    UpdateAttachmentBar();
}

void MainWindow::RemoveAttachment(size_t slot) {
    if (slot == 0 && capture_state_.HasAutoCapture()) {
        capture_state_.CancelAutoCapture();
        SetThumbnailBitmap(nullptr);
    } else {
        capture_state_.RemoveReadyImage(slot - (capture_state_.IsEncoding() ? 1 : 0));
    }
    notice_.clear();
    UpdateAttachmentBar();
    SetFocus(hwnd_input_);
}

void MainWindow::BeginAsyncEncodeCapture(capture::RawScreenBitmap raw) {
    if (!raw) { CaptureFailed(); return; }
    notice_.clear();
    uint64_t gen = capture_state_.BeginAsyncCapture(raw.width, raw.height);
    if (!gen) {
        notice_ = L"图片已满";
        SetThumbnailBitmap(nullptr);
        UpdateAttachmentBar();
        return;
    }

    UINT dpi = platform::GetWindowDpiSafe(hwnd_);
    int tw = MulDiv(44, static_cast<int>(dpi), 96);
    int th = MulDiv(24, static_cast<int>(dpi), 96);
    HBITMAP thumb = capture::ScreenCapture::CreateThumbnailBitmap(raw.hbm, raw.width, raw.height, tw, th);
    SetThumbnailBitmap(thumb);

    UpdateAttachmentBar();

    auto bridge = capture_bridge_;
    {
        std::lock_guard lock(bridge->mutex);
        bridge->queued = std::move(raw);
        bridge->queued_gen = gen;
        if (bridge->worker_running) return;
        bridge->worker_running = true;
    }
    try {
        std::thread(EncodeScreens, bridge).detach();
    } catch (const std::system_error&) {
        {
            std::lock_guard lock(bridge->mutex);
            bridge->queued.Reset();
            bridge->worker_running = false;
        }
        CaptureFailed();
    }
}

void MainWindow::EncodeScreens(std::shared_ptr<AsyncCaptureBridge> bridge) {
    for (;;) {
        capture::RawScreenBitmap frame;
        uint64_t gen;
        {
            std::lock_guard lock(bridge->mutex);
            if (!bridge->queued || !bridge->alive.load()) {
                bridge->worker_running = false;
                return;
            }
            frame = std::move(bridge->queued);
            gen = bridge->queued_gen;
        }
        std::optional<ImageAttachment> encoded;
        try {
            encoded = capture::ScreenCapture::EncodeHBitmap(frame.hbm);
        } catch (...) {
            platform::LogDiagnostic("capture_encode", "encoding failed");
        }
        frame.Reset();
        {
            std::lock_guard lock(bridge->mutex);
            if (bridge->queued || !bridge->alive.load()) continue;
            bridge->completed_gen = gen;
            bridge->completed_image = std::move(encoded);
            bridge->has_result = true;
        }
        if (bridge->alive.load() && bridge->hwnd)
            PostMessageW(bridge->hwnd, kMsgCaptureEncoded, 0, 0);
    }
}

void MainWindow::HandleAsyncCaptureCompleted() {
    uint64_t gen = 0;
    std::optional<ImageAttachment> encoded;
    bool has_res = false;
    {
        std::lock_guard<std::mutex> lock(capture_bridge_->mutex);
        if (capture_bridge_->has_result) {
            gen = capture_bridge_->completed_gen;
            encoded = std::move(capture_bridge_->completed_image);
            capture_bridge_->completed_image.reset();
            capture_bridge_->has_result = false;
            has_res = true;
        }
    }
    if (!has_res || gen != capture_state_.Generation() || !capture_state_.IsEncoding()) return;
    if (!encoded || encoded->base64_data.empty()) { CaptureFailed(); return; }
    bool should_send_now = capture_state_.CompleteAsyncCapture(gen, std::move(encoded));
    UpdateAttachmentBar();

    if (should_send_now) {
        SendCurrentInput();
    }
}

void MainWindow::ToggleVisibility() {
    if (visible_) {
        HideToTray();
    } else {
        ShowAndFocus();
    }
}

void MainWindow::SelectWakeGreeting() {
    static std::minstd_rand rng{static_cast<unsigned int>(GetTickCount64()) ^ GetCurrentProcessId()};
    const bool has_previous = greeting_index_ < kGreetings.size();
    std::uniform_int_distribution<size_t> choose(0, kGreetings.size() - (has_previous ? 2 : 1));
    size_t index = choose(rng);
    if (has_previous && index >= greeting_index_) ++index;
    greeting_index_ = index;
}

void MainWindow::ShowAndFocus() {
    bool waking_from_hidden = !visible_;
    capture::RawScreenBitmap pre_show_capture;

    struct CloakGuard {
        HWND hwnd = nullptr;
        bool cloaked = false;
        ~CloakGuard() {
            if (cloaked && hwnd) {
                BOOL uncloak = FALSE;
                DwmSetWindowAttribute(hwnd, 13 /* DWMWA_CLOAK */, &uncloak, sizeof(uncloak));
            }
        }
        void UncloakNow() {
            if (cloaked && hwnd) {
                BOOL uncloak = FALSE;
                DwmSetWindowAttribute(hwnd, 13 /* DWMWA_CLOAK */, &uncloak, sizeof(uncloak));
                cloaked = false;
            }
        }
    } cloak_guard{hwnd_, false};

    if (waking_from_hidden) {
        SelectWakeGreeting();
        hold_attachment_space_ = false;
        if (sidebar_open_) {
            sidebar_open_ = false;
            KillTimer(hwnd_, kTimerSearch);
        }
        focus_.CapturePreviousForeground(hwnd_);

        const HMONITOR monitor = platform::ActiveMonitor();
        if (settings_.auto_capture_enabled) {
            pre_show_capture = capture::ScreenCapture::CaptureRawFullScreen(monitor);
        }
        compact_ = messages_.empty() && !sidebar_open_;
        int height = compact_ ? compact_height_ + ((pre_show_capture || capture_state_.HasAnyAttachment()) ? 42 : 0)
                              : settings_.window_height;
        placing_wake_window_ = true;
        platform::PlaceWakeWindow(hwnd_, monitor, settings_.window_width, height);
        placing_wake_window_ = false;

        BOOL cloak = TRUE;
        if (SUCCEEDED(DwmSetWindowAttribute(hwnd_, 13 /* DWMWA_CLOAK */, &cloak, sizeof(cloak)))) {
            cloak_guard.cloaked = true;
        }
    }

    visible_ = true;
    if (waking_from_hidden && settings_.auto_capture_enabled) {
        BeginAsyncEncodeCapture(std::move(pre_show_capture));
    } else {
        LayoutControls();
    }

    focus_.BringToFront(hwnd_);
    if (waking_from_hidden) {
        RedrawWindow(hwnd_, nullptr, nullptr,
                     RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
        DwmFlush();
        cloak_guard.UncloakNow();
    } else {
        InvalidateRect(hwnd_, nullptr, FALSE);
        InvalidateRect(hwnd_chat_, nullptr, FALSE);
    }

    SetFocus(sidebar_open_ ? hwnd_sidebar_search_ : hwnd_input_);
}

void MainWindow::HideToTray() {
    if (!visible_) return;
    visible_ = false;
    hovered_btn_ = ChromeBtnId::None;
    pressed_btn_ = ChromeBtnId::None;
    KillTimer(hwnd_, kTimerStreamRepaint);
    stream_timer_active_ = false;

    // A pending "dirty" tick otherwise prevents all future posts until completion.
    if (stream_running_) FlushPendingStreamDeltas();
    focus_.RestorePrevious(hwnd_);

    // Release render targets without forcing Windows to evict the hot working set.
    ReleaseChromeResources();
    renderer_.ReleaseDeviceResources();
    for (auto& msg : messages_) db_.DeferImages(msg);
    db_.ShrinkMemory();

}

void MainWindow::ExitApplication() {
    exiting_ = true;
    if (capture_bridge_) {
        capture_bridge_->alive.store(false, std::memory_order_release);
    }
    if (stream_bridge_) {
        stream_bridge_->alive.store(false, std::memory_order_release);
    }
    StopStreaming();
    http_.Cancel();
    RECT rc{};
    if (visible_ && GetWindowRect(hwnd_, &rc)) {
        UINT dpi = platform::GetWindowDpiSafe(hwnd_);
        settings_.window_width = MulDiv(rc.right - rc.left, 96, static_cast<int>(dpi));
        if (!compact_) settings_.window_height = MulDiv(rc.bottom - rc.top, 96, static_cast<int>(dpi));
    }
    db_.SaveSettings(settings_);
    tray_.Destroy();
    hotkey_.Unregister();
    DestroyWindow(hwnd_);
    PostQuitMessage(0);
}

void MainWindow::RegisterConfiguredHotkey(bool show_conflict_alert) {
    platform::HotkeySpec spec{settings_.hotkey_modifiers, settings_.hotkey_vk};
    auto res = hotkey_.RegisterToggle(hwnd_, spec);
    if (!res.success && show_conflict_alert) {
        std::string msg = res.conflict_message;
        if (!res.fallback_suggestions.empty()) {
            msg += "\n推荐可用替代快捷键：" + platform::FormatHotkey(res.fallback_suggestions[0]);
        }
        tray_.ShowBalloon(L"FlashAsk 快捷键冲突", utf8::ToWide(msg));
    }
}

void MainWindow::SetHistoryOpen(bool open) {
    capture_state_.CancelSend();
    pressed_history_row_ = -1;
    sidebar_open_ = open;
    KillTimer(hwnd_, kTimerSearch);
    if (open) RefreshHistoryList();
    FitWindow();
    LayoutControls();
    SetFocus(open ? hwnd_sidebar_search_ : hwnd_input_);
    if (open) SendMessageW(hwnd_sidebar_search_, EM_SETSEL, 0, -1);
}

void MainWindow::StartNewConversation(bool keep_draft) {
    StopStreaming();
    hold_attachment_space_ = false;
    active_conv_id_ = 0;
    messages_.clear();
    scroll_y_ = 0;
    pending_scroll_to_msg_ = -1;
    auto_scroll_ = true;
    renderer_.ReleaseDeviceResources();
    if (!keep_draft) {
        SetWindowTextW(hwnd_input_, L"");
        ClearPendingImage();
    }
    SetHistoryOpen(false);
}

void MainWindow::RefreshHistoryList() {
    pressed_history_row_ = -1;
    int len = GetWindowTextLengthW(hwnd_sidebar_search_);
    std::wstring query(len, L'\0');
    if (len) GetWindowTextW(hwnd_sidebar_search_, query.data(), len+1);
    history_items_ = query.empty()
        ? db_.ListConversations(kHistoryPageSize, 0)
        : db_.SearchConversations(utf8::FromWide(query), kHistoryPageSize);
    // WM_SETREDRAW can change WS_VISIBLE, so update visibility after populating the list.
    SendMessageW(hwnd_sidebar_list_, WM_SETREDRAW, FALSE, 0);
    SendMessageW(hwnd_sidebar_list_, LB_RESETCONTENT, 0, 0);
    for (const auto& item : history_items_) {
        auto title = utf8::ToWide(item.title);
        SendMessageW(hwnd_sidebar_list_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(title.c_str()));
    }
    if (!history_items_.empty()) SendMessageW(hwnd_sidebar_list_, LB_SETCURSEL, 0, 0);
    SendMessageW(hwnd_sidebar_list_, WM_SETREDRAW, TRUE, 0);
    if (sidebar_open_ && history_items_.empty() && GetFocus() == hwnd_sidebar_list_)
        SetFocus(hwnd_sidebar_search_);
    ShowWindow(hwnd_sidebar_list_, sidebar_open_ && !history_items_.empty() ? SW_SHOWNA : SW_HIDE);
    InvalidateRect(hwnd_sidebar_list_, nullptr, TRUE);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::OpenSelectedConversation() {
    auto sel = SendMessageW(hwnd_sidebar_list_, LB_GETCURSEL, 0, 0);
    if (sel >= 0 && static_cast<size_t>(sel) < history_items_.size())
        LoadConversation(history_items_[sel].id);
}

void MainWindow::ShowHistoryMenu(LPARAM position) {
    HWND list = hwnd_sidebar_list_;
    POINT point{GET_X_LPARAM(position), GET_Y_LPARAM(position)};
    if (point.x == -1 && point.y == -1) {
        auto row = SendMessageW(list, LB_GETCURSEL, 0, 0);
        RECT rect{};
        if (row == LB_ERR || SendMessageW(list, LB_GETITEMRECT, row, reinterpret_cast<LPARAM>(&rect)) == LB_ERR)
            return;
        point = {rect.left, rect.bottom};
        ClientToScreen(list, &point);
    } else {
        POINT client = point;
        ScreenToClient(list, &client);
        int row = HistoryRowAt(list, client);
        if (row < 0) return;
        SendMessageW(list, LB_SETCURSEL, row, 0);
        SetFocus(list);
    }

    auto row = SendMessageW(list, LB_GETCURSEL, 0, 0);
    if (row < 0 || static_cast<size_t>(row) >= history_items_.size()) return;
    auto item = history_items_[row];
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, 1, L"删除对话");
    UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, hwnd_, nullptr);
    DestroyMenu(menu);
    if (command == 1 && sidebar_open_) DeleteConversation(std::move(item));
}

void MainWindow::LoadConversation(int64_t id) {
    if (id <= 0) return;
    if (id != active_conv_id_) {
        StopStreaming();
        auto rows = db_.GetRecentMessages(id, 200, true);
        active_conv_id_ = id;
        messages_ = std::move(rows);
        scroll_y_ = 0;
        pending_scroll_to_msg_ = -1;
        auto_scroll_ = true;
        renderer_.InvalidateLayout();
    }
    SetHistoryOpen(false);
}

void MainWindow::DeleteSelectedConversation() {
    auto sel = SendMessageW(hwnd_sidebar_list_, LB_GETCURSEL, 0, 0);
    if (sel < 0 || static_cast<size_t>(sel) >= history_items_.size()) return;
    DeleteConversation(history_items_[sel]);
}

void MainWindow::DeleteConversation(ConversationSummary item) {
    auto question = L"删除「" + utf8::ToWide(item.title) + L"」及其本地消息和附件？";
    if (MessageBoxW(hwnd_, question.c_str(), L"删除对话", MB_YESNO | MB_DEFBUTTON2 | MB_ICONWARNING) != IDYES) return;
    if (active_conv_id_ == item.id) StopStreaming();
    if (!db_.DeleteConversation(item.id)) {
        MessageBoxW(hwnd_, L"未能删除对话，请重试。", L"FlashAsk", MB_ICONERROR);
        return;
    }
    if (active_conv_id_ == item.id) StartNewConversation();
    else RefreshHistoryList();
}

void MainWindow::TryPasteClipboardImage() {
    bool added = false;
    size_t remain = capture_state_.AvailableSlots();
    if (remain == 0) { notice_ = L"最多附 6 张"; UpdateButtonStates(); return; }

    if (IsClipboardFormatAvailable(CF_BITMAP)) {
        auto img = capture::ScreenCapture::CaptureFromClipboard(hwnd_);
        if (img.has_value() && capture_state_.AddReadyImage(std::move(*img))) {
            added = true;
        }
    } else if (IsClipboardFormatAvailable(CF_HDROP)) {
        auto imgs = capture::ScreenCapture::CaptureFilesFromClipboard(hwnd_, remain);
        for (auto& img : imgs) {
            if (capture_state_.AddReadyImage(std::move(img))) added = true;
        }
    }

    notice_ = added ? L"" : (capture_state_.AvailableSlots() ? L"无法读取图片" : L"最多附 6 张");
    UpdateButtonStates();
    if (added) {
        UpdateAttachmentBar();
    }
}

void MainWindow::HandleDroppedFiles(HDROP hdrop) {
    if (!hdrop) return;
    UINT count = DragQueryFileW(hdrop, 0xFFFFFFFF, nullptr, 0);
    bool added = false;
    for (UINT i = 0; i < count; ++i) {
        if (!capture_state_.AvailableSlots()) break;
        UINT len = DragQueryFileW(hdrop, i, nullptr, 0);
        if (len == 0 || len >= 4096) continue;
        std::wstring path(len, L'\0');
        DragQueryFileW(hdrop, i, path.data(), len + 1);
        auto img = capture::ScreenCapture::EncodeFromFile(path);
        if (img.has_value() && capture_state_.AddReadyImage(std::move(*img))) {
            added = true;
        }
    }
    DragFinish(hdrop);
    notice_ = added ? L"" : (capture_state_.AvailableSlots() ? L"无法读取图片" : L"最多附 6 张");
    UpdateButtonStates();
    if (added) {
        UpdateAttachmentBar();
        if (visible_) SetFocus(hwnd_input_);
    }
}

void MainWindow::ClearPendingImage() {
    hold_attachment_space_ = false;
    capture_state_.Clear();
    SetThumbnailBitmap(nullptr);
    UpdateAttachmentBar();
    UpdateButtonStates();
}

void MainWindow::SendCurrentInput() {
    if (stream_running_ || sidebar_open_ || capture_state_.IsSendWaiting() || ime_composing_) return;

    int len = GetWindowTextLengthW(hwnd_input_);
    std::wstring wtext(static_cast<size_t>(len), L'\0');
    if (len > 0) {
        GetWindowTextW(hwnd_input_, wtext.data(), len + 1);
    }
    std::string text = utf8::FromWide(wtext);
    while (!text.empty() && (text.back() == '\r' || text.back() == '\n' || text.back() == ' ')) {
        text.pop_back();
    }

    if (text.empty() && !capture_state_.HasAnyAttachment()) {
        return;
    }

    if (!security::CredentialStore::HasApiKey()) {
        OpenSettings();
        return;
    }
    notice_.clear();
    if (capture_state_.RequestSendWaitIfEncoding()) {
        UpdateButtonStates();
        return;
    }

    if (active_conv_id_ == 0) {
        std::string title = network::GenerateLocalTitle(text.empty() ? "屏幕提问" : text);
        active_conv_id_ = db_.CreateConversation(title);
        if (!active_conv_id_) { notice_ = L"保存失败"; UpdateButtonStates(); return; }
    }

    Message user_msg;
    user_msg.conversation_id = active_conv_id_;
    user_msg.role = MessageRole::User;
    user_msg.content = text;
    user_msg.status = MessageStatus::Complete;
    user_msg.created_at = NowSec();

    user_msg.images = capture_state_.ReadyImages();
    user_msg.id = db_.InsertMessage(user_msg);
    if (!user_msg.id) { notice_ = L"保存失败"; UpdateButtonStates(); return; }
    // Keep the new attachment hot for the first thumbnail and request only.
    for (auto& msg : messages_) db_.DeferImages(msg);
    messages_.push_back(std::move(user_msg));
    notice_.clear();
    SetWindowTextW(hwnd_input_, L"");
    ClearPendingImage();
    StartStreamForCurrentConversation();
}

void MainWindow::RegenerateLastReply() {
    if (stream_running_ || messages_.empty()) return;
    if (!security::CredentialStore::HasApiKey()) { OpenSettings(); return; }
    if (messages_.back().role == MessageRole::Assistant) {
        if (!db_.DeleteMessage(messages_.back().id)) return;
        messages_.pop_back();
        renderer_.InvalidateLayout();
    }
    if (!messages_.empty() && messages_.back().role == MessageRole::User) {
        StartStreamForCurrentConversation();
    }
}

void MainWindow::StartStreamForCurrentConversation() {
    std::string api_key = security::CredentialStore::LoadApiKey();
    if (api_key.empty()) {
        OpenSettings();
        return;
    }


    Message assistant_msg;
    assistant_msg.conversation_id = active_conv_id_;
    assistant_msg.role = MessageRole::Assistant;
    assistant_msg.status = MessageStatus::Streaming;
    assistant_msg.created_at = NowSec();
    assistant_msg.id = db_.InsertMessage(assistant_msg);
    if (!assistant_msg.id) {
        SecureZeroMemory(api_key.data(), api_key.size());
        notice_ = L"保存失败";
        UpdateButtonStates();
        return;
    }
    messages_.push_back(std::move(assistant_msg));

    streaming_conv_id_ = active_conv_id_;
    streaming_msg_idx_ = messages_.size() - 1;
    stream_running_ = true;

    auto bridge = stream_bridge_;
    {
        std::lock_guard<std::mutex> lock(bridge->mutex);
        bridge->dirty = false;
        bridge->pending_content.clear();
        bridge->pending_reasoning.clear();
        bridge->pending_tool_calls.clear();
        bridge->pending_citations.clear();
        bridge->pending_usage.reset();
        bridge->pending_error.clear();
        bridge->has_finished = false;
        bridge->finished_gen = 0;
        bridge->finished_cancelled = false;
    }

    pending_scroll_to_msg_ = (streaming_msg_idx_ > 0) ? static_cast<int>(streaming_msg_idx_ - 1) : 0;
    auto_scroll_ = false;
    UpdateButtonStates();
    if (visible_) {
        InvalidateRect(hwnd_chat_, nullptr, FALSE);
    }

    network::ChatRequestOptions opts;
    opts.thinking_enabled = settings_.thinking_enabled;
    opts.web_search_enabled = settings_.web_search_enabled;
    opts.low_detail_history_images = settings_.low_detail_history_images;

    network::StreamCallbacks cb;
    cb.on_delta = [bridge](uint64_t gen, const network::StreamDelta& d) {
        if (!bridge->alive.load(std::memory_order_acquire)) return;
        bool should_post = false;
        {
            std::lock_guard<std::mutex> lock(bridge->mutex);
            if (gen != bridge->active_gen) return;
            if (!d.content_delta.empty()) bridge->pending_content.append(d.content_delta);
            if (!d.reasoning_delta.empty()) bridge->pending_reasoning.append(d.reasoning_delta);
            if (!d.server_tool_calls_json.empty()) bridge->pending_tool_calls = d.server_tool_calls_json;
            if (!d.citations.empty()) bridge->pending_citations = d.citations;
            if (d.usage.has_value()) bridge->pending_usage = d.usage;
            if (!bridge->dirty) {
                bridge->dirty = true;
                should_post = true;
            }
        }
        if (should_post && bridge->alive.load(std::memory_order_acquire) && bridge->hwnd) {
            PostMessageW(bridge->hwnd, kMsgStreamTick, 0, 0);
        }
    };
    cb.on_error = [bridge](uint64_t gen, const network::ApiError& err) {
        if (!bridge->alive.load(std::memory_order_acquire)) return;
        std::lock_guard<std::mutex> lock(bridge->mutex);
        if (gen != bridge->active_gen) return;
        bridge->pending_error = err.user_friendly_message;
    };
    cb.on_complete = [bridge](uint64_t gen, bool cancelled) {
        if (!bridge->alive.load(std::memory_order_acquire)) return;
        {
            std::lock_guard<std::mutex> lock(bridge->mutex);
            if (gen != bridge->active_gen) return;
            bridge->has_finished = true;
            bridge->finished_gen = gen;
            bridge->finished_cancelled = cancelled;
        }
        if (bridge->alive.load(std::memory_order_acquire) && bridge->hwnd) {
            PostMessageW(bridge->hwnd, kMsgStreamFinished, cancelled ? 1 : 0, 0);
        }
    };

    // Reserve generation before worker emits callbacks: lock bridge->mutex around StartChatStream
    uint64_t gen = 0;
    {
        std::lock_guard<std::mutex> lock(bridge->mutex);
        gen = http_.StartChatStream(api_key, messages_, opts, std::move(cb));
        active_stream_gen_ = gen;
        bridge->active_gen = gen;
    }
    SecureZeroMemory(api_key.data(), api_key.size());

    if (gen == 0) {
        stream_running_ = false;
        if (streaming_msg_idx_ < messages_.size()) {
            messages_[streaming_msg_idx_].status = MessageStatus::Error;
            messages_[streaming_msg_idx_].error_message = "启动流式请求失败";
            db_.UpdateMessage(messages_[streaming_msg_idx_]);
        }
        UpdateButtonStates();
    }
}

void MainWindow::StopStreaming() {
    if (!stream_running_) return;
    http_.Cancel();
    stream_running_ = false;
    active_stream_gen_ = 0;
    KillTimer(hwnd_, kTimerStreamRepaint);
    stream_timer_active_ = false;
    {
        std::lock_guard<std::mutex> lock(stream_bridge_->mutex);
        stream_bridge_->active_gen = 0;
        stream_bridge_->has_finished = false;
    }
    FlushPendingStreamDeltas();
    if (streaming_conv_id_ == active_conv_id_ && streaming_msg_idx_ < messages_.size()) {
        auto& m = messages_[streaming_msg_idx_];
        if (m.status == MessageStatus::Streaming) {
            m.status = MessageStatus::Aborted;
            db_.UpdateMessage(m);
        }
    }
    UpdateButtonStates();
    if (visible_) {
        InvalidateRect(hwnd_chat_, nullptr, FALSE);
    }
}

void MainWindow::FlushPendingStreamDeltas() {
    std::string content_delta;
    std::string reasoning_delta;
    std::string tool_calls;
    std::vector<Citation> citations;
    std::optional<UsageStats> usage;

    {
        std::lock_guard<std::mutex> lock(stream_bridge_->mutex);
        content_delta.swap(stream_bridge_->pending_content);
        reasoning_delta.swap(stream_bridge_->pending_reasoning);
        if (!stream_bridge_->pending_tool_calls.empty()) tool_calls.swap(stream_bridge_->pending_tool_calls);
        if (!stream_bridge_->pending_citations.empty()) citations.swap(stream_bridge_->pending_citations);
        if (stream_bridge_->pending_usage.has_value()) {
            usage = stream_bridge_->pending_usage;
            stream_bridge_->pending_usage.reset();
        }
        stream_bridge_->dirty = false;
    }

    if (streaming_conv_id_ == active_conv_id_ && streaming_msg_idx_ < messages_.size()) {
        auto& m = messages_[streaming_msg_idx_];
        if (!content_delta.empty()) m.content.append(content_delta);
        if (!reasoning_delta.empty()) m.reasoning_content.append(reasoning_delta);
        if (!tool_calls.empty()) m.server_tool_calls_json = std::move(tool_calls);
        if (!citations.empty()) m.citations = std::move(citations);
        if (usage.has_value()) m.usage = *usage;
    }

    if (visible_) {
        InvalidateRect(hwnd_chat_, nullptr, FALSE);
    }
}

void MainWindow::OpenImagePreview(const ImageAttachment& img, int64_t key_id) {
    if (img.base64_data.empty()) return;
    try {
        auto bytes = capture::Base64Decode(img.base64_data);
        if (bytes.empty()) return;

        auto dir = PreviewDirectory();
        if (dir.empty()) return;
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (ec || !PrunePreviews(dir, 9)) return;

        const wchar_t* ext = (img.mime_type == "image/jpeg") ? L".jpg" : L".png";
        std::filesystem::path out_path = dir / (L"shot_" + std::to_wstring(key_id) + ext);
        {
            std::ofstream ofs(out_path, std::ios::binary | std::ios::trunc);
            if (!ofs) return;
            ofs.write(reinterpret_cast<const char*>(bytes.data()),
                      static_cast<std::streamsize>(bytes.size()));
        }

        ShellExecuteW(hwnd_, L"open", out_path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    } catch (const std::exception& ex) {
        platform::LogDiagnostic("open_image_preview", ex.what());
    } catch (...) {
        platform::LogDiagnostic("open_image_preview", "unknown exception");
    }
}

void MainWindow::OpenSettings() {
    capture_state_.CancelSend();
    auto res = ShowSettingsDialog(hwnd_, settings_);
    key_configured_ = security::CredentialStore::HasApiKey();
    LayoutControls();
    SetFocus(sidebar_open_ ? hwnd_sidebar_search_ : hwnd_input_);
    if (!res.saved) return;

    bool hotkey_changed = (res.settings.hotkey_modifiers != settings_.hotkey_modifiers ||
                           res.settings.hotkey_vk != settings_.hotkey_vk);
    auto previous = hotkey_.Current();
    bool had_hotkey = hotkey_.IsRegistered();
    settings_ = res.settings;
    if (hotkey_changed || !had_hotkey) {
        RegisterConfiguredHotkey(true);
        if (!hotkey_.IsRegistered() && had_hotkey) {
            settings_.hotkey_modifiers = previous.modifiers;
            settings_.hotkey_vk = previous.vk;
            RegisterConfiguredHotkey(true);
        }
    }
    if (!db_.SaveSettings(settings_))
        MessageBoxW(hwnd_, L"本地偏好未能保存。", L"FlashAsk", MB_ICONWARNING);
    ApplyTheme();
    if (res.clear_history_requested) {
        StopStreaming();
        if (db_.ClearAllHistory()) {
            StartNewConversation(false);
            history_items_.clear();
            SendMessageW(hwnd_sidebar_list_, LB_RESETCONTENT, 0, 0);
            SetWindowTextW(hwnd_sidebar_search_, L"");
            if (!PrunePreviews(PreviewDirectory(), 0))
                MessageBoxW(hwnd_, L"历史已清空，部分预览文件无法删除。请关闭图片查看器后重试。", L"FlashAsk", MB_ICONWARNING);
        }
        else MessageBoxW(hwnd_, L"清空失败，请重试。", L"FlashAsk", MB_ICONERROR);
    }
}

void MainWindow::CopyTextToClipboard(const std::string& utf8_text) {
    if (utf8_text.empty()) return;
    std::wstring wide = utf8::ToWide(utf8_text);
    if (!OpenClipboard(hwnd_)) return;
    EmptyClipboard();
    size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (hg) {
        void* dst = GlobalLock(hg);
        if (dst) {
            memcpy(dst, wide.c_str(), bytes);
            GlobalUnlock(hg);
            SetClipboardData(CF_UNICODETEXT, hg);
        } else {
            GlobalFree(hg);
        }
    }
    CloseClipboard();
}

LRESULT CALLBACK MainWindow::HistoryListSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                                     UINT_PTR subclass_id, DWORD_PTR data) {
    auto* self = reinterpret_cast<MainWindow*>(data);
    switch (msg) {
        case WM_LBUTTONDOWN:
            self->pressed_history_row_ = HistoryRowAt(hwnd, {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
            break;
        case WM_LBUTTONUP: {
            int pressed = self->pressed_history_row_;
            self->pressed_history_row_ = -1;
            if (pressed < 0) break;
            int released = HistoryRowAt(hwnd, {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)});
            LRESULT result = DefSubclassProc(hwnd, msg, wp, lp);
            if (released == pressed && self->sidebar_open_) {
                SendMessageW(hwnd, LB_SETCURSEL, released, 0);
                SendMessageW(self->hwnd_, WM_COMMAND, MAKEWPARAM(kIdSidebarList, kHistoryOpenClick),
                             reinterpret_cast<LPARAM>(hwnd));
            }
            return result;
        }
        case WM_CAPTURECHANGED:
            self->pressed_history_row_ = -1;
            break;
        case WM_RBUTTONUP: {
            POINT point{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ClientToScreen(hwnd, &point);
            SendMessageW(self->hwnd_, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(hwnd),
                         MAKELPARAM(point.x, point.y));
            return 0;
        }
        case WM_NCDESTROY:
            RemoveWindowSubclass(hwnd, HistoryListSubclassProc, subclass_id);
            break;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

LRESULT CALLBACK MainWindow::StaticWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    MainWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<MainWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) {
        try {
            return self->HandleMessage(msg, wp, lp);
        } catch (const std::exception& ex) {
            platform::LogDiagnostic("main_wndproc", ex.what());
        } catch (...) {
            platform::LogDiagnostic("main_wndproc", "unknown exception");
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CALLBACK MainWindow::ChatViewportProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    MainWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<MainWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            bool painted = false;
            try {
                painted = self->renderer_.Render(hwnd, self->messages_, self->stream_running_,
                                       self->scroll_y_, self->total_doc_height_,
                                       self->pending_scroll_to_msg_, self->auto_scroll_);
                if (painted) self->pending_scroll_to_msg_ = -1;
            } catch (const std::exception& ex) {
                platform::LogDiagnostic("chat_render", ex.what());
            } catch (...) {
                platform::LogDiagnostic("chat_render", "unknown exception");
            }
            if (!painted) FillRect(dc, &ps.rcPaint, self->bg_brush_);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_DROPFILES:
            self->HandleDroppedFiles(reinterpret_cast<HDROP>(wp));
            return 0;

        case WM_ERASEBKGND:
            return 1;
        case WM_MOUSEWHEEL: {
            int delta = GET_WHEEL_DELTA_WPARAM(wp);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            float scale = static_cast<float>(platform::GetWindowDpiSafe(hwnd)) / 96.0f;
            float vh = static_cast<float>(rc.bottom - rc.top) / scale;
            float max_scroll = std::max(0.0f, self->total_doc_height_ - vh);
            self->scroll_y_ = std::clamp(self->scroll_y_ - (static_cast<float>(delta) / 120.0f) * 48.0f,
                                         0.0f, max_scroll);
            self->auto_scroll_ = (self->scroll_y_ >= max_scroll - 16.0f);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_LBUTTONDOWN: {
            float scale = static_cast<float>(platform::GetWindowDpiSafe(hwnd)) / 96.0f;
            float dx = static_cast<float>(GET_X_LPARAM(lp)) / scale;
            float dy = static_cast<float>(GET_Y_LPARAM(lp)) / scale;
            self->chat_down_x_ = dx;
            self->chat_down_y_ = dy;
            self->chat_selecting_ = true;
            SetCapture(hwnd);
            SetFocus(hwnd);
            self->renderer_.BeginSelection(dx, dy, self->scroll_y_);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_LBUTTONUP: {
            float scale = static_cast<float>(platform::GetWindowDpiSafe(hwnd)) / 96.0f;
            float dx = static_cast<float>(GET_X_LPARAM(lp)) / scale;
            float dy = static_cast<float>(GET_Y_LPARAM(lp)) / scale;
            if (!self->chat_selecting_) return 0;
            self->chat_selecting_ = false;
            ReleaseCapture();
            float drag_dist = std::hypot(dx - self->chat_down_x_, dy - self->chat_down_y_);
            if (drag_dist > 3.0f) {
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }

            self->renderer_.ClearSelection();
            InvalidateRect(hwnd, nullptr, FALSE);

            auto hit = self->renderer_.HitTest(dx, dy, self->scroll_y_);
            if (hit.action == render::HitActionType::ToggleThinking && hit.message_index < self->messages_.size()) {
                self->messages_[hit.message_index].thinking_expanded =
                    !self->messages_[hit.message_index].thinking_expanded;
                InvalidateRect(hwnd, nullptr, FALSE);
            } else if (hit.action == render::HitActionType::CopyCode ||
                       hit.action == render::HitActionType::CopyMessage) {
                self->CopyTextToClipboard(hit.payload);
            } else if (hit.action == render::HitActionType::Regenerate && hit.message_index+1 == self->messages_.size()) {
                self->RegenerateLastReply();
            } else if (hit.action == render::HitActionType::OpenUrl) {
                platform::OpenExternalUrlSafe(hit.payload.c_str());
            } else if (hit.action == render::HitActionType::OpenImage &&
                       hit.message_index < self->messages_.size() &&
                       hit.image_index < self->messages_[hit.message_index].images.size()) {
                const auto& m = self->messages_[hit.message_index];
                std::vector<ImageAttachment> loaded;
                if (m.load_images) loaded = m.load_images();
                const auto& images = m.load_images ? loaded : m.images;
                if (images.size() == m.images.size()) {
                    self->OpenImagePreview(images[hit.image_index], m.id * 16 + static_cast<int64_t>(hit.image_index));
                } else {
                    self->notice_ = L"无法读取历史图片";
                    self->UpdateButtonStates();
                }
            }
            return 0;
        }
        case WM_MOUSEMOVE: {
            float scale = static_cast<float>(platform::GetWindowDpiSafe(hwnd)) / 96.0f;
            float dx = static_cast<float>(GET_X_LPARAM(lp)) / scale;
            float dy = static_cast<float>(GET_Y_LPARAM(lp)) / scale;
            if (self->chat_selecting_) {
                RECT rc{};
                GetClientRect(hwnd, &rc);
                float vh = static_cast<float>(rc.bottom - rc.top) / scale;
                float max_scroll = std::max(0.0f, self->total_doc_height_ - vh);
                if (dy < 8.0f && self->scroll_y_ > 0.0f) {
                    self->scroll_y_ = std::max(0.0f, self->scroll_y_ - 18.0f);
                } else if (dy > vh - 8.0f && self->scroll_y_ < max_scroll) {
                    self->scroll_y_ = std::min(max_scroll, self->scroll_y_ + 18.0f);
                }
                self->renderer_.UpdateSelection(dx, dy, self->scroll_y_);
                SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            auto hit = self->renderer_.HitTest(dx, dy, self->scroll_y_);
            if (hit.action != render::HitActionType::None) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
            } else if (self->renderer_.IsPointOverText(dx, dy, self->scroll_y_)) {
                SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
            } else {
                SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            }
            return 0;
        }
        case WM_CAPTURECHANGED:
            self->chat_selecting_ = false;
            return 0;
        case WM_RBUTTONUP: {
            if (self->renderer_.HasSelection()) {
                HMENU menu = CreatePopupMenu();
                if (menu) {
                    AppendMenuW(menu, MF_STRING, 1, L"复制选中内容\tCtrl+C");
                    POINT pt{};
                    GetCursorPos(&pt);
                    int cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                             pt.x, pt.y, 0, hwnd, nullptr);
                    DestroyMenu(menu);
                    if (cmd == 1) {
                        std::string sel = self->renderer_.GetSelectedTextUtf8();
                        if (!sel.empty()) self->CopyTextToClipboard(sel);
                    }
                }
                return 0;
            }
            break;
        }
        case WM_KEYDOWN: {
            bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            if (ctrl && wp == 'C' && self->renderer_.HasSelection()) {
                std::string sel = self->renderer_.GetSelectedTextUtf8();
                if (!sel.empty()) self->CopyTextToClipboard(sel);
                return 0;
            }
            if (wp == VK_ESCAPE) {
                if (self->renderer_.HasSelection()) {
                    self->renderer_.ClearSelection();
                    InvalidateRect(hwnd, nullptr, FALSE);
                } else {
                    self->HideToTray();
                }
                return 0;
            }
            break;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CALLBACK MainWindow::InputEditSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
        case WM_PRINTCLIENT:
        case WM_PAINT: {
            LRESULT result = CallWindowProcW(self->orig_edit_proc_, hwnd, msg, wp, lp);
            if (!GetWindowTextLengthW(hwnd) && !self->ime_composing_) {
                const size_t index = self->greeting_index_ < kGreetings.size() ? self->greeting_index_ : 0;
                const wchar_t* hint = kGreetings[index];
                PaintEditHint(hwnd, msg == WM_PRINTCLIENT ? reinterpret_cast<HDC>(wp) : nullptr,
                              self->palette_, hint, MulDiv(4, platform::GetWindowDpiSafe(hwnd), 96));
            }
            return result;
        }
        case WM_SETTEXT:
            self->capture_state_.CancelSend(); // Multiline EDIT need not emit EN_CHANGE for WM_SETTEXT.
            break;
        case WM_IME_STARTCOMPOSITION:
            self->capture_state_.CancelSend();
            self->ime_composing_ = true;
            InvalidateRect(hwnd, nullptr, TRUE);
            break;
        case WM_IME_ENDCOMPOSITION:
            self->ime_composing_ = false;
            InvalidateRect(hwnd, nullptr, TRUE);
            break;
        case WM_KEYDOWN: {
            bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;

            if (wp == VK_ESCAPE) {
                if (!self->ime_composing_) {
                    self->HideToTray();
                    return 0;
                }
            } else if (wp == VK_RETURN && !shift) {
                bool active_ime = self->ime_composing_;
                if (!active_ime) {
                    HIMC himc = ImmGetContext(hwnd);
                    if (himc) {
                        LONG comp_len = ImmGetCompositionStringW(himc, GCS_COMPSTR, nullptr, 0);
                        active_ime = (comp_len > 0);
                        ImmReleaseContext(hwnd, himc);
                    }
                }
                if (!active_ime) {
                    if (!(lp & (1LL << 30))) self->SendCurrentInput();
                    return 0;
                }
            } else if (ctrl && !shift && wp == 'N') {
                self->StartNewConversation();
                return 0;
            } else if (ctrl && !shift && wp == 'C') {
                DWORD sel_s = 0, sel_e = 0;
                SendMessageW(hwnd, EM_GETSEL, reinterpret_cast<WPARAM>(&sel_s), reinterpret_cast<LPARAM>(&sel_e));
                if (sel_s == sel_e && self->renderer_.HasSelection()) {
                    std::string sel = self->renderer_.GetSelectedTextUtf8();
                    if (!sel.empty()) self->CopyTextToClipboard(sel);
                    return 0;
                }
            } else if (ctrl && !shift && wp == 'V') {
                if (IsClipboardFormatAvailable(CF_BITMAP) || IsClipboardFormatAvailable(CF_HDROP)) {
                    self->TryPasteClipboardImage();
                    return 0;
                }
            }
            break;
        }
        case WM_CHAR:
            if (wp == 22 && (IsClipboardFormatAvailable(CF_BITMAP) || IsClipboardFormatAvailable(CF_HDROP))) return 0;
            if (wp == VK_RETURN && !(GetKeyState(VK_SHIFT) & 0x8000) && !self->ime_composing_) {
                return 0;
            }
            break;
    }
    return CallWindowProcW(self->orig_edit_proc_, hwnd, msg, wp, lp);
}

bool MainWindow::HandleShortcut(const MSG& m) {
    if (m.message != WM_KEYDOWN || ime_composing_ || !IsChild(hwnd_, m.hwnd)) return false;
    bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    if (ctrl && (m.wParam == 'H' || m.wParam == 'N')) {
        if (!(m.lParam & (1LL<<30))) {
            if (m.wParam == 'H') SetHistoryOpen(!sidebar_open_);
            else StartNewConversation();
        }
        return true;
    }
    if (!sidebar_open_) return false;
    if (m.hwnd == hwnd_sidebar_search_) {
        HIMC imc = ImmGetContext(m.hwnd);
        if (imc) {
            LONG composing = ImmGetCompositionStringW(imc, GCS_COMPSTR, nullptr, 0);
            ImmReleaseContext(m.hwnd, imc);
            if (composing > 0 || m.wParam == VK_PROCESSKEY) return false;
        }
    }
    if (m.wParam == VK_ESCAPE) SetHistoryOpen(false);
    else if (m.wParam == VK_RETURN) {
        if (m.hwnd == hwnd_sidebar_search_) RefreshHistoryList();
        OpenSelectedConversation();
    } else if (m.wParam == VK_DOWN && m.hwnd == hwnd_sidebar_search_) {
        KillTimer(hwnd_, kTimerSearch);
        RefreshHistoryList();
        if (!history_items_.empty()) SetFocus(hwnd_sidebar_list_);
    } else if (m.wParam == VK_TAB) {
        if (!history_items_.empty() || m.hwnd != hwnd_sidebar_search_)
            SetFocus(m.hwnd == hwnd_sidebar_search_ ? hwnd_sidebar_list_ : hwnd_sidebar_search_);
    } else if (m.wParam == VK_DELETE && m.hwnd == hwnd_sidebar_list_) DeleteSelectedConversation();
    else return false;
    return true;
}

LRESULT MainWindow::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_NCCREATE: {
            // Retain WS_THICKFRAME for native resizing. Win32 and DWM must not paint it.
            const DWMNCRENDERINGPOLICY policy = DWMNCRP_DISABLED;
            DwmSetWindowAttribute(hwnd_, DWMWA_NCRENDERING_POLICY, &policy, sizeof(policy));
            const BOOL no_transitions = TRUE;
            DwmSetWindowAttribute(hwnd_, DWMWA_TRANSITIONS_FORCEDISABLED, &no_transitions, sizeof(no_transitions));
            return DefWindowProcW(hwnd_, msg, wp, lp);
        }
        case WM_NCCALCSIZE:
        case WM_NCPAINT:
            return 0;
        case WM_NCACTIVATE:
            return DefWindowProcW(hwnd_, msg, wp, -1);
        case WM_GETMINMAXINFO: {
            auto limits = reinterpret_cast<MINMAXINFO*>(lp);
            int dpi = platform::GetWindowDpiSafe(hwnd_);
            limits->ptMinTrackSize.x = MulDiv(480, dpi, 96);
            limits->ptMinTrackSize.y = MulDiv(compact_ ? compact_height_ : 360, dpi, 96);
            return 0;
        }
        case WM_WINDOWPOSCHANGING: {
            auto* pos = reinterpret_cast<WINDOWPOS*>(lp);
            if (size_drag_ && !(pos->flags & SWP_NOSIZE)) pos->flags |= SWP_NOCOPYBITS;
            break;
        }
        case WM_SIZING:
            if (!size_drag_) {
                size_drag_ = true;
                ClearWindowShape();
            }
            return TRUE;
        case WM_EXITSIZEMOVE: {
            if (size_drag_) {
                size_drag_ = false;
                UpdateWindowShape();
                RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
            }
            RECT r{};
            GetWindowRect(hwnd_, &r);
            int dpi = platform::GetWindowDpiSafe(hwnd_);
            settings_.window_width = MulDiv(r.right-r.left,96,dpi);
            if (!compact_) settings_.window_height = MulDiv(r.bottom-r.top,96,dpi);
            return 0;
        }
        case WM_HOTKEY:
            if (!IsWindowEnabled(hwnd_)) return 0;
            if (wp == platform::HotkeyManager::kToggleHotkeyId) {
                ToggleVisibility();
                return 0;
            }
            break;

        case kMsgWakeExisting:
            if (IsWindowEnabled(hwnd_)) ShowAndFocus();
            return 0;

        case kMsgCaptureEncoded:
            HandleAsyncCaptureCompleted();
            return 0;

        case platform::TrayIcon::kTrayCallbackMsg:
            if (!IsWindowEnabled(hwnd_)) return 0;
            if (lp == WM_LBUTTONUP) {
                ToggleVisibility();
            } else if (lp == WM_RBUTTONUP) {
                tray_.ShowContextMenu(hwnd_, visible_);
            }
            return 0;

        case WM_NCHITTEST: {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd_, &pt);
            float scale = static_cast<float>(platform::GetWindowDpiSafe(hwnd_)) / 96.0f;
            float dx = static_cast<float>(pt.x) / scale;
            float dy = static_cast<float>(pt.y) / scale;
            RECT rc{};
            GetClientRect(hwnd_, &rc);
            bool l = dx < 6, r = dx >= rc.right / scale - 6;
            bool t = !compact_ && dy < 6, b = !compact_ && dy >= rc.bottom / scale - 6;
            if (l) return t ? HTTOPLEFT : b ? HTBOTTOMLEFT : HTLEFT;
            if (r) return t ? HTTOPRIGHT : b ? HTBOTTOMRIGHT : HTRIGHT;
            if (t || b) return t ? HTTOP : HTBOTTOM;
            if (dy < drag_strip_dip_ && HitTestButton(dx, dy) == ChromeBtnId::None) {
                return HTCAPTION;
            }
            return HTCLIENT;
        }

        case WM_MOUSEMOVE: {
            if (!mouse_tracking_) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
                TrackMouseEvent(&tme);
                mouse_tracking_ = true;
            }
            float scale = static_cast<float>(platform::GetWindowDpiSafe(hwnd_)) / 96.0f;
            float dx = static_cast<float>(GET_X_LPARAM(lp)) / scale;
            float dy = static_cast<float>(GET_Y_LPARAM(lp)) / scale;
            ChromeBtnId h = HitTestButton(dx, dy);
            if (h != hovered_btn_) {
                hovered_btn_ = h;
                UpdateHoverTooltip(h);
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            mouse_tracking_ = false;
            if (GetCapture() != hwnd_ && hovered_btn_ != ChromeBtnId::None) {
                hovered_btn_ = ChromeBtnId::None;
                pressed_btn_ = ChromeBtnId::None;
                UpdateHoverTooltip(ChromeBtnId::None);
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;

        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCAPTION) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
                return TRUE;
            }
            if (LOWORD(lp) == HTCLIENT && hovered_btn_ != ChromeBtnId::None) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            break;

        case WM_LBUTTONDOWN: {
            float scale = static_cast<float>(platform::GetWindowDpiSafe(hwnd_)) / 96.0f;
            float dx = static_cast<float>(GET_X_LPARAM(lp)) / scale;
            float dy = static_cast<float>(GET_Y_LPARAM(lp)) / scale;
            ChromeBtnId h = HitTestButton(dx, dy);
            if (h != ChromeBtnId::None) {
                pressed_btn_ = h;
                pressed_stop_ = stream_running_;
                pressed_wait_ = capture_state_.IsSendWaiting();
                SetCapture(hwnd_);
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            if (sidebar_open_) return 0;
            for (size_t i=0; i<attachment_slots_.size(); ++i) {
                if (Contains(attachment_slots_[i], dx, dy)) {
                    pressed_attachment_ = static_cast<int>(i);
                    SetCapture(hwnd_);
                    return 0;
                }
            }
            if (dx >= composer_rect_.left && dx <= composer_rect_.right &&
                dy >= composer_rect_.top && dy <= composer_rect_.bottom) {
                SetFocus(hwnd_input_);
                return 0;
            }
            break;
        }

        case WM_LBUTTONUP: {
            float scale = static_cast<float>(platform::GetWindowDpiSafe(hwnd_)) / 96.0f;
            float dx = static_cast<float>(GET_X_LPARAM(lp)) / scale;
            float dy = static_cast<float>(GET_Y_LPARAM(lp)) / scale;
            if (pressed_btn_ != ChromeBtnId::None) {
                ChromeBtnId down = pressed_btn_;
                pressed_btn_ = ChromeBtnId::None;
                ReleaseCapture();
                // An answer can finish between mouse down and up. A stop click must never send a draft.
                if (down == Id::Send && (pressed_stop_ != stream_running_ ||
                                         pressed_wait_ != capture_state_.IsSendWaiting())) return 0;
                if (HitTestButton(dx, dy) == down) {
                    HandleButtonClick(down);
                }
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            if (pressed_attachment_ >= 0) {
                size_t i = pressed_attachment_;
                pressed_attachment_ = -1;
                ReleaseCapture();
                if (i < attachment_slots_.size() && Contains(attachment_slots_[i], dx, dy)
                    && HitTestButton(dx, dy) == Id::None) {
                    if (capture_state_.IsEncoding() && i == 0) return 0;
                    size_t idx = i - (capture_state_.IsEncoding() ? 1 : 0);
                    if (idx < capture_state_.ImageCount())
                        OpenImagePreview(capture_state_.ReadyImages()[idx], -1-static_cast<int64_t>(i));
                }
                return 0;
            }
            break;
        }
        case WM_CAPTURECHANGED:
            pressed_btn_ = Id::None;
            pressed_attachment_ = -1;
            return 0;
        case WM_ERASEBKGND:
            return 1;

        case WM_DROPFILES:
            HandleDroppedFiles(reinterpret_cast<HDROP>(wp));
            return 0;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd_, &ps);
            RECT rc{};
            GetClientRect(hwnd_, &rc);
            PaintChrome(dc, rc);
            EndPaint(hwnd_, &ps);
            return 0;
        }

        case WM_CTLCOLORSTATIC: {
            HDC dc = reinterpret_cast<HDC>(wp);
            SetTextColor(dc, ToColorRef(palette_.text_primary));
            const bool plain = reinterpret_cast<HWND>(lp) == hwnd_input_ && compact_ && !sidebar_open_;
            SetBkColor(dc, ToColorRef(plain ? palette_.bg_window : palette_.bg_input));
            return reinterpret_cast<LRESULT>(plain ? bg_brush_ : input_brush_);
        }
        case WM_CTLCOLOREDIT: {
            HDC dc = reinterpret_cast<HDC>(wp);
            SetTextColor(dc, ToColorRef(palette_.text_primary));
            const bool plain = reinterpret_cast<HWND>(lp) == hwnd_input_ && compact_ && !sidebar_open_;
            SetBkColor(dc, ToColorRef(plain ? palette_.bg_window : palette_.bg_input));
            return reinterpret_cast<LRESULT>(plain ? bg_brush_ : input_brush_);
        }
        case WM_CTLCOLORLISTBOX: {
            HDC dc = reinterpret_cast<HDC>(wp);
            SetTextColor(dc, ToColorRef(palette_.text_primary));
            SetBkColor(dc, ToColorRef(palette_.bg_sidebar));
            return reinterpret_cast<LRESULT>(sidebar_brush_);
        }

        case WM_CONTEXTMENU:
            if (sidebar_open_ && reinterpret_cast<HWND>(wp) == hwnd_sidebar_list_) {
                ShowHistoryMenu(lp);
                return 0;
            }
            break;
        case WM_DRAWITEM: {
            auto d = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
            if (wp != kIdSidebarList || d->itemID >= history_items_.size()) break;
            auto& item = history_items_[d->itemID];
            RECT r = d->rcItem;
            bool selected = (d->itemState & ODS_SELECTED) != 0;
            const UINT dpi = platform::GetWindowDpiSafe(hwnd_);
            const int saved = SaveDC(d->hDC);
            // The listbox can repaint just one row on selection changes. Clear its
            // full bounds first so the corners also return to the page color.
            FillRect(d->hDC, &r, sidebar_brush_);
            if (selected) {
                const int gap = MulDiv(3, dpi, 96);
                const int diameter = MulDiv(20, dpi, 96);
                SelectObject(d->hDC, GetStockObject(DC_BRUSH));
                SelectObject(d->hDC, GetStockObject(NULL_PEN));
                SetDCBrushColor(d->hDC, ToColorRef(palette_.bg_active_pill));
                RoundRect(d->hDC, r.left, r.top + gap, r.right, r.bottom - gap, diameter, diameter);
            }
            SetBkMode(d->hDC, TRANSPARENT);
            SetTextColor(d->hDC, ToColorRef(selected ? palette_.accent : palette_.text_primary));
            r.left += MulDiv(12, dpi, 96);
            auto title = utf8::ToWide(item.title);
            DrawTextW(d->hDC, title.c_str(), -1, &r, DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
            if (saved) RestoreDC(d->hDC, saved);
            return TRUE;
        }
        case WM_SIZE:
            if (!size_drag_) UpdateWindowShape();
            LayoutControls();
            if (size_drag_ && IsWindowVisible(hwnd_)) {
                // The native list needs its unused rows cleared on growth.
                RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN |
                             RDW_UPDATENOW | (sidebar_open_ ? RDW_ERASE : RDW_NOERASE));
            }
            return 0;

        case WM_DPICHANGED: {
            auto* suggested = reinterpret_cast<const RECT*>(lp);
            if (suggested && !placing_wake_window_) {
                SetWindowPos(hwnd_, nullptr,
                             suggested->left, suggested->top,
                             suggested->right - suggested->left,
                             suggested->bottom - suggested->top,
                             SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
            }
            ApplyTheme();
            if (!size_drag_) UpdateWindowShape();
            LayoutControls();
            return 0;
        }

        case WM_COMMAND: {
            int id = LOWORD(wp);
            int code = HIWORD(wp);

            switch (id) {
                case platform::TrayIcon::kCmdNewChat:
                    if (!visible_) ShowAndFocus();
                    StartNewConversation();
                    return 0;
                case platform::TrayIcon::kCmdSettings:
                    if (!visible_) ShowAndFocus();
                    OpenSettings();
                    return 0;
                case kIdInputEdit:
                    if (code == EN_CHANGE) {
                        capture_state_.CancelSend();
                        InvalidateRect(hwnd_input_, nullptr, TRUE);
                        UpdateButtonStates();
                    }
                    return 0;
                case kIdSidebarList:
                    if (code == kHistoryOpenClick && sidebar_open_) OpenSelectedConversation();
                    return 0;
                case kIdSidebarSearch:
                    if (code == EN_CHANGE) {
                        InvalidateRect(hwnd_sidebar_search_, nullptr, TRUE);
                        if (sidebar_open_ && !SetTimer(hwnd_, kTimerSearch, 160, nullptr)) RefreshHistoryList();
                    }
                    return 0;
                case platform::TrayIcon::kCmdShowHide:
                    ToggleVisibility();
                    return 0;
                case platform::TrayIcon::kCmdExit:
                    ExitApplication();
                    return 0;
            }
            break;
        }

        case kMsgStreamTick:
            if (visible_) {
                if (!stream_timer_active_) {
                    stream_timer_active_ = SetTimer(hwnd_, kTimerStreamRepaint, 33, nullptr) != 0;
                    if (!stream_timer_active_) FlushPendingStreamDeltas();
                }
            } else {
                FlushPendingStreamDeltas();
            }
            return 0;

        case WM_TIMER:
            if (wp == kTimerSearch) {
                KillTimer(hwnd_, kTimerSearch);
                if (sidebar_open_) RefreshHistoryList();
                return 0;
            }
            if (wp == kTimerStreamRepaint) {
                KillTimer(hwnd_, kTimerStreamRepaint);
                stream_timer_active_ = false;
                FlushPendingStreamDeltas();
                return 0;
            }
            break;

        case kMsgStreamFinished: {
            bool cancelled = (wp != 0);
            std::string err;
            bool matches_active = false;
            {
                std::lock_guard<std::mutex> lock(stream_bridge_->mutex);
                if (stream_bridge_->has_finished && stream_bridge_->finished_gen == active_stream_gen_ && active_stream_gen_ != 0) {
                    matches_active = true;
                    cancelled = stream_bridge_->finished_cancelled;
                    err.swap(stream_bridge_->pending_error);
                    stream_bridge_->has_finished = false;
                }
            }
            if (!matches_active) {
                return 0;  // Stale completion from a previously cancelled/superseded stream
            }

            KillTimer(hwnd_, kTimerStreamRepaint);
            stream_timer_active_ = false;
            FlushPendingStreamDeltas();
            stream_running_ = false;

            if (streaming_conv_id_ == active_conv_id_ && streaming_msg_idx_ < messages_.size()) {
                auto& m = messages_[streaming_msg_idx_];
                if (!err.empty()) {
                    m.status = MessageStatus::Error;
                    m.error_message = err;
                } else if (cancelled) {
                    m.status = MessageStatus::Aborted;
                } else {
                    m.status = MessageStatus::Complete;
                }
                if (!db_.UpdateMessage(m)) notice_ = L"回答未保存";
            }

            UpdateButtonStates();
            if (visible_) {
                InvalidateRect(hwnd_chat_, nullptr, FALSE);
            }
            return 0;
        }

        case WM_CLOSE:
            HideToTray();
            return 0;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

}  // namespace flashask::ui

#endif
