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
constexpr int kIdBtnSettingsCmd = 2003;

constexpr int kHistoryPageSize = 50;

int64_t NowSec() {
    using namespace std::chrono;
    return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
}

}  // namespace

MainWindow::MainWindow(storage::Database& db) : db_(db) {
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
    wc.hIconSm = app_icon_;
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
        L"FlashAsk",
        WS_POPUP | WS_THICKFRAME | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT,
        settings_.window_width, settings_.window_height,
        nullptr, nullptr, hinst_, this);
    if (!hwnd_) return false;

    capture_bridge_->hwnd = hwnd_;
    stream_bridge_->hwnd = hwnd_;

    CreateChildControls(hinst_);
    ApplyTheme();
    platform::CenterWindowOnActiveMonitor(hwnd_, settings_.window_width, settings_.window_height);
    LayoutControls();

    tray_.Create(hwnd_, app_icon_, L"FlashAsk — AI is one keystroke away");
    RegisterConfiguredHotkey(true);

    // Load latest conversation summary list lazily (first page only)
    RefreshHistoryList();

    if (!start_hidden) {
        ShowAndFocus();
        if (!security::CredentialStore::HasApiKey()) {
            PostMessageW(hwnd_, WM_COMMAND, MAKEWPARAM(kIdBtnSettingsCmd, BN_CLICKED), 0);
        }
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
    SendMessageW(hwnd_sidebar_search_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"搜索历史..."));
    hwnd_sidebar_list_ = mk(L"LISTBOX", L"",
                            WS_CHILD | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT,
                            0, kIdSidebarList);

    hwnd_chat_ = CreateWindowExW(
        0, kChatWndClass, L"",
        WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
        0, 0, 100, 100, hwnd_, nullptr, hinst, this);

    hwnd_img_thumb_ = mk(L"STATIC", L"", WS_CHILD | SS_BITMAP | SS_CENTERIMAGE, 0, 0);

    // Borderless multi-line input (no WS_EX_CLIENTEDGE, no glaring white WS_VSCROLL bar)
    hwnd_input_ = mk(L"EDIT", L"",
                     WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
                     0, kIdInputEdit);
    SendMessageW(hwnd_input_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"输入问题，回车发送..."));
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

    BOOL dark = palette_.is_dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd_, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
    DWORD corner = 2 /* DWMWCP_ROUND */;
    HRESULT hr_corner = DwmSetWindowAttribute(hwnd_, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &corner, sizeof(corner));
    dwm_rounded_ = SUCCEEDED(hr_corner);
    BOOL no_transitions = TRUE;
    DwmSetWindowAttribute(hwnd_, 3 /* DWMWA_TRANSITIONS_FORCEDISABLED */, &no_transitions, sizeof(no_transitions));

    HBRUSH new_bg = CreateSolidBrush(ToColorRef(palette_.bg_window));
    SetClassLongPtrW(hwnd_, GCLP_HBRBACKGROUND, reinterpret_cast<LONG_PTR>(new_bg));
    if (hwnd_chat_) {
        SetClassLongPtrW(hwnd_chat_, GCLP_HBRBACKGROUND, reinterpret_cast<LONG_PTR>(new_bg));
    }
    if (bg_brush_) DeleteObject(bg_brush_);
    if (sidebar_brush_) DeleteObject(sidebar_brush_);
    if (input_brush_) DeleteObject(input_brush_);
    bg_brush_ = new_bg;
    sidebar_brush_ = CreateSolidBrush(ToColorRef(palette_.bg_sidebar));
    input_brush_ = CreateSolidBrush(ToColorRef(palette_.bg_input));

    UINT dpi = platform::GetWindowDpiSafe(hwnd_);
    if (ui_font_) DeleteObject(ui_font_);
    ui_font_ = CreateFontW(-MulDiv(14, static_cast<int>(dpi), 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");

    HWND ctrls[] = {hwnd_sidebar_search_, hwnd_sidebar_list_, hwnd_input_};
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
            case ChromeBtnId::History:
                b.active = sidebar_open_;
                b.tooltip = sidebar_open_ ? L"收起历史记录" : L"历史记录";
                break;
            case ChromeBtnId::Settings:
                b.active = false;
                b.tooltip = L"设置";
                break;
            case ChromeBtnId::NewChat:
                b.active = false;
                b.tooltip = L"新建对话 (Ctrl+N)";
                break;
            case ChromeBtnId::Hide:
                b.active = false;
                b.tooltip = L"隐藏 (Esc)";
                break;
            case ChromeBtnId::CaptureToggle:
                b.active = settings_.auto_capture_enabled;
                b.tooltip = settings_.auto_capture_enabled
                    ? L"附带截屏：已开启（点击关闭）"
                    : L"附带截屏：已关闭（点击开启）";
                break;
            case ChromeBtnId::ThinkToggle:
                b.active = settings_.thinking_enabled;
                b.tooltip = settings_.thinking_enabled
                    ? L"深度思考：已开启"
                    : L"深度思考：已关闭";
                break;
            case ChromeBtnId::SearchToggle:
                b.active = settings_.web_search_enabled;
                b.tooltip = settings_.web_search_enabled
                    ? L"联网搜索：已开启"
                    : L"联网搜索：已关闭";
                break;
            case ChromeBtnId::Send:
                b.active = stream_running_;
                if (stream_running_) b.tooltip = L"停止生成";
                else if (capture_state_.IsSendWaiting()) b.tooltip = L"正在处理截图...";
                else b.tooltip = L"发送 (Enter)";
                break;
            case ChromeBtnId::ClearImage:
                b.visible = capture_state_.HasAnyAttachment();
                b.tooltip = L"移除当前截图";
                break;
            case ChromeBtnId::DeleteConv:
                b.visible = sidebar_open_;
                b.tooltip = L"删除选中对话";
                break;
            default:
                break;
        }
    }
    if (hwnd_ && visible_) {
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void MainWindow::SetThumbnailBitmap(HBITMAP thumb) {
    if (hwnd_img_thumb_) {
        SendMessageW(hwnd_img_thumb_, STM_SETIMAGE, IMAGE_BITMAP, reinterpret_cast<LPARAM>(thumb));
    }
    if (thumb_bitmap_) {
        DeleteObject(thumb_bitmap_);
    }
    thumb_bitmap_ = thumb;
}

void MainWindow::UpdateAttachmentBar() {
    bool show_bar = capture_state_.HasAnyAttachment();
    ShowWindow(hwnd_img_thumb_, (show_bar && thumb_bitmap_ != nullptr) ? SW_SHOW : SW_HIDE);

    if (capture_state_.IsEncoding()) {
        size_t existing = capture_state_.ImageCount();
        attach_status_text_ = L"已捕获屏幕 (" + std::to_wstring(capture_state_.RawWidth()) + L"×" +
                              std::to_wstring(capture_state_.RawHeight()) + L") 编码中...";
        if (existing > 0) {
            attach_status_text_ += L"（另含 " + std::to_wstring(existing) + L" 张）";
        }
    } else if (capture_state_.HasReadyImage()) {
        const auto& imgs = capture_state_.ReadyImages();
        if (imgs.size() == 1) {
            const auto& img = imgs[0];
            attach_status_text_ = L"已附带 1 张 · " + std::to_wstring(img.width) + L"×" +
                                  std::to_wstring(img.height) + L" · " +
                                  std::to_wstring(std::max<size_t>(1, img.raw_bytes / 1024)) +
                                  L" KB（可粘贴/拖入多图）";
        } else {
            size_t total_kb = 0;
            for (const auto& img : imgs) total_kb += std::max<size_t>(1, img.raw_bytes / 1024);
            attach_status_text_ = L"已附带 " + std::to_wstring(imgs.size()) + L" 张图片 · 共 " +
                                  std::to_wstring(total_kb) + L" KB（最多 " +
                                  std::to_wstring(capture::PendingCaptureState::kMaxImages) + L" 张）";
        }
    } else {
        attach_status_text_.clear();
    }
    LayoutControls();
}

void MainWindow::LayoutControls() {
    if (!hwnd_) return;
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    int W_px = rc.right - rc.left;
    int H_px = rc.bottom - rc.top;
    if (W_px <= 0 || H_px <= 0) return;

    UINT dpi = platform::GetWindowDpiSafe(hwnd_);
    float scale = static_cast<float>(dpi) / 96.0f;
    auto P = [scale](float dip) { return static_cast<int>(std::lround(dip * scale)); };


    float W = static_cast<float>(W_px) / scale;
    float H = static_cast<float>(H_px) / scale;

    rail_w_dip_ = 38.0f;
    top_h_dip_ = 38.0f;
    sidebar_w_dip_ = sidebar_open_ ? 186.0f : 0.0f;

    // Rebuild interactive chrome buttons in DIP coordinates
    buttons_.clear();

    // 1. Quiet left rail: History (top) & Settings (bottom) — unobtrusive monochrome icons
    buttons_.push_back({ChromeBtnId::History,
                        D2D1::RectF(5.0f, 44.0f, 33.0f, 72.0f),
                        true, sidebar_open_, true, false, L"历史记录"});
    buttons_.push_back({ChromeBtnId::Settings,
                        D2D1::RectF(5.0f, H - 38.0f, 33.0f, H - 10.0f),
                        true, false, true, false, L"设置"});

    // 2. Top-right minimalist icons: New Chat & clean '×' Hide
    buttons_.push_back({ChromeBtnId::Hide,
                        D2D1::RectF(W - 36.0f, 5.0f, W - 8.0f, 33.0f),
                        true, false, false, false, L"隐藏 (Esc)"});
    buttons_.push_back({ChromeBtnId::NewChat,
                        D2D1::RectF(W - 68.0f, 5.0f, W - 40.0f, 33.0f),
                        true, false, false, false, L"新建对话 (Ctrl+N)"});

    // 3. Optional collapsible history drawer next to left rail
    ShowWindow(hwnd_sidebar_search_, sidebar_open_ ? SW_SHOW : SW_HIDE);
    ShowWindow(hwnd_sidebar_list_, sidebar_open_ ? SW_SHOW : SW_HIDE);
    if (sidebar_open_) {
        float sx = rail_w_dip_ + 8.0f;
        float sw = sidebar_w_dip_ - 16.0f;
        sidebar_search_rect_ = D2D1::RectF(sx, top_h_dip_ + 6.0f, sx + sw, top_h_dip_ + 34.0f);
        MoveWindow(hwnd_sidebar_search_,
                   P(sx + 8.0f), P(top_h_dip_ + 11.0f),
                   P(sw - 16.0f), P(18.0f), TRUE);

        float list_top = top_h_dip_ + 42.0f;
        float list_h = std::max(40.0f, H - list_top - 42.0f);
        MoveWindow(hwnd_sidebar_list_, P(sx), P(list_top), P(sw), P(list_h), TRUE);

        buttons_.push_back({ChromeBtnId::DeleteConv,
                            D2D1::RectF(sx + sw - 28.0f, H - 36.0f, sx + sw, H - 8.0f),
                            true, false, true, false, L"删除选中对话"});
    } else {
        sidebar_search_rect_ = D2D1::RectF(0, 0, 0, 0);
    }

    // 4. Main chat + unified rounded composer card
    float main_x = rail_w_dip_ + sidebar_w_dip_;
    float main_w = std::max(220.0f, W - main_x);
    float card_pad = 12.0f;

    bool has_attach = capture_state_.HasAnyAttachment();
    float attach_h = has_attach ? 36.0f : 0.0f;
    float edit_h = 46.0f;
    float toolbar_h = 36.0f;
    float card_h = attach_h + edit_h + toolbar_h + 14.0f;
    float card_bottom = H - 12.0f;
    float card_top = card_bottom - card_h;

    composer_rect_ = D2D1::RectF(main_x + card_pad, card_top, main_x + main_w - card_pad, card_bottom);

    float chat_h = std::max(60.0f, card_top - top_h_dip_ - 6.0f);
    MoveWindow(hwnd_chat_, P(main_x), P(top_h_dip_), P(main_w), P(chat_h), TRUE);
    renderer_.Resize(hwnd_chat_, static_cast<UINT>(P(main_w)), static_cast<UINT>(P(chat_h)), scale);

    float inner_l = composer_rect_.left + 12.0f;
    float inner_r = composer_rect_.right - 12.0f;
    float cur_y = composer_rect_.top + 8.0f;

    // Optional compact screenshot preview strip inside top of composer card
    if (has_attach) {
        attach_rect_ = D2D1::RectF(inner_l, cur_y, inner_r, cur_y + 30.0f);
        if (thumb_bitmap_) {
            MoveWindow(hwnd_img_thumb_, P(inner_l + 4.0f), P(cur_y + 3.0f), P(44.0f), P(24.0f), TRUE);
        }
        buttons_.push_back({ChromeBtnId::ClearImage,
                            D2D1::RectF(inner_r - 26.0f, cur_y + 3.0f, inner_r - 2.0f, cur_y + 27.0f),
                            true, false, true, false, L"移除当前截图"});
        cur_y += attach_h;
    } else {
        attach_rect_ = D2D1::RectF(0, 0, 0, 0);
    }

    // Borderless multi-line input inside rounded composer card
    MoveWindow(hwnd_input_, P(inner_l), P(cur_y), P(inner_r - inner_l), P(edit_h), TRUE);

    // Bottom icon bar inside composer card: Screenshot, Think, Web Search (left) & Send/Stop (right)
    float tb_y = composer_rect_.bottom - 36.0f;
    float bx = inner_l - 2.0f;
    buttons_.push_back({ChromeBtnId::CaptureToggle,
                        D2D1::RectF(bx, tb_y, bx + 30.0f, tb_y + 30.0f),
                        true, settings_.auto_capture_enabled, false, false, L""});
    bx += 36.0f;
    buttons_.push_back({ChromeBtnId::ThinkToggle,
                        D2D1::RectF(bx, tb_y, bx + 30.0f, tb_y + 30.0f),
                        true, settings_.thinking_enabled, false, false, L""});
    bx += 36.0f;
    buttons_.push_back({ChromeBtnId::SearchToggle,
                        D2D1::RectF(bx, tb_y, bx + 30.0f, tb_y + 30.0f),
                        true, settings_.web_search_enabled, false, false, L""});

    buttons_.push_back({ChromeBtnId::Send,
                        D2D1::RectF(inner_r - 30.0f, tb_y, inner_r, tb_y + 30.0f),
                        true, stream_running_, false, true, L""});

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
    if (!chrome_fmt_title_) {
        chrome_dwrite_factory_->CreateTextFormat(
            L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            13.0f, L"zh-cn", chrome_fmt_title_.Put());
        if (chrome_fmt_title_) {
            chrome_fmt_title_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    }
    if (!chrome_fmt_small_) {
        chrome_dwrite_factory_->CreateTextFormat(
            L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            11.5f, L"zh-cn", chrome_fmt_small_.Put());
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
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        96.0f * scale,
        96.0f * scale,
        D2D1_RENDER_TARGET_USAGE_NONE,
        D2D1_FEATURE_LEVEL_DEFAULT);

    if (FAILED(chrome_d2d_factory_->CreateDCRenderTarget(&rt_props, chrome_rt_.Put())) || !chrome_rt_) {
        return false;
    }
    chrome_rt_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    chrome_rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    return true;
}

void MainWindow::ReleaseChromeResources() {
    chrome_rt_.Reset();
}

void MainWindow::DrawVectorIcon(const ChromeButton& btn, ID2D1Brush* brush) {
    if (!chrome_rt_ || !brush) return;
    float cx = (btn.rect.left + btn.rect.right) * 0.5f;
    float cy = (btn.rect.top + btn.rect.bottom) * 0.5f;
    ID2D1StrokeStyle* ss = stroke_round_.Get();

    switch (btn.id) {
        case ChromeBtnId::Hide: {
            // Crisp minimalist '×' cross
            float r = 4.6f;
            chrome_rt_->DrawLine(D2D1::Point2F(cx - r, cy - r), D2D1::Point2F(cx + r, cy + r), brush, 1.55f, ss);
            chrome_rt_->DrawLine(D2D1::Point2F(cx + r, cy - r), D2D1::Point2F(cx - r, cy + r), brush, 1.55f, ss);
            break;
        }
        case ChromeBtnId::ClearImage: {
            float r = 3.5f;
            chrome_rt_->DrawLine(D2D1::Point2F(cx - r, cy - r), D2D1::Point2F(cx + r, cy + r), brush, 1.4f, ss);
            chrome_rt_->DrawLine(D2D1::Point2F(cx + r, cy - r), D2D1::Point2F(cx - r, cy + r), brush, 1.4f, ss);
            break;
        }
        case ChromeBtnId::NewChat: {
            // Rounded square with crisp '+' inside
            D2D1_ROUNDED_RECT box = D2D1::RoundedRect(
                D2D1::RectF(cx - 6.5f, cy - 6.5f, cx + 6.5f, cy + 6.5f), 3.0f, 3.0f);
            chrome_rt_->DrawRoundedRectangle(box, brush, 1.4f);
            chrome_rt_->DrawLine(D2D1::Point2F(cx - 3.0f, cy), D2D1::Point2F(cx + 3.0f, cy), brush, 1.4f, ss);
            chrome_rt_->DrawLine(D2D1::Point2F(cx, cy - 3.0f), D2D1::Point2F(cx, cy + 3.0f), brush, 1.4f, ss);
            break;
        }
        case ChromeBtnId::History: {
            // Quiet clock / history icon
            chrome_rt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 6.2f, 6.2f), brush, 1.35f);
            chrome_rt_->DrawLine(D2D1::Point2F(cx, cy - 3.2f), D2D1::Point2F(cx, cy + 0.2f), brush, 1.35f, ss);
            chrome_rt_->DrawLine(D2D1::Point2F(cx, cy + 0.2f), D2D1::Point2F(cx + 2.6f, cy + 1.8f), brush, 1.35f, ss);
            break;
        }
        case ChromeBtnId::Settings: {
            // Minimalist gear icon (center ring + 6 short radial teeth)
            chrome_rt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 2.3f, 2.3f), brush, 1.35f);
            chrome_rt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 5.0f, 5.0f), brush, 1.35f);
            constexpr float kPi = 3.14159265f;
            for (int k = 0; k < 6; ++k) {
                float a = static_cast<float>(k) * (kPi / 3.0f);
                float ca = std::cos(a);
                float sa = std::sin(a);
                chrome_rt_->DrawLine(
                    D2D1::Point2F(cx + ca * 5.0f, cy + sa * 5.0f),
                    D2D1::Point2F(cx + ca * 6.8f, cy + sa * 6.8f),
                    brush, 1.5f, ss);
            }
            break;
        }
        case ChromeBtnId::CaptureToggle: {
            // Clean camera / full-screen viewfinder icon
            D2D1_ROUNDED_RECT body = D2D1::RoundedRect(
                D2D1::RectF(cx - 7.0f, cy - 4.5f, cx + 7.0f, cy + 5.5f), 2.5f, 2.5f);
            chrome_rt_->DrawRoundedRectangle(body, brush, 1.45f);
            // Top camera viewfinder hump
            chrome_rt_->DrawLine(D2D1::Point2F(cx - 3.0f, cy - 4.5f), D2D1::Point2F(cx - 1.8f, cy - 6.6f), brush, 1.35f, ss);
            chrome_rt_->DrawLine(D2D1::Point2F(cx - 1.8f, cy - 6.6f), D2D1::Point2F(cx + 1.8f, cy - 6.6f), brush, 1.35f, ss);
            chrome_rt_->DrawLine(D2D1::Point2F(cx + 1.8f, cy - 6.6f), D2D1::Point2F(cx + 3.0f, cy - 4.5f), brush, 1.35f, ss);
            // Lens circle
            chrome_rt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + 0.6f), 2.6f, 2.6f), brush, 1.35f);
            break;
        }
        case ChromeBtnId::ThinkToggle: {
            // Clean lightbulb (deep thinking) icon
            chrome_rt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy - 1.6f), 4.6f, 4.6f), brush, 1.45f);
            chrome_rt_->DrawLine(D2D1::Point2F(cx - 2.3f, cy + 4.4f), D2D1::Point2F(cx + 2.3f, cy + 4.4f), brush, 1.45f, ss);
            chrome_rt_->DrawLine(D2D1::Point2F(cx - 1.6f, cy + 6.6f), D2D1::Point2F(cx + 1.6f, cy + 6.6f), brush, 1.45f, ss);
            break;
        }
        case ChromeBtnId::SearchToggle: {
            // Clean globe (web search) icon
            chrome_rt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 6.5f, 6.5f), brush, 1.4f);
            chrome_rt_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 3.0f, 6.5f), brush, 1.25f);
            chrome_rt_->DrawLine(D2D1::Point2F(cx - 6.2f, cy), D2D1::Point2F(cx + 6.2f, cy), brush, 1.25f, ss);
            break;
        }
        case ChromeBtnId::Send: {
            if (stream_running_) {
                // Crisp rounded stop square
                D2D1_ROUNDED_RECT sq = D2D1::RoundedRect(
                    D2D1::RectF(cx - 4.2f, cy - 4.2f, cx + 4.2f, cy + 4.2f), 1.8f, 1.8f);
                chrome_rt_->FillRoundedRectangle(sq, brush);
            } else if (capture_state_.IsSendWaiting()) {
                // Three dots while waiting for async capture encoding
                chrome_rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - 4.5f, cy), 1.4f, 1.4f), brush);
                chrome_rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 1.4f, 1.4f), brush);
                chrome_rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 4.5f, cy), 1.4f, 1.4f), brush);
            } else {
                // Crisp upward send arrow (↑)
                chrome_rt_->DrawLine(D2D1::Point2F(cx, cy + 5.0f), D2D1::Point2F(cx, cy - 4.8f), brush, 1.8f, ss);
                chrome_rt_->DrawLine(D2D1::Point2F(cx - 4.2f, cy - 0.6f), D2D1::Point2F(cx, cy - 5.0f), brush, 1.8f, ss);
                chrome_rt_->DrawLine(D2D1::Point2F(cx + 4.2f, cy - 0.6f), D2D1::Point2F(cx, cy - 5.0f), brush, 1.8f, ss);
            }
            break;
        }
        case ChromeBtnId::DeleteConv: {
            // Subtle trash-can icon
            chrome_rt_->DrawLine(D2D1::Point2F(cx - 5.5f, cy - 3.5f), D2D1::Point2F(cx + 5.5f, cy - 3.5f), brush, 1.3f, ss);
            chrome_rt_->DrawLine(D2D1::Point2F(cx - 2.0f, cy - 5.5f), D2D1::Point2F(cx + 2.0f, cy - 5.5f), brush, 1.3f, ss);
            D2D1_ROUNDED_RECT can = D2D1::RoundedRect(
                D2D1::RectF(cx - 4.2f, cy - 3.2f, cx + 4.2f, cy + 5.5f), 1.5f, 1.5f);
            chrome_rt_->DrawRoundedRectangle(can, brush, 1.3f);
            break;
        }
        default:
            break;
    }
}

