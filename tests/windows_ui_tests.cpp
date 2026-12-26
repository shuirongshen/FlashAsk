#include "ui/main_window.h"
#include "platform/utf8.h"
#include <commctrl.h>
#include <dwmapi.h>
#include <windowsx.h>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace flashask::ui {

#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while(false)

// Exercise the real HWNDs without a tray icon, global hotkey, clipboard, credentials,
// desktop capture, network or the user's database. All pixels come from a memory DC.
struct WindowTest {
    static void CheckStreamingBlockLayout() {
        using render::BlockType;
        using render::HitActionType;
        render::ChatRenderer renderer;
        CHECK(renderer.InitializeFactories());
        Message msg;
        msg.id = 1;
        msg.role = MessageRole::Assistant;
        msg.status = MessageStatus::Streaming;
        msg.content = "[参考](https://example.com)\n\n```c\nreturn 0;\n```\n\n"
                      "1. 保存结果\n\n| 名称 | 值 |";
        std::vector<render::HitTarget> targets;
        auto layout = [&](float width) {
            targets.clear();
            return renderer.MeasureAndLayoutMessage(0, msg, width, 14, targets, false);
        };
        layout(680);
        auto& entry = renderer.cache_.front();
        CHECK(entry.blocks.size() == 4 && entry.blocks[3].type == BlockType::Paragraph);
        const auto paragraph = entry.blocks[0].text_layout;
        const auto code = entry.blocks[1].text_layout;
        const auto list = entry.blocks[2].text_layout;
        CHECK(paragraph && code && list);
        const float before_thinking = entry.blocks[0].top_offset;

        msg.reasoning_content = "比较两种结果。";
        msg.thinking_expanded = true;
        msg.content += "\n| --- | --- |\n| 一 | 二 |\n\n最后";
        layout(680);
        CHECK(entry.blocks.size() == 5 && entry.blocks[3].type == BlockType::Table);
        CHECK(entry.blocks[3].table_rows.size() == 2);
        CHECK(entry.blocks[0].top_offset > before_thinking);
        CHECK(entry.blocks[0].text_layout.Get() == paragraph.Get());
        CHECK(entry.blocks[1].text_layout.Get() == code.Get());
        CHECK(entry.blocks[2].text_layout.Get() == list.Get());
        const auto thinking = entry.thinking_layout;
        const auto tail = entry.blocks[4].text_layout;
        CHECK(thinking && tail);

        msg.content += "一段";
        const float streamed_height = layout(680);
        CHECK(entry.thinking_layout.Get() == thinking.Get());
        CHECK(entry.blocks[4].text_layout.Get() != tail.Get());
        CHECK(entry.blocks[4].plain_wtext == L"最后一段");
        CHECK(std::ranges::any_of(targets, [](const auto& hit) {
            return hit.action == HitActionType::OpenUrl && hit.payload == "https://example.com";
        }));

        render::ChatRenderer cold;
        CHECK(cold.InitializeFactories());
        std::vector<render::HitTarget> cold_targets;
        CHECK(cold.MeasureAndLayoutMessage(0, msg, 680, 14, cold_targets, false) == streamed_height);
        CHECK(cold_targets.size() == targets.size());
        for (size_t i = 0; i < targets.size(); ++i) {
            const auto& a = targets[i];
            const auto& b = cold_targets[i];
            CHECK(a.action == b.action && a.payload == b.payload);
            CHECK(a.rect.left == b.rect.left && a.rect.top == b.rect.top &&
                  a.rect.right == b.rect.right && a.rect.bottom == b.rect.bottom);
        }

        layout(410);
        CHECK(entry.blocks[0].text_layout && entry.blocks[0].text_layout.Get() != paragraph.Get());
        const auto narrow_paragraph = entry.blocks[0].text_layout;
        msg.status = MessageStatus::Complete;
        layout(410);
        CHECK(entry.blocks[0].text_layout.Get() == narrow_paragraph.Get());
        CHECK(entry.streaming_blocks.empty());
    }

    static void BenchmarkStreamingLayout() {
        constexpr std::wstring_view section =
            L"### 检查输入\n\n"
            L"先看编译器报告的第一条错误，再回到对应的函数检查参数。这里需要区分输入读取失败和计算结果不符合预期。"
            L"标出最早出现异常的语句，保留能复现错误的最小输入，然后逐项核对函数的返回值、数组长度和下标范围。\n"
            L"1. 检查变量是否初始化，以及循环退出后还会不会使用这个变量。\n"
            L"2. 检查边界条件，先验证空输入，再验证长度为一和达到上限的情况。\n\n"
            L"```c\nif (count > 0) {\n    printf(\"%d\\n\", count);\n}\n```\n\n";
        std::wstring answer;
        while (answer.size() < 5000) answer += section;
        std::vector<std::string> chunks;
        for (size_t i = 0; i < answer.size(); i += 32) {
            chunks.push_back(utf8::FromWide(std::wstring_view(answer).substr(i, 32)));
        }

        render::ChatRenderer renderer;
        CHECK(renderer.InitializeFactories());
        std::vector<render::HitTarget> targets;
        std::vector<double> timings;
        timings.reserve(5 * chunks.size());
        using Clock = std::chrono::steady_clock;
        for (int pass = 0; pass < 6; ++pass) {
            renderer.InvalidateLayout();
            Message answer_message;
            answer_message.id = 1;
            answer_message.role = MessageRole::Assistant;
            answer_message.status = MessageStatus::Streaming;
            for (const auto& chunk : chunks) {
                answer_message.content += chunk;
                targets.clear();
                const auto start = Clock::now();
                const float height = renderer.MeasureAndLayoutMessage(0, answer_message, 680, 14, targets, false);
                const auto end = Clock::now();
                CHECK(height > 0);
                if (pass > 0) timings.push_back(std::chrono::duration<double, std::milli>(end - start).count());
            }
        }
        std::sort(timings.begin(), timings.end());
        const size_t p95 = (timings.size() * 95 + 99) / 100 - 1;
        std::cout << answer.size() << " characters, " << chunks.size() << " frames/run, "
                  << timings.size() << " timed frames, median " << timings[timings.size() / 2]
                  << " ms, p95 " << timings[p95] << " ms\n";
    }