void MainWindow::PaintChrome(HDC dc, const RECT& rc) {
    if (!EnsureChromeResources()) return;

    UINT dpi = platform::GetWindowDpiSafe(hwnd_);
    float scale = static_cast<float>(dpi) / 96.0f;
    chrome_rt_->SetDpi(96.0f * scale, 96.0f * scale);
    if (FAILED(chrome_rt_->BindDC(dc, &rc))) {
        ReleaseChromeResources();
        return;
    }

    float W = static_cast<float>(rc.right - rc.left) / scale;
    float H = static_cast<float>(rc.bottom - rc.top) / scale;

    platform::ComPtr<ID2D1SolidColorBrush> b_rail, b_sidebar, b_input, b_border, b_border_focus;
    platform::ComPtr<ID2D1SolidColorBrush> b_hover, b_active_pill, b_text, b_secondary;
    platform::ComPtr<ID2D1SolidColorBrush> b_icon_muted, b_icon_normal, b_accent, b_accent_hover, b_danger, b_white;

    chrome_rt_->CreateSolidColorBrush(ToD2DColor(palette_.bg_rail), b_rail.Put());
    chrome_rt_->CreateSolidColorBrush(ToD2DColor(palette_.bg_sidebar), b_sidebar.Put());
    chrome_rt_->CreateSolidColorBrush(ToD2DColor(palette_.bg_input), b_input.Put());
    chrome_rt_->CreateSolidColorBrush(ToD2DColor(palette_.border), b_border.Put());
    chrome_rt_->CreateSolidColorBrush(ToD2DColor(palette_.border_focus), b_border_focus.Put());
    chrome_rt_->CreateSolidColorBrush(ToD2DColor(palette_.bg_hover), b_hover.Put());
    chrome_rt_->CreateSolidColorBrush(ToD2DColor(palette_.bg_active_pill), b_active_pill.Put());
    chrome_rt_->CreateSolidColorBrush(ToD2DColor(palette_.text_primary), b_text.Put());
    chrome_rt_->CreateSolidColorBrush(ToD2DColor(palette_.text_secondary), b_secondary.Put());
    chrome_rt_->CreateSolidColorBrush(ToD2DColor(palette_.icon_muted), b_icon_muted.Put());
    chrome_rt_->CreateSolidColorBrush(ToD2DColor(palette_.icon_normal), b_icon_normal.Put());
    chrome_rt_->CreateSolidColorBrush(ToD2DColor(palette_.accent), b_accent.Put());
    chrome_rt_->CreateSolidColorBrush(ToD2DColor(palette_.accent_hover), b_accent_hover.Put());
    chrome_rt_->CreateSolidColorBrush(ToD2DColor(palette_.danger), b_danger.Put());
    chrome_rt_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), b_white.Put());

    chrome_rt_->BeginDraw();
    chrome_rt_->Clear(ToD2DColor(palette_.bg_window));

    // 1. Quiet left rail background
    chrome_rt_->FillRectangle(D2D1::RectF(0.0f, 0.0f, rail_w_dip_, H), b_rail.Get());
    chrome_rt_->DrawLine(D2D1::Point2F(rail_w_dip_, 0.0f), D2D1::Point2F(rail_w_dip_, H), b_border.Get(), 0.75f);

    // 2. Optional collapsible history sidebar background & rounded search box
    if (sidebar_open_ && sidebar_w_dip_ > 0.0f) {
        chrome_rt_->FillRectangle(D2D1::RectF(rail_w_dip_, 0.0f, rail_w_dip_ + sidebar_w_dip_, H), b_sidebar.Get());
        chrome_rt_->DrawLine(D2D1::Point2F(rail_w_dip_ + sidebar_w_dip_, 0.0f),
                             D2D1::Point2F(rail_w_dip_ + sidebar_w_dip_, H), b_border.Get(), 0.75f);
        D2D1_ROUNDED_RECT srr = D2D1::RoundedRect(sidebar_search_rect_, 8.0f, 8.0f);
        chrome_rt_->FillRoundedRectangle(srr, b_input.Get());
        chrome_rt_->DrawRoundedRectangle(srr, b_border.Get(), 1.0f);
    }

    // 3. Minimalist top header wordmark (after left rail)
    if (chrome_fmt_title_) {
        float tx = rail_w_dip_ + 12.0f;
        chrome_rt_->DrawText(L"FlashAsk", 8, chrome_fmt_title_.Get(),
                             D2D1::RectF(tx, 0.0f, tx + 110.0f, top_h_dip_), b_secondary.Get());
    }

    // 4. Unified rounded composer card at bottom
    D2D1_ROUNDED_RECT comp_rr = D2D1::RoundedRect(composer_rect_, 14.0f, 14.0f);
    chrome_rt_->FillRoundedRectangle(comp_rr, b_input.Get());
    chrome_rt_->DrawRoundedRectangle(comp_rr,
                                     input_focused_ ? b_border_focus.Get() : b_border.Get(),
                                     input_focused_ ? 1.25f : 1.0f);

    // 5. Optional compact screenshot attachment chip inside composer card
    if (capture_state_.HasAnyAttachment() && attach_rect_.right > attach_rect_.left) {
        D2D1_ROUNDED_RECT arr = D2D1::RoundedRect(attach_rect_, 8.0f, 8.0f);
        chrome_rt_->FillRoundedRectangle(arr, b_hover.Get());
        if (chrome_fmt_small_ && !attach_status_text_.empty()) {
            float text_x = attach_rect_.left + (thumb_bitmap_ ? 54.0f : 10.0f);
            chrome_rt_->DrawText(attach_status_text_.c_str(),
                                 static_cast<UINT32>(attach_status_text_.size()),
                                 chrome_fmt_small_.Get(),
                                 D2D1::RectF(text_x, attach_rect_.top, attach_rect_.right - 30.0f, attach_rect_.bottom),
                                 b_secondary.Get());
        }
    }

    // 6. All vector icon buttons
    for (const auto& btn : buttons_) {
        if (!btn.visible) continue;
        bool is_hover = (btn.id == hovered_btn_);
        bool is_press = (btn.id == pressed_btn_);

        if (btn.id == ChromeBtnId::Send) {
            float r = (btn.rect.right - btn.rect.left) * 0.5f;
            float cx = (btn.rect.left + btn.rect.right) * 0.5f;
            float cy = (btn.rect.top + btn.rect.bottom) * 0.5f;
            ID2D1Brush* bg = stream_running_
                ? b_danger.Get()
                : ((is_hover || is_press) ? b_accent_hover.Get() : b_accent.Get());
            chrome_rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), bg);
            DrawVectorIcon(btn, b_white.Get());
        } else {
            D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(btn.rect, 8.0f, 8.0f);
            if (btn.active && !btn.subtle) {
                chrome_rt_->FillRoundedRectangle(rr, b_active_pill.Get());
            } else if (is_hover || is_press || (btn.active && btn.subtle)) {
                chrome_rt_->FillRoundedRectangle(rr, b_hover.Get());
            }

            ID2D1Brush* fg = nullptr;
            if (btn.active && !btn.subtle) {
                fg = b_accent.Get();
            } else if (btn.subtle) {
                fg = (is_hover || btn.active) ? b_text.Get() : b_icon_muted.Get();
            } else {
                fg = is_hover ? b_text.Get() : b_icon_normal.Get();
            }
            DrawVectorIcon(btn, fg);
        }
    }

    // 7. Subtle 1px outer frame border for crisp definition on any wallpaper
    D2D1_ROUNDED_RECT frame_rr = D2D1::RoundedRect(
        D2D1::RectF(0.5f, 0.5f, W - 0.5f, H - 0.5f),
        dwm_rounded_ ? 8.0f : 14.0f,
        dwm_rounded_ ? 8.0f : 14.0f);
    chrome_rt_->DrawRoundedRectangle(frame_rr, b_border.Get(), 1.0f);

    HRESULT hr = chrome_rt_->EndDraw();
    if (hr == static_cast<HRESULT>(D2DERR_RECREATE_TARGET)) {
        ReleaseChromeResources();
    }
}

ChromeBtnId MainWindow::HitTestButton(float dip_x, float dip_y) const {
    for (const auto& b : buttons_) {
        if (!b.visible) continue;
        if (dip_x >= b.rect.left && dip_x <= b.rect.right &&
            dip_y >= b.rect.top && dip_y <= b.rect.bottom) {
            return b.id;
        }
    }
    return ChromeBtnId::None;
}

void MainWindow::UpdateHoverTooltip(ChromeBtnId hovered) {
    if (!hwnd_tooltip_) return;
    std::wstring tip;
    for (const auto& b : buttons_) {
        if (b.id == hovered && b.visible) {
            tip = b.tooltip;
            break;
        }
    }
    TOOLINFOW ti{};
    ti.cbSize = sizeof(ti);
    ti.hwnd = hwnd_;
    ti.uId = 1;
    ti.lpszText = const_cast<wchar_t*>(tip.c_str());
    SendMessageW(hwnd_tooltip_, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&ti));
}

void MainWindow::HandleButtonClick(ChromeBtnId id) {
    switch (id) {
        case ChromeBtnId::NewChat:
            StartNewConversation();
            break;
        case ChromeBtnId::History:
            sidebar_open_ = !sidebar_open_;
            if (sidebar_open_) RefreshHistoryList();
            LayoutControls();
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
            UpdateButtonStates();
            if (!settings_.auto_capture_enabled) {
                ClearPendingImage();
            } else {
                CaptureCurrentScreenWithBriefHide();
            }
            break;
        case ChromeBtnId::Send:
            SendCurrentInput();
            break;
        case ChromeBtnId::ClearImage:
            ClearPendingImage();
            break;
        case ChromeBtnId::DeleteConv:
            DeleteSelectedConversation();
            break;
        default:
            break;
    }
}