    static void Snapshot(MainWindow& w, const char* filename) {
        platform::ScopedWindowDC dc(w.hwnd_);
        platform::UniqueMemDC buffer(CreateCompatibleDC(dc.Get()));
        RECT r{};
        GetClientRect(w.hwnd_, &r);
        platform::UniqueGdi<HBITMAP> bmp(CreateCompatibleBitmap(dc.Get(), r.right, r.bottom));
        auto prev = SelectObject(buffer.Get(), bmp.Get());
        if (w.compact_ && !w.sidebar_open_) {
            SetDCBrushColor(buffer.Get(), RGB(68,68,68));
            FillRect(buffer.Get(), &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            platform::UniqueGdi<HRGN> clip(CreateRectRgn(0,0,0,0));
            CHECK(GetWindowRgn(w.hwnd_, clip.Get()) == COMPLEXREGION);
            CHECK(SelectClipRgn(buffer.Get(), clip.Get()) != ERROR);
        }
        w.PaintChrome(buffer.Get(), r);
        if (w.compact_ && !w.sidebar_open_) {
            SelectClipRgn(buffer.Get(), nullptr);
            CHECK(GetPixel(buffer.Get(), 0, 0) == RGB(68,68,68));
            CHECK(GetPixel(buffer.Get(), r.right/2, 1) == ToColorRef(w.palette_.bg_window));
            CHECK(GetPixel(buffer.Get(), r.right/2, r.bottom-2) == ToColorRef(w.palette_.bg_window));
            const UINT dpi = platform::GetWindowDpiSafe(w.hwnd_);
            auto pixel = [&](float x, float y) {
                return GetPixel(buffer.Get(), MulDiv(static_cast<int>(x),dpi,96),
                                MulDiv(static_cast<int>(y),dpi,96));
            };
            for (const auto& button : w.buttons_) {
                if (button.id != ChromeBtnId::CaptureToggle && button.id != ChromeBtnId::ThinkToggle &&
                    button.id != ChromeBtnId::SearchToggle) continue;
                const auto expected = ToColorRef(button.active ? w.palette_.bg_active_pill : w.palette_.bg_window);
                CHECK(pixel(button.rect.left + 6, button.rect.top + 11) == expected);
                CHECK(pixel(button.rect.left + 17, button.rect.bottom - 4) == expected);
            }
        }
        CHECK(w.chrome_rt_);
        if (GetWindowLongW(w.hwnd_chat_, GWL_STYLE) & WS_VISIBLE) {
            RECT area{};
            GetClientRect(w.hwnd_chat_, &area);
            MapWindowPoints(w.hwnd_chat_, w.hwnd_, reinterpret_cast<POINT*>(&area), 2);
            float dpi = static_cast<float>(platform::GetWindowDpiSafe(w.hwnd_));
            auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), dpi, dpi);
            platform::ComPtr<ID2D1DCRenderTarget> target;
            render::ChatRenderer preview;
            CHECK(preview.InitializeFactories());
            CHECK(SUCCEEDED(preview.d2d_factory_->CreateDCRenderTarget(&props, target.Put())));
            CHECK(SUCCEEDED(target->BindDC(buffer.Get(), &area)));
            preview.SetTheme(w.palette_);
            preview.Resize(w.hwnd_chat_, area.right-area.left, area.bottom-area.top, dpi/96.f);
            preview.BindTarget(target.Get());
            float scroll = 0, height = 0;
            CHECK(preview.Render(w.hwnd_chat_, w.messages_, false, scroll, height));
            CHECK(height > 0 && preview.RenderTarget());
        }
        for (HWND child : {w.hwnd_input_, w.hwnd_sidebar_search_, w.hwnd_sidebar_list_}) {
            if (!(GetWindowLongW(child, GWL_STYLE) & WS_VISIBLE)) continue;
            POINT pt{};
            MapWindowPoints(child, w.hwnd_, &pt, 1);
            int saved = SaveDC(buffer.Get());
            SetViewportOrgEx(buffer.Get(), pt.x, pt.y, nullptr);
            SendMessageW(child, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(buffer.Get()), PRF_CLIENT | PRF_ERASEBKGND);
            RestoreDC(buffer.Get(), saved);
        }
        if (w.sidebar_open_ && !w.history_items_.empty()) {
            auto selected = SendMessageW(w.hwnd_sidebar_list_, LB_GETCURSEL, 0, 0);
            RECT row{};
            CHECK(SendMessageW(w.hwnd_sidebar_list_, LB_GETITEMRECT, selected, reinterpret_cast<LPARAM>(&row)) != LB_ERR);
            MapWindowPoints(w.hwnd_sidebar_list_, w.hwnd_, reinterpret_cast<POINT*>(&row), 2);
            const UINT dpi = platform::GetWindowDpiSafe(w.hwnd_);
            const int inner = MulDiv(1, dpi, 96);
            const int y = row.top + MulDiv(4, dpi, 96);
            const int center = (row.left + row.right) / 2;
            const auto page = ToColorRef(w.palette_.bg_sidebar);
            const auto active = ToColorRef(w.palette_.bg_active_pill);
            CHECK(GetPixel(buffer.Get(), row.left + inner, y) == page);
            CHECK(GetPixel(buffer.Get(), row.right - 1 - inner, y) == page);
            CHECK(GetPixel(buffer.Get(), center, y) == active);
            CHECK(GetPixel(buffer.Get(), center, row.top + inner) == page);
        }
        SelectObject(buffer.Get(), prev);
        auto img = capture::ScreenCapture::EncodeHBitmap(bmp.Get());
        CHECK(img && img->mime_type == "image/png");
        auto data = capture::Base64Decode(img->base64_data);
        std::ofstream out(filename, std::ios::binary);
        out.write(reinterpret_cast<const char*>(data.data()), data.size());
        CHECK(out.good());
    }

    static void CheckGreeting(MainWindow& w) {
        for (int i = 0; i < 64; ++i) {
            const auto previous = w.greeting_index_;
            w.SelectWakeGreeting();
            CHECK(w.greeting_index_ < 15 && w.greeting_index_ != previous);
        }
        const auto selected = w.greeting_index_;
        RECT bounds{};
        CHECK(GetClientRect(w.hwnd_input_, &bounds));
        platform::ScopedWindowDC dc(w.hwnd_input_);
        platform::UniqueMemDC buffer(CreateCompatibleDC(dc.Get()));
        platform::UniqueGdi<HBITMAP> bmp(CreateCompatibleBitmap(dc.Get(), bounds.right, bounds.bottom));
        const auto previous = SelectObject(buffer.Get(), bmp.Get());
        const UINT dpi = platform::GetWindowDpiSafe(w.hwnd_);
        auto prompt_pixels = [&] {
            SendMessageW(w.hwnd_input_, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(buffer.Get()),
                         PRF_CLIENT | PRF_ERASEBKGND);
            const auto bg = ToColorRef(w.palette_.bg_window);
            int count = 0;
            for (int y = 0; y < MulDiv(22, dpi, 96); ++y)
                for (int x = MulDiv(22,dpi,96); x < MulDiv(220,dpi,96); ++x)
                    if (GetPixel(buffer.Get(), x, y) != bg) ++count;
            return count;
        };
        CHECK(!GetWindowTextLengthW(w.hwnd_input_) && prompt_pixels() > 10);
        SetWindowTextW(w.hwnd_input_, L"x");
        CHECK(prompt_pixels() == 0);
        SetWindowTextW(w.hwnd_input_, L"");
        CHECK(prompt_pixels() > 10);
        w.ime_composing_ = true;
        CHECK(prompt_pixels() == 0);
        w.ime_composing_ = false;
        CHECK(w.greeting_index_ == selected && prompt_pixels() > 10);
        SelectObject(buffer.Get(), previous);
    }

    static void CheckRadicalBounds(HWND hwnd) {
        platform::ScopedWindowDC dc(hwnd);
        platform::UniqueMemDC buffer(CreateCompatibleDC(dc.Get()));
        RECT area{0, 0, 640, 320};
        platform::UniqueGdi<HBITMAP> bmp(CreateCompatibleBitmap(dc.Get(), area.right, area.bottom));
        auto previous = SelectObject(buffer.Get(), bmp.Get());
        render::ChatRenderer renderer;
        CHECK(renderer.InitializeFactories());
        auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96, 96);
        platform::ComPtr<ID2D1DCRenderTarget> target;
        CHECK(SUCCEEDED(renderer.d2d_factory_->CreateDCRenderTarget(&props, target.Put())));
        CHECK(SUCCEEDED(target->BindDC(buffer.Get(), &area)));
        renderer.BindTarget(target.Get());
        renderer.brush_text_->SetColor(D2D1::ColorF(D2D1::ColorF::White));
        for (auto latex : {R"(L=\int_0^{2\pi}\sqrt{[x'(t)]^2+[y'(t)]^2}\,dt)",
                           R"(\sqrt[3]{1+\sqrt{\frac{x}{y}}})"}) {
            auto box = renderer.MeasureMathNode(render::ParseLatexMath(latex), 16, true);
            for (int scale : {1, 2}) {
                target->SetDpi(96.f * scale, 96.f * scale);
                // Scroll the same formula into view from different document positions.
                for (float offset : {0.f, 2048.f}) {
                    target->BeginDraw();
                    target->Clear(D2D1::ColorF(D2D1::ColorF::Black));
                    target->SetTransform(D2D1::Matrix3x2F::Translation(0, -offset));
                    renderer.DrawMathBox(*box, 12, 64 + offset);
                    CHECK(SUCCEEDED(target->EndDraw()));
                    bool ink = false;
                    for (int x = 0; x < area.right; ++x) {
                        ink |= GetPixel(buffer.Get(), x, 64 * scale) != RGB(0,0,0);
                        CHECK(GetPixel(buffer.Get(), x, 128 * scale) == RGB(0,0,0));
                    }
                    CHECK(ink);
                }
            }
        }
        SelectObject(buffer.Get(), previous);
    }

    static void CheckWakePlacement() {
        struct MonitorCase { RECT work; UINT dpi; };
        // Taskbar reservations on the bottom, left, and top, plus a small work area.
        const MonitorCase cases[] = {
            {{0,0,2560,1496},192},
            {{-1880,-240,0,840},144},
            {{2560,-1020,3640,840},120},
            {{20,10,420,300},192}
        };
        for (const auto& [work, dpi] : cases) {
            RECT compact = platform::WakeWindowBounds(work, dpi, 680, MainWindow::compact_height_);
            CHECK(compact.left >= work.left && compact.right <= work.right);
            CHECK(compact.top >= work.top && compact.bottom <= work.bottom);
            CHECK(std::abs(compact.left + compact.right - work.left - work.right) <= 1);
            CHECK(compact.top + compact.bottom >= work.top + work.bottom);
            RECT expanded = platform::WakeWindowBounds(work, dpi, 680, 480);
            CHECK(expanded.top >= work.top && expanded.bottom <= work.bottom);
            CHECK(expanded.bottom <= compact.bottom);
            if (work.right - work.left >= MulDiv(710,dpi,96))
                CHECK(compact.right - compact.left == MulDiv(680,dpi,96));
        }
        auto reference = platform::WakeWindowBounds(cases[0].work, cases[0].dpi, 680, MainWindow::compact_height_);
        CHECK(reference.left == 600 && reference.top == 1143 && reference.bottom == 1391);
    }

    static void Run() {
        CheckStreamingBlockLayout();
        CheckWakePlacement();
        storage::Database db;
        CHECK(db.Open(":memory:"));
        MainWindow w(db);
        HINSTANCE inst = GetModuleHandleW(nullptr);
        w.hinst_ = inst;
        WNDCLASSW main{}, chat{};
        main.hInstance = chat.hInstance = inst;
        main.lpfnWndProc = MainWindow::StaticWndProc;
        main.lpszClassName = L"FlashAskTest";
        chat.lpfnWndProc = MainWindow::ChatViewportProc;
        chat.lpszClassName = L"FlashAskChatViewport";
        CHECK(RegisterClassW(&main) && RegisterClassW(&chat));
        CHECK(CreateWindowW(main.lpszClassName, L"", WS_POPUP | WS_THICKFRAME | WS_CLIPCHILDREN,
                            0, 0, 680, 480, nullptr, nullptr, inst, &w));
        w.CreateChildControls(inst);
        CheckRadicalBounds(w.hwnd_);
        w.settings_.dark_theme = false;
        w.key_configured_ = true;
        w.ApplyTheme();
        w.capture_bridge_->hwnd = w.hwnd_;
        CHECK(FindResourceW(inst,MAKEINTRESOURCEW(101),RT_GROUP_ICON));
        CHECK(LoadImageW(inst,MAKEINTRESOURCEW(101),IMAGE_ICON,16,16,LR_SHARED));
        int dpi = platform::GetWindowDpiSafe(w.hwnd_);
        auto resize = [&](int width) {
            SetWindowPos(w.hwnd_, nullptr, 0, 0, MulDiv(width,dpi,96), MulDiv(480,dpi,96), SWP_NOACTIVATE);
            w.FitWindow();
            w.LayoutControls();
            for (const auto& b : w.buttons_) {
                CHECK(b.rect.left >= 0 && b.rect.right <= width+1);
                CHECK(w.HitTestButton((b.rect.left+b.rect.right)/2,(b.rect.top+b.rect.bottom)/2) == b.id);
            }
        };
        resize(680);
        BOOL frame_rendered = TRUE;
        if (SUCCEEDED(DwmGetWindowAttribute(w.hwnd_, DWMWA_NCRENDERING_ENABLED, &frame_rendered, sizeof(frame_rendered))))
            CHECK(!frame_rendered);
        RECT outer{}, client{};
        CHECK(GetWindowRect(w.hwnd_, &outer) && GetClientRect(w.hwnd_, &client));
        CHECK(client.right == outer.right - outer.left && client.bottom == outer.bottom - outer.top);
        CHECK(GetWindowTextLengthW(w.hwnd_) == 0);
        auto monitor = MonitorFromWindow(w.hwnd_, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{sizeof(info)};
        CHECK(GetMonitorInfoW(monitor, &info));
        platform::PlaceWakeWindow(w.hwnd_, monitor, 680, MainWindow::compact_height_);
        CHECK(GetWindowRect(w.hwnd_, &outer));
        RECT expected = platform::WakeWindowBounds(info.rcWork, dpi, 680, MainWindow::compact_height_);
        CHECK(EqualRect(&outer, &expected));
        auto hit_window = [&](int x, int y) {
            return SendMessageW(w.hwnd_, WM_NCHITTEST, 0,
                                MAKELPARAM(outer.left + MulDiv(x,dpi,96), outer.top + MulDiv(y,dpi,96)));
        };
        CHECK(hit_window(80,7) == HTCAPTION && hit_window(2,80) == HTLEFT);
        CHECK(hit_window(660,21) == HTCAPTION);
        CHECK(hit_window(340,15) == HTCAPTION && hit_window(340,30) == HTCLIENT);
        RECT input{};
        CHECK(GetWindowRect(w.hwnd_input_, &input));
        CHECK(input.top == outer.top + MulDiv(26,dpi,96));
        CHECK(w.HitTestButton(660,21) == ChromeBtnId::None);
        CHECK(w.HitTestButton(648,98) == ChromeBtnId::Send);
        CHECK(w.HitTestButton(554,98) == ChromeBtnId::History);
        CHECK(w.HitTestButton(584,98) == ChromeBtnId::Settings);
        CHECK(w.HitTestButton(614,98) == ChromeBtnId::Hide);
        CheckGreeting(w);
        w.greeting_index_ = 0; // Reproducible previews.
        SendMessageW(w.hwnd_, WM_NCACTIVATE, FALSE, 0);
        SendMessageW(w.hwnd_, WM_NCPAINT, 1, 0);
        w.settings_.auto_capture_enabled = false;
        w.settings_.thinking_enabled = true;
        w.UpdateButtonStates();
        Snapshot(w,"wake-light.png");
        w.settings_.dark_theme = true;
        w.ApplyTheme();
        Snapshot(w,"wake-dark.png");
        w.settings_.dark_theme = false;
        w.settings_.auto_capture_enabled = true;
        w.ApplyTheme();
        SetWindowTextW(w.hwnd_input_, L"为什么报错？");
        w.capture_state_.SetReadyImage({"image/png","AAAA",1920,1080,3});
        ImageAttachment example;
        // Synthetic code editor thumbnail, never sampled from a screen.
        {
            platform::ScopedWindowDC dc(w.hwnd_);
            platform::UniqueMemDC mem(CreateCompatibleDC(dc.Get()));
            HBITMAP thumb = CreateCompatibleBitmap(dc.Get(), 440, 240);
            CHECK(thumb);
            auto old = SelectObject(mem.Get(), thumb);
            auto fill = [&](RECT r, COLORREF rgb) {
                SetDCBrushColor(mem.Get(), rgb);
                FillRect(mem.Get(), &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            };
            fill({0,0,440,240}, RGB(30,30,30));
            fill({0,0,440,30}, RGB(44,44,44));
            fill({0,30,40,240}, RGB(37,37,37));
            fill({40,143,440,169}, RGB(58,43,40));
            platform::UniqueGdi<HFONT> font(CreateFontW(-20,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,
                DEFAULT_CHARSET,0,0,ANTIALIASED_QUALITY,FIXED_PITCH,L"Consolas"));
            auto previous = SelectObject(mem.Get(), font.Get());
            SetBkMode(mem.Get(), TRANSPARENT);
            auto line = [&](int x, int y, COLORREF color, const wchar_t* text) {
                SetTextColor(mem.Get(), color);
                TextOutW(mem.Get(), x, y, text, lstrlenW(text));
            };
            line(18, 3, RGB(229,229,229), L"main.c");
            for (int i=1; i<=7; ++i)
                line(15, 40 + (i-1)*26, RGB(150,150,150), std::to_wstring(i).c_str());
            line(54, 40, RGB(222,180,144), L"#include <stdio.h>");
            line(54, 92, RGB(191,213,172), L"int main(void) {");
            line(54, 118, RGB(222,222,222), L"    int x = 42;");
            line(54, 144, RGB(255,181,155), L"    printf(\"%d\", x)");
            line(54, 170, RGB(191,213,172), L"    return 0;");
            line(54, 196, RGB(222,222,222), L"}");
            SelectObject(mem.Get(), previous);
            SelectObject(mem.Get(),old);
            auto encoded = capture::ScreenCapture::EncodeHBitmap(thumb);
            CHECK(encoded);
            example = *encoded;
            w.SetThumbnailBitmap(thumb);
        }
        resize(680);
        CHECK(w.compact_ && w.attachment_slots_.size() == 1);
        // Removing and restoring an attachment grows upward from the same bottom.
        RECT with_attachment{}, without_attachment{};
        CHECK(GetWindowRect(w.hwnd_, &with_attachment));
        auto ready = *w.capture_state_.FirstReadyImage();
        w.capture_state_.CancelAutoCapture();
        w.FitWindow();
        CHECK(GetWindowRect(w.hwnd_, &without_attachment));
        CHECK(without_attachment.bottom == with_attachment.bottom);
        CHECK(without_attachment.top - with_attachment.top == MulDiv(42,dpi,96));
        w.capture_state_.SetReadyImage(ready);
        w.FitWindow();
        w.LayoutControls();
        Snapshot(w,"composer.png");

        auto toggle_capture = [&] {
            for (const auto& b : w.buttons_) {
                if (b.id != ChromeBtnId::CaptureToggle) continue;
                const auto pt = MAKELPARAM(MulDiv(static_cast<int>(b.rect.left + 28), dpi, 96),
                                          MulDiv(static_cast<int>(b.rect.top + 16), dpi, 96));
                SendMessageW(w.hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, pt);
                SendMessageW(w.hwnd_, WM_LBUTTONUP, 0, pt);
                return;
            }
            CHECK(false);
        };
        // Toggle in place without capturing the desktop or making the test HWND visible.
        w.visible_ = true;
        auto stable_frame = [&] {
            RECT rect{};
            CHECK(GetWindowRect(w.hwnd_, &rect) && EqualRect(&rect, &with_attachment));
            CHECK(!IsWindowVisible(w.hwnd_));
        };
        toggle_capture();
        stable_frame();
        CHECK(!db.LoadSettings().auto_capture_enabled && w.attachment_slots_.empty());
        CHECK(!w.capture_state_.HasAutoCapture() && !w.thumb_bitmap_);
        CHECK(GetWindowTextLengthW(w.hwnd_input_) > 0);
        auto generation = w.capture_state_.Generation();
        toggle_capture();
        stable_frame();
        CHECK(db.LoadSettings().auto_capture_enabled && w.attachment_slots_.empty());
        CHECK(w.capture_state_.Generation() == generation && !w.capture_bridge_->worker_running);

        auto pending_generation = w.capture_state_.BeginAsyncCapture(800,600);
        CHECK(w.capture_state_.RequestSendWaitIfEncoding());
        w.UpdateAttachmentBar();
        toggle_capture();
        stable_frame();
        CHECK(!w.capture_state_.IsSendWaiting() && !w.capture_state_.HasAutoCapture());
        CHECK(!w.capture_state_.CompleteAsyncCapture(pending_generation, ready));
        CHECK(!w.capture_state_.HasAnyAttachment());
        toggle_capture();
        stable_frame();
        w.capture_state_.SetReadyImage(ready);
        w.UpdateAttachmentBar();
        w.visible_ = false;
        w.settings_.dark_theme = true;
        w.ApplyTheme();
        Snapshot(w,"composer-dark.png");
        for (int i=0; i<5; ++i)
            CHECK(w.capture_state_.AddReadyImage({"image/png","AAAA",20,10,3}));
        w.settings_.dark_theme = true;
        w.ApplyTheme();
        resize(480);
        Snapshot(w,"narrow.png");
        w.HandleButtonClick(ChromeBtnId::Remove2);
        CHECK(w.capture_state_.ImageCount() == 5 && w.capture_state_.HasAutoCapture());
        w.HandleButtonClick(ChromeBtnId::CaptureToggle);
        CHECK(w.capture_state_.ImageCount() == 4 && !w.capture_state_.HasAutoCapture());
        w.ClearPendingImage();
        resize(680);
        Snapshot(w,"dark.png");
        auto gen = w.capture_state_.BeginAsyncCapture(800,600);
        CHECK(w.capture_state_.RequestSendWaitIfEncoding());
        SetWindowTextW(w.hwnd_input_, L"修改后的草稿");
        CHECK(!w.capture_state_.IsSendWaiting());
        w.capture_state_.CompleteAsyncCapture(gen, ImageAttachment{"image/png","AAAA",800,600,3});
        w.StartNewConversation();
        CHECK(w.capture_state_.HasAutoCapture());
        CHECK(GetWindowTextLengthW(w.hwnd_input_) > 0);
        w.stream_running_ = true;
        SendMessageW(w.hwnd_input_, WM_KEYDOWN, VK_RETURN, 0);
        CHECK(w.stream_running_);
        w.stream_running_ = false;
        auto id = db.CreateConversation("为什么报错？");
        Message m;
        m.conversation_id = id;
        m.content = "为什么报错？";
        CHECK(db.InsertMessage(m));
        m.role = MessageRole::Assistant;
        m.content = "普通文字 [链接](https://example.com) 后面的文字";
        CHECK(db.InsertMessage(m));
        w.SetHistoryOpen(true);
        CHECK(!w.compact_ && w.active_conv_id_ == 0);
        CHECK(w.HitTestButton(630, 22) == ChromeBtnId::None);
        CHECK(w.HitTestButton(592, 446) == ChromeBtnId::History);
        CHECK(GetWindowRect(w.hwnd_, &outer));
        CHECK(hit_window(340,16) == HTCAPTION && hit_window(340,2) == HTTOP);
        RECT history{}, window{};
        CHECK(GetWindowRect(w.hwnd_sidebar_list_, &history));
        CHECK(GetWindowRect(w.hwnd_, &window));
        CHECK(history.bottom < window.top + MulDiv(432,dpi,96));
        Snapshot(w,"history.png");
        w.settings_.dark_theme = false;
        w.ApplyTheme();
        Snapshot(w,"history-light.png");
        w.settings_.dark_theme = true;
        w.ApplyTheme();
        SetWindowTextW(w.hwnd_sidebar_search_, L"no matching conversation");
        w.RefreshHistoryList();
        CHECK(w.history_items_.empty());
        CHECK(!(GetWindowLongW(w.hwnd_sidebar_list_, GWL_STYLE) & WS_VISIBLE));
        SetWindowTextW(w.hwnd_sidebar_search_, L"");
        w.RefreshHistoryList();
        CHECK(w.history_items_.size() == 1);
        CHECK(GetWindowLongW(w.hwnd_sidebar_list_, GWL_STYLE) & WS_VISIBLE);
        RECT item{}, list{};
        CHECK(SendMessageW(w.hwnd_sidebar_list_, LB_GETITEMRECT, 0, reinterpret_cast<LPARAM>(&item)) != LB_ERR);
        CHECK(GetClientRect(w.hwnd_sidebar_list_, &list));
        auto click_history = [&](int down_y, int up_y) {
            SendMessageW(w.hwnd_sidebar_list_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(item.left + 8, down_y));
            SendMessageW(w.hwnd_sidebar_list_, WM_LBUTTONUP, 0, MAKELPARAM(item.left + 8, up_y));
        };
        CHECK(list.bottom > item.bottom + 2);
        click_history(item.bottom + 2, item.bottom + 2);
        CHECK(w.sidebar_open_ && w.active_conv_id_ == 0);
        click_history(item.top + 2, item.bottom + 2);
        CHECK(w.sidebar_open_ && w.active_conv_id_ == 0);
        CHECK(SendMessageW(w.hwnd_sidebar_list_, LB_SETCURSEL, 0, 0) == 0);
        click_history(item.top + 2, item.top + 2);
        CHECK(!w.sidebar_open_ && w.active_conv_id_ == id && w.messages_.size() == 2);
        w.SetHistoryOpen(true);
        MSG enter{};
        enter.hwnd = w.hwnd_sidebar_list_;
        enter.message = WM_KEYDOWN;
        enter.wParam = VK_RETURN;
        CHECK(w.HandleShortcut(enter) && !w.sidebar_open_ && w.active_conv_id_ == id);

        w.settings_.auto_capture_enabled = true;
        w.capture_state_.SetReadyImage(example);
        w.UpdateAttachmentBar();
        RECT chat_before{}, chat_after{};
        CHECK(GetWindowRect(w.hwnd_chat_, &chat_before));
        toggle_capture();
        CHECK(GetWindowRect(w.hwnd_chat_, &chat_after) && EqualRect(&chat_before, &chat_after));
        CHECK(w.attachment_slots_.empty());
        w.ClearPendingImage();
        float scroll = 0, height = 0;
        auto draw = [&] {
            CHECK(w.renderer_.Render(w.hwnd_chat_, w.messages_, false, scroll, height));
            CHECK(w.renderer_.RenderTarget() && height > 0);
        };
        draw();
        CHECK(GetWindowRect(w.hwnd_, &outer));
        CHECK(hit_window(340,15) == HTCAPTION && hit_window(60,24) == HTCAPTION);
        CHECK(hit_window(340,2) == HTTOP && hit_window(340,478) == HTBOTTOM);
        CHECK(hit_window(340,32) == HTCLIENT);
        // Exercise the synchronous paint path without showing a test window
        // on the user's desktop or activating it.
        BOOL cloak = TRUE;
        const bool cloaked = SUCCEEDED(DwmSetWindowAttribute(w.hwnd_, 13, &cloak, sizeof(cloak)));
        if (cloaked) ShowWindow(w.hwnd_, SW_SHOWNOACTIVATE);
        for (int edge : {WMSZ_TOP,WMSZ_BOTTOM}) {
            RECT proposed = outer;
            CHECK(SendMessageW(w.hwnd_, WM_SIZING, edge, reinterpret_cast<LPARAM>(&proposed)));
            CHECK(w.size_drag_);
            for (int delta : {16, 44, -12, 0}) {
                int dy = MulDiv(delta,dpi,96);
                SetWindowPos(w.hwnd_, nullptr, outer.left, outer.top + (edge == WMSZ_TOP ? dy : 0),
                    outer.right-outer.left, outer.bottom-outer.top + (edge == WMSZ_TOP ? -dy : dy),
                    SWP_NOACTIVATE | SWP_NOZORDER);
                RECT frame{}, editor{}, viewport{};
                CHECK(GetWindowRect(w.hwnd_, &frame) && GetWindowRect(w.hwnd_input_, &editor));
                CHECK(GetWindowRect(w.hwnd_chat_, &viewport));
                CHECK(viewport.bottom < editor.top && editor.bottom < frame.bottom);
                CHECK((edge == WMSZ_TOP ? frame.bottom == outer.bottom : frame.top == outer.top));
                CHECK(w.shape_size_.cx == 0);
                if (cloaked) {
                    CHECK(!GetUpdateRect(w.hwnd_, nullptr, FALSE));
                    CHECK(!GetUpdateRect(w.hwnd_chat_, nullptr, FALSE));
                    CHECK(!GetUpdateRect(w.hwnd_input_, nullptr, FALSE));
                }
                draw();
            }
            SendMessageW(w.hwnd_, WM_EXITSIZEMOVE, 0, 0);
            CHECK(!w.size_drag_ && w.shape_size_.cy == outer.bottom - outer.top);
        }
        if (cloaked) {
            ShowWindow(w.hwnd_, SW_HIDE);
            cloak = FALSE;
            DwmSetWindowAttribute(w.hwnd_, 13, &cloak, sizeof(cloak));
        }
        bool link = false;
        for (int y=0; y<150; ++y) {
            CHECK(w.renderer_.HitTest(22,static_cast<float>(y),0).action != render::HitActionType::OpenUrl);
            for (int x=55; x<175; x+=4)
                link |= w.renderer_.HitTest(static_cast<float>(x),static_cast<float>(y),0).action == render::HitActionType::OpenUrl;
        }
        CHECK(link);
        // User attachments are independent of the text and remain individually clickable.
        using Action = render::HitActionType;
        w.ClearPendingImage();
        SetWindowTextW(w.hwnd_input_, L"");
        w.settings_.thinking_enabled = true;
        w.settings_.auto_capture_enabled = true;
        w.messages_[0].images = {example};
        w.messages_[1].content = "第 5 行末尾少了一个分号。补上分号后再编译。";
        w.messages_[1].reasoning_content = "检查报错行的上一条语句。";
        resize(680);
        draw();
        auto hit = w.renderer_.HitTest(620, 45, 0);
        CHECK(hit.action == Action::OpenImage && hit.image_index == 0);
        CHECK(w.renderer_.HitTest(620, 25, 20).action == Action::OpenImage);
        CHECK(w.renderer_.HitTest(hit.rect.left - 3, 45, 0).action == Action::None);
        CHECK(!w.renderer_.IsPointOverText(620, 45, 0));
        float text_y = hit.rect.bottom + 27;
        CHECK(w.renderer_.IsPointOverText(610, text_y, 0));
        CHECK(w.renderer_.BeginSelection(540, text_y, 0));
        w.renderer_.UpdateSelection(660, text_y, 0);
        CHECK(w.renderer_.GetSelectedTextUtf8() == w.messages_[0].content);
        w.renderer_.ClearSelection();
        float toggle_y = 0;
        for (float y = text_y; y < text_y + 100; ++y) {
            if (w.renderer_.HitTest(30, y, 0).action == Action::ToggleThinking) {
                toggle_y = y + 10;
                break;
            }
        }
        CHECK(toggle_y > text_y && w.renderer_.HitTest(130, toggle_y, 0).action == Action::None);
        Snapshot(w, "chat-dark.png");
        {
            auto saved = w.messages_;
            w.messages_[0].images.clear();
            w.messages_[0].content = "摆线的一拱有多长？";
            w.messages_[1].reasoning_content.clear();
            w.messages_[1].content = R"(参数方程的弧长公式为

$$L=\int_0^{2\pi}\sqrt{[x'(t)]^2+[y'(t)]^2}\,dt$$

求导后代入，得到

$$L=\int_0^{2\pi}\sqrt{2-2\cos t}\,dt=8$$)";
            Snapshot(w, "radicals.png");
            w.messages_ = std::move(saved);
        }
        auto toggle = [&] {
            auto pt = MAKELPARAM(MulDiv(30, dpi, 96), MulDiv(static_cast<int>(toggle_y), dpi, 96));
            SendMessageW(w.hwnd_chat_, WM_LBUTTONDOWN, MK_LBUTTON, pt);
            SendMessageW(w.hwnd_chat_, WM_LBUTTONUP, 0, pt);
            draw();
        };
        toggle();
        CHECK(w.messages_[1].thinking_expanded);
        w.settings_.dark_theme = false;
        w.ApplyTheme();
        Snapshot(w, "chat.png");
        toggle();
        CHECK(!w.messages_[1].thinking_expanded);
        w.messages_[0].images.assign(6, example);
        resize(480);
        draw();
        Snapshot(w, "multi.png");
        float left = 0;
        for (size_t i=0; i<6; ++i) {
            auto tile = w.renderer_.HitTest(left + 32, 42, 0);
            CHECK(tile.action == Action::OpenImage && tile.image_index == i);
            CHECK(tile.rect.left > left && tile.rect.right <= 480);
            left = tile.rect.right;
        }
        w.messages_[0].content.clear();
        draw();
        CHECK(w.renderer_.HitTest(32, 42, 0).action == Action::OpenImage);
        CHECK(w.renderer_.HitTest(30, 117, 0).action == Action::ToggleThinking);
        CHECK(!w.renderer_.IsPointOverText(420, 110, 0));
        auto original = w.messages_;
        Message photo = original.front();
        photo.images.resize(1);
        // A persisted image loads once across resizes, and reloads after the
        // device cache is dropped. The message itself never retains the bytes.
        int reads = 0;
        photo.images.front().base64_data.clear();
        photo.load_images = [&] {
            ++reads;
            return std::vector<ImageAttachment>{example};
        };
        w.messages_ = {photo};
        w.renderer_.InvalidateLayout();
        draw();
        resize(540);
        draw();
        CHECK(reads == 1 && w.renderer_.cache_.front().thumbnails.front().brush);
        w.renderer_.ReleaseDeviceResources();
        CHECK(!w.renderer_.fmt_body_ && w.renderer_.math_fmt_cache_.empty());
        resize(480);
        draw();
        CHECK(reads == 2 && w.messages_[0].images.front().base64_data.empty());
        w.messages_.assign(24, photo);
        draw();
        CHECK(w.renderer_.cache_.front().thumbnails.front().brush);
        scroll = height;
        draw();
        CHECK(!w.renderer_.cache_.front().thumbnails.front().brush);
        CHECK(w.renderer_.cache_.back().thumbnails.front().brush);
        scroll = 0;
        draw();
        CHECK(w.renderer_.cache_.front().thumbnails.front().brush);
        w.messages_ = std::move(original);
        w.renderer_.InvalidateLayout();
        w.messages_[0].content = "为什么报错？";
        w.messages_[0].images.clear();
        resize(680);
        draw();
        CHECK(w.renderer_.IsPointOverText(610, 32, 0));
        CHECK(w.renderer_.HitTest(620, 45, 0).action == Action::None);
        auto& bridge = *w.stream_bridge_;
        w.streaming_conv_id_ = id;
        w.streaming_msg_idx_ = 1;
        w.stream_running_ = true;
        w.active_stream_gen_ = bridge.active_gen = 33;
        w.messages_.back().status = MessageStatus::Streaming;
        bridge.pending_content = "后台片段";
        bridge.dirty = true;
        w.HandleMessage(MainWindow::kMsgStreamTick, 0, 0);
        CHECK(!bridge.dirty && w.messages_.back().content.ends_with("后台片段"));
        bridge.has_finished = true;
        bridge.finished_gen = 32;
        w.HandleMessage(MainWindow::kMsgStreamFinished, 0, 0);
        CHECK(w.stream_running_);
        bridge.finished_gen = 33;
        bridge.pending_error = "连接中断";
        w.HandleMessage(MainWindow::kMsgStreamFinished, 0, 0);
        CHECK(!w.stream_running_ && w.messages_.back().status == MessageStatus::Error);
        CHECK(db.GetRecentMessages(id,1).back().status == MessageStatus::Error);
        w.messages_.back().status = MessageStatus::Error;
        w.messages_.back().error_message = "连接中断";
        draw();
        w.StartNewConversation(false);
        CHECK(!w.renderer_.RenderTarget());
        CHECK(w.compact_ && !w.capture_state_.HasAnyAttachment() && !GetWindowTextLengthW(w.hwnd_input_));
        // Keep just the newest replacement even when the UI outpaces compression.
        platform::ScopedWindowDC dc(nullptr);
        for (int i=0;i<100;++i) {
            int width = 128+i;
            auto frame = CreateCompatibleBitmap(dc.Get(),width,72);
            CHECK(frame);
            w.BeginAsyncEncodeCapture(capture::RawScreenBitmap(frame,width,72));
        }
        auto deadline = GetTickCount64() + 10000;
        while (GetTickCount64() < deadline) {
            MSG msg{};
            while (PeekMessageW(&msg,w.hwnd_,MainWindow::kMsgCaptureEncoded,
                                MainWindow::kMsgCaptureEncoded,PM_REMOVE))
                DispatchMessageW(&msg);
            {
                std::lock_guard lock(w.capture_bridge_->mutex);
                if (!w.capture_bridge_->worker_running && !w.capture_state_.IsEncoding()) break;
            }
            Sleep(1);
        }
        CHECK(!w.capture_state_.IsEncoding() && w.capture_state_.ImageCount()==1);
        CHECK(w.capture_state_.FirstReadyImage()->width==227);
        DestroyWindow(w.hwnd_);
    }
};
}

int main(int argc, char** argv) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    InitCommonControls();
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--bench-stream-layout") {
            flashask::ui::WindowTest::BenchmarkStreamingLayout();
        } else {
            flashask::ui::WindowTest::Run();
            std::cout << "Windows UI checks passed\n";
        }
    } catch (const std::exception& e) {
        std::cerr << "Windows UI test failed: " << e.what() << '\n';
        return 1;
    }
    CoUninitialize();
}