// ---------------------------------------------------------------------------
// Auto-Capture on Wake & Async Encoding
// ---------------------------------------------------------------------------

void MainWindow::BeginAsyncEncodeCapture(capture::RawScreenBitmap raw) {
    if (!raw) return;

    UINT dpi = platform::GetWindowDpiSafe(hwnd_);
    int tw = MulDiv(44, static_cast<int>(dpi), 96);
    int th = MulDiv(24, static_cast<int>(dpi), 96);
    HBITMAP thumb = capture::ScreenCapture::CreateThumbnailBitmap(raw.hbm, raw.width, raw.height, tw, th);
    SetThumbnailBitmap(thumb);

    uint64_t gen = capture_state_.BeginAsyncCapture(raw.width, raw.height);
    UpdateAttachmentBar();
    UpdateButtonStates();

    auto bridge = capture_bridge_;
    std::thread([bridge, gen, raw_bmp = std::move(raw)]() mutable {
        std::optional<ImageAttachment> encoded;
        try {
            encoded = capture::ScreenCapture::EncodeHBitmap(raw_bmp.hbm);
        } catch (const std::exception& ex) {
            platform::LogDiagnostic("capture_encode", ex.what());
        } catch (...) {
            platform::LogDiagnostic("capture_encode", "unknown exception");
        }
        raw_bmp.Reset();
        if (!bridge->alive.load(std::memory_order_acquire)) return;
        {
            std::lock_guard<std::mutex> lock(bridge->mutex);
            if (gen >= bridge->completed_gen) {
                bridge->completed_gen = gen;
                bridge->completed_image = std::move(encoded);
                bridge->has_result = true;
            }
        }
        if (bridge->alive.load(std::memory_order_acquire) && bridge->hwnd) {
            PostMessageW(bridge->hwnd, kMsgCaptureEncoded, 0, 0);
        }
    }).detach();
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
    if (!has_res) return;

    bool should_send_now = capture_state_.CompleteAsyncCapture(gen, std::move(encoded));
    if (!capture_state_.HasAnyAttachment()) {
        SetThumbnailBitmap(nullptr);
    }
    UpdateAttachmentBar();
    UpdateButtonStates();

    if (should_send_now) {
        SendCurrentInput();
    }
}

void MainWindow::CaptureCurrentScreenWithBriefHide() {
    // Use WDA_EXCLUDEFROMCAPTURE (Win10 2004+ / Win11) to capture the screen behind FlashAsk
    // without hiding, flashing, or losing focus on the window.
    constexpr DWORD kWdaNone = 0x00000000;
    constexpr DWORD kWdaExcludeFromCapture = 0x00000011;

    capture::RawScreenBitmap raw;
    if (visible_ && SetWindowDisplayAffinity(hwnd_, kWdaExcludeFromCapture)) {
        DwmFlush();
        DwmFlush();
        raw = capture::ScreenCapture::CaptureRawFullScreen();
        SetWindowDisplayAffinity(hwnd_, kWdaNone);
    } else {
        // Fallback for legacy Windows 10 builds (< 2004)
        bool was_visible = visible_;
        if (was_visible) {
            ShowWindow(hwnd_, SW_HIDE);
            UpdateWindow(hwnd_);
            Sleep(45);
        }
        raw = capture::ScreenCapture::CaptureRawFullScreen();
        if (was_visible) {
            ShowWindow(hwnd_, SW_SHOW);
            SetForegroundWindow(hwnd_);
            SetFocus(hwnd_input_);
        }
    }

    if (raw) {
        BeginAsyncEncodeCapture(std::move(raw));
    }
}

void MainWindow::ToggleVisibility() {
    if (visible_) {
        HideToTray();
    } else {
        ShowAndFocus();
    }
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
        focus_.CapturePreviousForeground(hwnd_);

        if (settings_.auto_capture_enabled) {
            pre_show_capture = capture::ScreenCapture::CaptureRawFullScreen();
        }
        platform::CenterWindowOnActiveMonitor(hwnd_, settings_.window_width, settings_.window_height);

        BOOL cloak = TRUE;
        if (SUCCEEDED(DwmSetWindowAttribute(hwnd_, 13 /* DWMWA_CLOAK */, &cloak, sizeof(cloak)))) {
            cloak_guard.cloaked = true;
        }
    }

    visible_ = true;
    focus_.BringToFront(hwnd_);

    if (pre_show_capture) {
        BeginAsyncEncodeCapture(std::move(pre_show_capture));
    } else {
        LayoutControls();
    }

    if (waking_from_hidden) {
        RedrawWindow(hwnd_, nullptr, nullptr,
                     RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN | RDW_FRAME);
        DwmFlush();
        cloak_guard.UncloakNow();
    } else {
        InvalidateRect(hwnd_, nullptr, FALSE);
        InvalidateRect(hwnd_chat_, nullptr, FALSE);
    }

    SetFocus(hwnd_input_);

    if (!settings_.capture_notice_shown && settings_.auto_capture_enabled) {
        settings_.capture_notice_shown = true;
        db_.SaveSettings(settings_);
        PostMessageW(hwnd_, kMsgFirstCaptureNotice, 0, 0);
    }
}

void MainWindow::HideToTray() {
    visible_ = false;
    hovered_btn_ = ChromeBtnId::None;
    pressed_btn_ = ChromeBtnId::None;
    KillTimer(hwnd_, kTimerStreamRepaint);
    stream_timer_active_ = false;

    focus_.RestorePrevious(hwnd_);

    // Release ALL GPU & page-cache resources while hidden to keep idle RAM ~2 MB
    ReleaseChromeResources();
    renderer_.ReleaseDeviceResources();
    db_.ShrinkMemory();
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
}

void MainWindow::ExitApplication() {
    exiting_ = true;
    if (capture_bridge_) {
        capture_bridge_->alive.store(false, std::memory_order_release);
    }
    if (stream_bridge_) {
        stream_bridge_->alive.store(false, std::memory_order_release);
    }
    http_.Cancel();
    RECT rc{};
    if (visible_ && GetWindowRect(hwnd_, &rc)) {
        UINT dpi = platform::GetWindowDpiSafe(hwnd_);
        settings_.window_width = MulDiv(rc.right - rc.left, 96, static_cast<int>(dpi));
        settings_.window_height = MulDiv(rc.bottom - rc.top, 96, static_cast<int>(dpi));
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

void MainWindow::StartNewConversation() {
    StopStreaming();
    active_conv_id_ = 0;
    messages_.clear();
    scroll_y_ = 0.0f;
    pending_scroll_to_msg_ = -1;
    auto_scroll_ = true;
    renderer_.InvalidateLayout();
    ClearPendingImage();
    InvalidateRect(hwnd_chat_, nullptr, FALSE);
    SetFocus(hwnd_input_);
}

void MainWindow::RefreshHistoryList(const std::string& search_query) {
    history_items_ = search_query.empty()
        ? db_.ListConversations(kHistoryPageSize, 0)
        : db_.SearchConversations(search_query, kHistoryPageSize);

    SendMessageW(hwnd_sidebar_list_, LB_RESETCONTENT, 0, 0);
    for (const auto& item : history_items_) {
        std::wstring wt = utf8::ToWide(item.title);
        SendMessageW(hwnd_sidebar_list_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wt.c_str()));
    }
}

void MainWindow::LoadConversation(int64_t conversation_id) {
    if (conversation_id <= 0) return;
    StopStreaming();
    active_conv_id_ = conversation_id;
    messages_ = db_.GetMessages(conversation_id, 200, 0);
    scroll_y_ = 0.0f;
    pending_scroll_to_msg_ = -1;
    auto_scroll_ = true;
    renderer_.InvalidateLayout();
    InvalidateRect(hwnd_chat_, nullptr, FALSE);
    ScrollToBottom();
}

void MainWindow::DeleteSelectedConversation() {
    int sel = static_cast<int>(SendMessageW(hwnd_sidebar_list_, LB_GETCURSEL, 0, 0));
    if (sel < 0 || sel >= static_cast<int>(history_items_.size())) return;
    int64_t id = history_items_[sel].id;
    db_.DeleteConversation(id);
    if (active_conv_id_ == id) {
        StartNewConversation();
    }
    RefreshHistoryList();
}

void MainWindow::TryPasteClipboardImage() {
    bool added = false;
    size_t remain = capture::PendingCaptureState::kMaxImages > capture_state_.ImageCount()
                        ? (capture::PendingCaptureState::kMaxImages - capture_state_.ImageCount())
                        : 0;
    if (remain == 0) return;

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

    if (added) {
        UpdateAttachmentBar();
        UpdateButtonStates();
    }
}

void MainWindow::HandleDroppedFiles(HDROP hdrop) {
    if (!hdrop) return;
    UINT count = DragQueryFileW(hdrop, 0xFFFFFFFF, nullptr, 0);
    bool added = false;
    for (UINT i = 0; i < count; ++i) {
        if (capture_state_.ImageCount() >= capture::PendingCaptureState::kMaxImages) break;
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
    if (added) {
        UpdateAttachmentBar();
        UpdateButtonStates();
        if (visible_) SetFocus(hwnd_input_);
    }
}

void MainWindow::ClearPendingImage() {
    capture_state_.Clear();
    SetThumbnailBitmap(nullptr);
    UpdateAttachmentBar();
    UpdateButtonStates();
}

void MainWindow::SendCurrentInput() {
    if (stream_running_) {
        StopStreaming();
        return;
    }

    if (!security::CredentialStore::HasApiKey()) {
        MessageBoxW(hwnd_, L"请先在设置中配置 DeepSeek API Key。", L"FlashAsk", MB_OK | MB_ICONINFORMATION);
        OpenSettings();
        return;
    }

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

    if (capture_state_.RequestSendWaitIfEncoding()) {
        UpdateButtonStates();
        return;
    }

    if (active_conv_id_ == 0) {
        std::string title = network::GenerateLocalTitle(text.empty() ? "屏幕提问" : text);
        active_conv_id_ = db_.CreateConversation(title);
        RefreshHistoryList();
    }

    Message user_msg;
    user_msg.conversation_id = active_conv_id_;
    user_msg.role = MessageRole::User;
    user_msg.content = text;
    user_msg.status = MessageStatus::Complete;
    user_msg.created_at = NowSec();

    auto ready_imgs = capture_state_.TakeReadyImages();
    if (!ready_imgs.empty()) {
        user_msg.images = std::move(ready_imgs);
        SetThumbnailBitmap(nullptr);
        UpdateAttachmentBar();
    }

    user_msg.id = db_.InsertMessage(user_msg);
    messages_.push_back(std::move(user_msg));

    SetWindowTextW(hwnd_input_, L"");
    StartStreamForCurrentConversation();
}

void MainWindow::RegenerateLastReply() {
    if (stream_running_ || messages_.empty()) return;
    if (messages_.back().role == MessageRole::Assistant) {
        db_.DeleteMessage(messages_.back().id);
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

    std::vector<Message> request_history = messages_;

    Message assistant_msg;
    assistant_msg.conversation_id = active_conv_id_;
    assistant_msg.role = MessageRole::Assistant;
    assistant_msg.status = MessageStatus::Streaming;
    assistant_msg.created_at = NowSec();
    assistant_msg.id = db_.InsertMessage(assistant_msg);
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
        gen = http_.StartChatStream(api_key, request_history, opts, std::move(cb));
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
    // Mark current generation inactive immediately so UI feels instant & responsive
    stream_running_ = false;
    KillTimer(hwnd_, kTimerStreamRepaint);
    stream_timer_active_ = false;
    FlushPendingStreamDeltas();
    {
        std::lock_guard<std::mutex> lock(stream_bridge_->mutex);
        stream_bridge_->active_gen = 0;
    }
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
        if (auto_scroll_) ScrollToBottom();
    }
}

void MainWindow::ScrollToBottom() {
    RECT rc{};
    if (!hwnd_chat_ || !GetClientRect(hwnd_chat_, &rc)) return;
    UINT dpi = platform::GetWindowDpiSafe(hwnd_);
    float vh = static_cast<float>(rc.bottom - rc.top) / (static_cast<float>(dpi) / 96.0f);
    scroll_y_ = std::max(0.0f, total_doc_height_ - vh);
}


void MainWindow::OpenImagePreview(const ImageAttachment& img, int64_t key_id) {
    if (img.base64_data.empty()) return;
    try {
        auto bytes = capture::Base64Decode(img.base64_data);
        if (bytes.empty()) return;

        wchar_t* appdata = nullptr;
        std::filesystem::path dir;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &appdata)) && appdata) {
            dir = std::filesystem::path(appdata) / L"FlashAsk" / L"preview_cache";
            CoTaskMemFree(appdata);
        } else {
            dir = std::filesystem::temp_directory_path() / L"FlashAskPreview";
        }
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);

        // Keep at most 10 cached preview files on disk so storage stays tiny.
        std::vector<std::filesystem::directory_entry> existing;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (entry.is_regular_file(ec)) existing.push_back(entry);
        }
        if (existing.size() >= 10) {
            std::sort(existing.begin(), existing.end(), [](const auto& a, const auto& b) {
                std::error_code e1, e2;
                return a.last_write_time(e1) < b.last_write_time(e2);
            });
            for (size_t i = 0; i + 9 < existing.size(); ++i) {
                std::filesystem::remove(existing[i].path(), ec);
            }
        }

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
    auto res = ShowSettingsDialog(hwnd_, settings_);
    if (!res.saved) return;

    bool hotkey_changed = (res.settings.hotkey_modifiers != settings_.hotkey_modifiers ||
                           res.settings.hotkey_vk != settings_.hotkey_vk);
    settings_ = res.settings;
    db_.SaveSettings(settings_);
    ApplyTheme();

    if (hotkey_changed) {
        RegisterConfiguredHotkey(true);
    }
    if (res.clear_history_requested) {
        StopStreaming();
        db_.ClearAllHistory();
        StartNewConversation();
        RefreshHistoryList();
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
            BeginPaint(hwnd, &ps);
            try {
                self->renderer_.Render(hwnd, self->messages_, self->stream_running_,
                                       self->scroll_y_, self->total_doc_height_,
                                       self->pending_scroll_to_msg_);
                self->pending_scroll_to_msg_ = -1;
            } catch (const std::exception& ex) {
                platform::LogDiagnostic("chat_render", ex.what());
            } catch (...) {
                platform::LogDiagnostic("chat_render", "unknown exception");
            }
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
            if (self->chat_selecting_) {
                self->chat_selecting_ = false;
                ReleaseCapture();
            }
            float drag_dist = std::hypot(dx - self->chat_down_x_, dy - self->chat_down_y_);
            if (drag_dist > 3.0f && self->renderer_.HasSelection()) {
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
            } else if (hit.action == render::HitActionType::Regenerate) {
                self->RegenerateLastReply();
            } else if (hit.action == render::HitActionType::OpenUrl) {
                platform::OpenExternalUrlSafe(hit.payload.c_str());
            } else if (hit.action == render::HitActionType::OpenImage &&
                       hit.message_index < self->messages_.size() &&
                       hit.image_index < self->messages_[hit.message_index].images.size()) {
                const auto& m = self->messages_[hit.message_index];
                self->OpenImagePreview(m.images[hit.image_index], m.id * 16 + static_cast<int64_t>(hit.image_index));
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
        case WM_SETFOCUS:
            self->input_focused_ = true;
            InvalidateRect(self->hwnd_, nullptr, FALSE);
            break;
        case WM_KILLFOCUS:
            self->input_focused_ = false;
            InvalidateRect(self->hwnd_, nullptr, FALSE);
            break;
        case WM_IME_STARTCOMPOSITION:
            self->ime_composing_ = true;
            break;
        case WM_IME_ENDCOMPOSITION:
            self->ime_composing_ = false;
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
                    self->SendCurrentInput();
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
            if (wp == VK_RETURN && !(GetKeyState(VK_SHIFT) & 0x8000) && !self->ime_composing_) {
                return 0;
            }
            break;
    }
    return CallWindowProcW(self->orig_edit_proc_, hwnd, msg, wp, lp);
}

LRESULT MainWindow::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_HOTKEY:
            if (wp == platform::HotkeyManager::kToggleHotkeyId) {
                ToggleVisibility();
                return 0;
            }
            break;

        case kMsgWakeExisting:
            ShowAndFocus();
            return 0;

        case kMsgCaptureEncoded:
            HandleAsyncCaptureCompleted();
            return 0;

        case kMsgFirstCaptureNotice:
            MessageBoxW(
                hwnd_,
                L"FlashAsk 默认已开启「附带截屏」功能：\n\n"
                L"• 每次按快捷键唤醒窗口时，会自动截取当前屏幕完整画面。\n"
                L"• 截图仅保留在本地内存，只有在您主动按下发送后才会随问题一同上传至 DeepSeek。\n"
                L"• 您可随时点击输入框左下角的相机图标关闭此功能，或点击缩略图右侧 × 移除当前画面。",
                L"FlashAsk 隐私提示",
                MB_OK | MB_ICONINFORMATION);
            SetFocus(hwnd_input_);
            return 0;

        case platform::TrayIcon::kTrayCallbackMsg:
            if (lp == WM_LBUTTONUP) {
                ToggleVisibility();
            } else if (lp == WM_RBUTTONUP) {
                tray_.ShowContextMenu(hwnd_, visible_);
            }
            return 0;

        case WM_NCHITTEST: {
            LRESULT hit = DefWindowProcW(hwnd_, msg, wp, lp);
            if (hit == HTCLIENT) {
                POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                ScreenToClient(hwnd_, &pt);
                float scale = static_cast<float>(platform::GetWindowDpiSafe(hwnd_)) / 96.0f;
                float dx = static_cast<float>(pt.x) / scale;
                float dy = static_cast<float>(pt.y) / scale;
                // Draggable top bar ONLY where no icon button is located
                if (dy < top_h_dip_ && HitTestButton(dx, dy) == ChromeBtnId::None) {
                    return HTCAPTION;
                }
            }
            return hit;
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
            if (hovered_btn_ != ChromeBtnId::None || pressed_btn_ != ChromeBtnId::None) {
                hovered_btn_ = ChromeBtnId::None;
                pressed_btn_ = ChromeBtnId::None;
                UpdateHoverTooltip(ChromeBtnId::None);
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return 0;

        case WM_SETCURSOR:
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
                SetCapture(hwnd_);
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            // Clicking inside the composer card outside the edit box focuses the edit box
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
                if (HitTestButton(dx, dy) == down) {
                    HandleButtonClick(down);
                }
                InvalidateRect(hwnd_, nullptr, FALSE);
                return 0;
            }
            if (const auto* first_img = capture_state_.FirstReadyImage();
                first_img != nullptr &&
                dx >= attach_rect_.left && dx <= attach_rect_.right - 28.0f &&
                dy >= attach_rect_.top && dy <= attach_rect_.bottom) {
                OpenImagePreview(*first_img, 0);
                return 0;
            }
            break;
        }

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
            SetBkColor(dc, ToColorRef(palette_.bg_input));
            return reinterpret_cast<LRESULT>(input_brush_);
        }
        case WM_CTLCOLOREDIT: {
            HDC dc = reinterpret_cast<HDC>(wp);
            SetTextColor(dc, ToColorRef(palette_.text_primary));
            SetBkColor(dc, ToColorRef(palette_.bg_input));
            return reinterpret_cast<LRESULT>(input_brush_);
        }
        case WM_CTLCOLORLISTBOX: {
            HDC dc = reinterpret_cast<HDC>(wp);
            SetTextColor(dc, ToColorRef(palette_.text_primary));
            SetBkColor(dc, ToColorRef(palette_.bg_sidebar));
            return reinterpret_cast<LRESULT>(sidebar_brush_);
        }

        case WM_SIZE:
            LayoutControls();
            return 0;

        case WM_DPICHANGED: {
            auto* suggested = reinterpret_cast<const RECT*>(lp);
            if (suggested) {
                SetWindowPos(hwnd_, nullptr,
                             suggested->left, suggested->top,
                             suggested->right - suggested->left,
                             suggested->bottom - suggested->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
            ApplyTheme();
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
                case kIdBtnSettingsCmd:
                case platform::TrayIcon::kCmdSettings:
                    if (!visible_) ShowAndFocus();
                    OpenSettings();
                    return 0;
                case kIdSidebarList:
                    if (code == LBN_SELCHANGE) {
                        int sel = static_cast<int>(SendMessageW(hwnd_sidebar_list_, LB_GETCURSEL, 0, 0));
                        if (sel >= 0 && sel < static_cast<int>(history_items_.size())) {
                            LoadConversation(history_items_[sel].id);
                        }
                    }
                    return 0;
                case kIdSidebarSearch:
                    if (code == EN_CHANGE) {
                        int len = GetWindowTextLengthW(hwnd_sidebar_search_);
                        std::wstring wq(static_cast<size_t>(len), L'\0');
                        if (len > 0) GetWindowTextW(hwnd_sidebar_search_, wq.data(), len + 1);
                        RefreshHistoryList(utf8::FromWide(wq));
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
                    SetTimer(hwnd_, kTimerStreamRepaint, 33, nullptr);
                    stream_timer_active_ = true;
                }
            } else {
                FlushPendingStreamDeltas();
            }
            return 0;

        case WM_TIMER:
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
                db_.UpdateMessage(m);
            }

            UpdateButtonStates();
            if (visible_) {
                InvalidateRect(hwnd_chat_, nullptr, FALSE);
                if (auto_scroll_) ScrollToBottom();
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
