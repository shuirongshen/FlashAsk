#include "render/d2d_renderer.h"
#include "capture/screen_capture.h"
#include <wincodec.h>

#ifdef _WIN32

#include "platform/utf8.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>

namespace flashask::render {

namespace {

constexpr float kThinkingWidth = 76.0f;

D2D1_RECT_F AtMessageTop(D2D1_RECT_F rect, float top) {
    rect.top += top;
    rect.bottom += top;
    return rect;
}

size_t HashString(const std::string& s) {
    return std::hash<std::string>{}(s);
}

// Lightweight COM inline object that embeds a 2D MeasuredMathBox seamlessly inside
// DirectWrite text paragraphs and list items (e.g. "则 v = \frac{1}{2}e^{2x}").
class MathInlineObject final : public IDWriteInlineObject {
public:
    MathInlineObject(ChatRenderer* renderer, std::unique_ptr<MeasuredMathBox> box)
        : renderer_(renderer), box_(std::move(box)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IDWriteInlineObject)) {
            *ppv = static_cast<IDWriteInlineObject*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(ref_count_.fetch_add(1, std::memory_order_relaxed) + 1);
    }

    ULONG STDMETHODCALLTYPE Release() override {
        ULONG prev = static_cast<ULONG>(ref_count_.fetch_sub(1, std::memory_order_acq_rel));
        if (prev == 1) {
            delete this;
            return 0;
        }
        return prev - 1;
    }

    HRESULT STDMETHODCALLTYPE Draw(void* /*clientDrawingContext*/,
                                   IDWriteTextRenderer* /*renderer*/,
                                   FLOAT originX,
                                   FLOAT originY,
                                   BOOL /*isSideways*/,
                                   BOOL /*isRightToLeft*/,
                                   IUnknown* /*clientDrawingEffect*/) override {
        if (renderer_ && box_ && renderer_->RenderTarget()) {
            renderer_->DrawMathBox(*box_, originX + 2.0f, originY + box_->ascent);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetMetrics(DWRITE_INLINE_OBJECT_METRICS* metrics) override {
        if (!metrics || !box_) return E_POINTER;
        metrics->width = box_->width + 4.0f;
        metrics->height = std::max(14.0f, box_->ascent + box_->descent);
        metrics->baseline = box_->ascent;
        metrics->supportsSideways = FALSE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetOverhangMetrics(DWRITE_OVERHANG_METRICS* overhangs) override {
        if (!overhangs) return E_POINTER;
        overhangs->left = 0.0f;
        overhangs->top = 1.0f;
        overhangs->right = 0.0f;
        overhangs->bottom = 1.0f;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetBreakConditions(DWRITE_BREAK_CONDITION* before,
                                                 DWRITE_BREAK_CONDITION* after) override {
        if (before) *before = DWRITE_BREAK_CONDITION_NEUTRAL;
        if (after) *after = DWRITE_BREAK_CONDITION_NEUTRAL;
        return S_OK;
    }

private:
    std::atomic<long> ref_count_{1};
    ChatRenderer* renderer_ = nullptr;
    std::unique_ptr<MeasuredMathBox> box_;
};

float DelimiterWidth(const std::string& d, float height) {
    if (d.empty() || d == ".") return 0.0f;
    if (d == "||") return 8.0f;
    if (d == "|") return 5.0f;
    if (d == "{" || d == "}") return std::clamp(height * 0.24f, 7.5f, 13.0f);
    return std::clamp(height * 0.20f, 6.0f, 11.0f);
}

}  // namespace

ChatRenderer::~ChatRenderer() {
    ReleaseDeviceResources();
}

bool ChatRenderer::InitializeFactories() {
    if (!d2d_factory_) {
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d_factory_.Put()))) {
            return false;
        }
    }
    if (!dwrite_factory_) {
        if (FAILED(DWriteCreateFactory(
                DWRITE_FACTORY_TYPE_SHARED,
                __uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown**>(dwrite_factory_.Put())))) {
            return false;
        }
    }

    auto make_fmt = [&](const wchar_t* family, float size, DWRITE_FONT_WEIGHT weight,
                        platform::ComPtr<IDWriteTextFormat>& out) {
        if (out) return;
        dwrite_factory_->CreateTextFormat(
            family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            size, L"zh-cn", out.Put());
        if (out) {
            out->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        }
    };

    make_fmt(L"Microsoft YaHei UI", 14.0f, DWRITE_FONT_WEIGHT_NORMAL, fmt_body_);
    make_fmt(L"Microsoft YaHei UI", 12.0f, DWRITE_FONT_WEIGHT_NORMAL, fmt_small_);
    make_fmt(L"Consolas", 13.0f, DWRITE_FONT_WEIGHT_NORMAL, fmt_code_);
    make_fmt(L"Microsoft YaHei UI", 17.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, fmt_heading1_);
    make_fmt(L"Microsoft YaHei UI", 15.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, fmt_heading2_);
    make_fmt(L"Cambria Math", 15.0f, DWRITE_FONT_WEIGHT_NORMAL, fmt_math_);
    return static_cast<bool>(fmt_body_);
}

void ChatRenderer::ReleaseDeviceResources() {
    fmt_body_.Reset();
    fmt_small_.Reset();
    fmt_code_.Reset();
    fmt_heading1_.Reset();
    fmt_heading2_.Reset();
    fmt_math_.Reset();
    math_fmt_cache_.clear();
    brush_text_.Reset();
    brush_secondary_.Reset();
    brush_thinking_text_.Reset();
    brush_accent_.Reset();
    brush_user_bg_.Reset();
    brush_code_bg_.Reset();
    brush_thinking_bg_.Reset();
    brush_border_.Reset();
    brush_chip_bg_.Reset();
    brush_chip_text_.Reset();
    brush_danger_.Reset();
    brush_selection_.Reset();
    rt_ = nullptr;
    window_target_.Reset();
    InvalidateLayout();
}

void ChatRenderer::InvalidateLayout() {
    cache_.clear();
    hit_targets_.clear();
    ClearSelection();
}

void ChatRenderer::SetTheme(const ui::ThemePalette& palette) {
    palette_ = palette;
    if (rt_) {
        brush_text_->SetColor(ui::ToD2DColor(palette_.text_primary));
        brush_secondary_->SetColor(ui::ToD2DColor(palette_.text_secondary));
        brush_thinking_text_->SetColor(ui::ToD2DColor(palette_.text_thinking));
        brush_accent_->SetColor(ui::ToD2DColor(palette_.accent));
        brush_user_bg_->SetColor(ui::ToD2DColor(palette_.bg_user_bubble));
        brush_code_bg_->SetColor(ui::ToD2DColor(palette_.bg_code));
        brush_thinking_bg_->SetColor(ui::ToD2DColor(palette_.bg_thinking));
        brush_border_->SetColor(ui::ToD2DColor(palette_.border));
        brush_chip_bg_->SetColor(ui::ToD2DColor(palette_.chip_bg));
        brush_chip_text_->SetColor(ui::ToD2DColor(palette_.chip_text));
        brush_danger_->SetColor(ui::ToD2DColor(palette_.danger));
        if (brush_selection_) {
            D2D1_COLOR_F sc = ui::ToD2DColor(palette_.accent);
            sc.a = 0.34f;
            brush_selection_->SetColor(sc);
        }
    }
}

bool ChatRenderer::EnsureDeviceResources(HWND hwnd) {
    if (rt_) return true;
    if (!InitializeFactories()) return false;

    RECT rc{};
    GetClientRect(hwnd, &rc);
    D2D1_SIZE_U sz = D2D1::SizeU(
        static_cast<UINT32>(std::max<LONG>(1, rc.right - rc.left)),
        static_cast<UINT32>(std::max<LONG>(1, rc.bottom - rc.top)));

    D2D1_RENDER_TARGET_PROPERTIES rt_props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE);
    rt_props.dpiX = 96.0f * dpi_scale_;
    rt_props.dpiY = 96.0f * dpi_scale_;

    HRESULT hr = d2d_factory_->CreateHwndRenderTarget(
        rt_props,
        D2D1::HwndRenderTargetProperties(hwnd, sz),
        window_target_.Put());
    if (FAILED(hr) || !window_target_) return false;
    BindTarget(window_target_.Get());
    return true;
}

void ChatRenderer::BindTarget(ID2D1RenderTarget* target) {
    rt_ = target;
    rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    rt_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    rt_->CreateSolidColorBrush(ui::ToD2DColor(palette_.text_primary), brush_text_.Put());
    rt_->CreateSolidColorBrush(ui::ToD2DColor(palette_.text_secondary), brush_secondary_.Put());
    rt_->CreateSolidColorBrush(ui::ToD2DColor(palette_.text_thinking), brush_thinking_text_.Put());
    rt_->CreateSolidColorBrush(ui::ToD2DColor(palette_.accent), brush_accent_.Put());
    rt_->CreateSolidColorBrush(ui::ToD2DColor(palette_.bg_user_bubble), brush_user_bg_.Put());
    rt_->CreateSolidColorBrush(ui::ToD2DColor(palette_.bg_code), brush_code_bg_.Put());
    rt_->CreateSolidColorBrush(ui::ToD2DColor(palette_.bg_thinking), brush_thinking_bg_.Put());
    rt_->CreateSolidColorBrush(ui::ToD2DColor(palette_.border), brush_border_.Put());
    rt_->CreateSolidColorBrush(ui::ToD2DColor(palette_.chip_bg), brush_chip_bg_.Put());
    rt_->CreateSolidColorBrush(ui::ToD2DColor(palette_.chip_text), brush_chip_text_.Put());
    rt_->CreateSolidColorBrush(ui::ToD2DColor(palette_.danger), brush_danger_.Put());
    { D2D1_COLOR_F sc = ui::ToD2DColor(palette_.accent); sc.a = 0.34f;
      rt_->CreateSolidColorBrush(sc, brush_selection_.Put()); }
}

void ChatRenderer::Resize(HWND, UINT width_px, UINT height_px, float dpi_scale) {
    dpi_scale_ = dpi_scale > 0.1f ? dpi_scale : 1.0f;
    viewport_w_ = static_cast<float>(width_px) / dpi_scale_;
    viewport_h_ = static_cast<float>(height_px) / dpi_scale_;
    if (window_target_) {
        window_target_->SetDpi(96.0f * dpi_scale_, 96.0f * dpi_scale_);
        const auto current = window_target_->GetPixelSize();
        if ((current.width != width_px || current.height != height_px) &&
            FAILED(window_target_->Resize(D2D1::SizeU(std::max<UINT>(1, width_px), std::max<UINT>(1, height_px)))))
            ReleaseDeviceResources();
    }
}

// ---------------------------------------------------------------------------
// Native 2D Mathematical Typesetting Engine (DirectWrite + Direct2D)
// ---------------------------------------------------------------------------

IDWriteTextFormat* ChatRenderer::GetMathTextFormat(bool is_cjk, DWRITE_FONT_WEIGHT weight,
                                                   DWRITE_FONT_STYLE style, float font_size) {
    if (!dwrite_factory_) return nullptr;
    int fs_tenths = static_cast<int>(std::lround(std::clamp(font_size, 7.0f, 48.0f) * 10.0f));
    uint64_t key = (static_cast<uint64_t>(is_cjk ? 1 : 0) << 40) |
                   (static_cast<uint64_t>(weight) << 24) |
                   (static_cast<uint64_t>(style) << 16) |
                   static_cast<uint64_t>(fs_tenths);
    auto it = math_fmt_cache_.find(key);
    if (it != math_fmt_cache_.end()) {
        return it->second.Get();
    }
    platform::ComPtr<IDWriteTextFormat> fmt;
    const wchar_t* family = is_cjk ? L"Microsoft YaHei UI" : L"Cambria Math";
    if (SUCCEEDED(dwrite_factory_->CreateTextFormat(
            family, nullptr, weight, style, DWRITE_FONT_STRETCH_NORMAL,
            static_cast<float>(fs_tenths) / 10.0f, L"en-us", fmt.Put())) && fmt) {
        fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        IDWriteTextFormat* raw = fmt.Get();
        math_fmt_cache_.emplace(key, std::move(fmt));
        return raw;
    }
    return nullptr;
}

std::unique_ptr<MeasuredMathBox> ChatRenderer::MeasureMathNode(const MathNode& node,
                                                               float font_size,
                                                               bool display_style) {
    auto box = std::make_unique<MeasuredMathBox>();
    box->kind = node.type;
    box->font_size = font_size;

    const float clamped_fs = std::max(8.5f, font_size);

    switch (node.type) {
        case MathNodeType::Text: {
            if (node.style == MathTextStyle::Space) {
                box->width = clamped_fs * node.space_em;
                box->ascent = clamped_fs * 0.72f;
                box->descent = clamped_fs * 0.22f;
                return box;
            }
            if (node.text.empty()) {
                box->width = 0.0f;
                box->ascent = clamped_fs * 0.72f;
                box->descent = clamped_fs * 0.22f;
                return box;
            }

            float run_fs = clamped_fs;
            DWRITE_FONT_STYLE fstyle = DWRITE_FONT_STYLE_NORMAL;
            DWRITE_FONT_WEIGHT fweight = DWRITE_FONT_WEIGHT_NORMAL;
            if (node.style == MathTextStyle::Italic) {
                fstyle = DWRITE_FONT_STYLE_ITALIC;
            } else if (node.style == MathTextStyle::Bold) {
                fweight = DWRITE_FONT_WEIGHT_BOLD;
            } else if (node.style == MathTextStyle::LargeOp) {
                run_fs = clamped_fs * (display_style ? 1.65f : 1.25f);
            }

            std::wstring wt = utf8::ToWide(node.text);
            bool is_cjk = false;
            for (wchar_t ch : wt) {
                if (ch >= 0x4E00 && ch <= 0x9FFF) {
                    is_cjk = true;
                    fstyle = DWRITE_FONT_STYLE_NORMAL;
                    break;
                }
            }

            if (IDWriteTextFormat* fmt = GetMathTextFormat(is_cjk, fweight, fstyle, run_fs)) {
                dwrite_factory_->CreateTextLayout(
                    wt.c_str(), static_cast<UINT32>(wt.size()),
                    fmt, 4000.0f, 1000.0f, box->text_layout.Put());
            }

            float tw = clamped_fs * 0.5f;
            float th = run_fs * 1.15f;
            float base = run_fs * 0.82f;
            if (box->text_layout) {
                DWRITE_TEXT_METRICS tm{};
                box->text_layout->GetMetrics(&tm);
                tw = tm.widthIncludingTrailingWhitespace;
                th = tm.height;

                DWRITE_LINE_METRICS lm{};
                UINT32 lc = 0;
                if (SUCCEEDED(box->text_layout->GetLineMetrics(&lm, 1, &lc)) && lc > 0) {
                    base = lm.baseline;
                }
            }

            float pad_l = 0.0f;
            float pad_r = 0.0f;
            if (node.style == MathTextStyle::Operator) {
                pad_l = clamped_fs * 0.22f;
                pad_r = clamped_fs * 0.22f;
            } else if (node.style == MathTextStyle::LargeOp) {
                pad_l = clamped_fs * 0.10f;
                pad_r = clamped_fs * 0.18f;
            } else if (node.style == MathTextStyle::Italic) {
                pad_r = clamped_fs * 0.06f;  // Italic overhang clearance
            }

            box->text_offset_x = pad_l;
            if (node.style == MathTextStyle::LargeOp) {
                // Center tall operator vertically around math axis (-0.30 * fs)
                float axis = -clamped_fs * 0.30f;
                float half_h = th * 0.5f;
                box->text_offset_y = axis - half_h;
                box->ascent = std::max(clamped_fs * 0.85f, half_h - axis);
                box->descent = std::max(clamped_fs * 0.30f, half_h + axis);
            } else {
                box->text_offset_y = -base;
                box->ascent = std::max(clamped_fs * 0.72f, base);
                box->descent = std::max(clamped_fs * 0.22f, th - base);
            }
            box->width = pad_l + tw + pad_r;
            return box;
        }

        case MathNodeType::Row: {
            float x = 0.0f;
            float max_asc = clamped_fs * 0.72f;
            float max_desc = clamped_fs * 0.22f;
            for (const auto& ch : node.children) {
                auto cb = MeasureMathNode(ch, clamped_fs, display_style);
                max_asc = std::max(max_asc, cb->ascent);
                max_desc = std::max(max_desc, cb->descent);
                float cw = cb->width;
                box->children.push_back({x, 0.0f, std::move(cb)});
                x += cw;
            }
            box->width = x;
            box->ascent = max_asc;
            box->descent = max_desc;
            return box;
        }

        case MathNodeType::Fraction: {
            float child_fs = clamped_fs * (display_style ? 0.86f : 0.74f);
            auto num = node.first ? MeasureMathNode(*node.first, child_fs, false)
                                  : std::make_unique<MeasuredMathBox>();
            auto den = node.second ? MeasureMathNode(*node.second, child_fs, false)
                                   : std::make_unique<MeasuredMathBox>();

            float pad = 4.0f;
            float bar_w = std::max(num->width, den->width) + pad * 2.0f;
            float axis_y = -clamped_fs * 0.30f;
            float gap = display_style ? 3.2f : 2.2f;

            float num_dx = (bar_w - num->width) * 0.5f;
            float num_dy = axis_y - gap - num->descent;
            float den_dx = (bar_w - den->width) * 0.5f;
            float den_dy = axis_y + gap + den->ascent;

            box->frac_bar_y = axis_y;
            box->width = bar_w + 4.0f;
            box->ascent = std::max(clamped_fs * 0.8f, -(num_dy - num->ascent) + 1.0f);
            box->descent = std::max(clamped_fs * 0.3f, (den_dy + den->descent) + 1.0f);

            box->children.push_back({num_dx + 2.0f, num_dy, std::move(num)});
            box->children.push_back({den_dx + 2.0f, den_dy, std::move(den)});
            return box;
        }

        case MathNodeType::Sqrt: {
            auto body = node.second ? MeasureMathNode(*node.second, clamped_fs, display_style)
                                    : std::make_unique<MeasuredMathBox>();
            float rad_w = std::max(9.0f, clamped_fs * 0.62f);
            float index_extra = 0.0f;
            std::unique_ptr<MeasuredMathBox> idx_box;
            if (node.first) {
                idx_box = MeasureMathNode(*node.first, clamped_fs * 0.62f, false);
                index_extra = std::max(0.0f, idx_box->width - rad_w * 0.45f);
            }

            float top_pad = 3.5f;
            box->radical_w = rad_w;
            box->radical_top_y = -(body->ascent + top_pad);
            box->width = index_extra + rad_w + body->width + 4.0f;
            box->ascent = body->ascent + top_pad + 2.0f;
            box->descent = std::max(clamped_fs * 0.25f, body->descent + 1.5f);

            if (idx_box) {
                float idx_dy = box->radical_top_y + (box->ascent + box->descent) * 0.35f;
                box->children.push_back({0.0f, idx_dy, std::move(idx_box)});
            }
            box->children.push_back({index_extra + rad_w + 1.5f, 0.0f, std::move(body)});
            return box;
        }

        case MathNodeType::Script: {
            auto base = node.first ? MeasureMathNode(*node.first, clamped_fs, display_style)
                                   : std::make_unique<MeasuredMathBox>();
            float script_fs = clamped_fs * 0.70f;
            std::unique_ptr<MeasuredMathBox> sub =
                node.second ? MeasureMathNode(*node.second, script_fs, false) : nullptr;
            std::unique_ptr<MeasuredMathBox> sup =
                node.third ? MeasureMathNode(*node.third, script_fs, false) : nullptr;

            if (node.limits_above_below && display_style) {
                float max_w = base->width;
                if (sub) max_w = std::max(max_w, sub->width);
                if (sup) max_w = std::max(max_w, sup->width);

                float base_dx = (max_w - base->width) * 0.5f;
                float total_asc = base->ascent;
                float total_desc = base->descent;

                if (sup) {
                    float sup_dx = (max_w - sup->width) * 0.5f;
                    float sup_dy = -(base->ascent + 2.0f + sup->descent);
                    total_asc = std::max(total_asc, -sup_dy + sup->ascent);
                    box->children.push_back({sup_dx, sup_dy, std::move(sup)});
                }
                if (sub) {
                    float sub_dx = (max_w - sub->width) * 0.5f;
                    float sub_dy = base->descent + 2.0f + sub->ascent;
                    total_desc = std::max(total_desc, sub_dy + sub->descent);
                    box->children.push_back({sub_dx, sub_dy, std::move(sub)});
                }
                box->children.push_back({base_dx, 0.0f, std::move(base)});
                box->width = max_w + 2.0f;
                box->ascent = total_asc;
                box->descent = total_desc;
            } else {
                float sx = base->width;
                float max_script_w = 0.0f;
                float total_asc = base->ascent;
                float total_desc = base->descent;

                if (sup) {
                    float sup_dy = -std::max(clamped_fs * 0.42f, base->ascent * 0.58f);
                    max_script_w = std::max(max_script_w, sup->width);
                    total_asc = std::max(total_asc, -sup_dy + sup->ascent);
                    box->children.push_back({sx, sup_dy, std::move(sup)});
                }
                if (sub) {
                    float sub_dy = std::max(clamped_fs * 0.24f, base->descent + clamped_fs * 0.22f);
                    max_script_w = std::max(max_script_w, sub->width);
                    total_desc = std::max(total_desc, sub_dy + sub->descent);
                    box->children.push_back({sx, sub_dy, std::move(sub)});
                }
                box->children.push_back({0.0f, 0.0f, std::move(base)});
                box->width = sx + max_script_w + 1.5f;
                box->ascent = total_asc;
                box->descent = total_desc;
            }
            return box;
        }

        case MathNodeType::Delimited: {
            auto body = node.first ? MeasureMathNode(*node.first, clamped_fs, display_style)
                                   : std::make_unique<MeasuredMathBox>();
            float total_h = body->ascent + body->descent;
            float lw = DelimiterWidth(node.left_delim, total_h);
            float rw = DelimiterWidth(node.right_delim, total_h);
            box->left_delim = node.left_delim;
            box->right_delim = node.right_delim;
            box->left_delim_w = lw;
            box->right_delim_w = rw;
            box->width = lw + body->width + rw + 2.0f;
            box->ascent = body->ascent + 2.0f;
            box->descent = body->descent + 2.0f;
            box->children.push_back({lw + 1.0f, 0.0f, std::move(body)});
            return box;
        }

        case MathNodeType::Matrix: {
            size_t num_rows = node.rows.size();
            size_t num_cols = 0;
            for (const auto& r : node.rows) num_cols = std::max(num_cols, r.size());
            if (num_rows == 0 || num_cols == 0) {
                box->ascent = clamped_fs * 0.72f;
                box->descent = clamped_fs * 0.22f;
                return box;
            }

            std::vector<std::vector<std::unique_ptr<MeasuredMathBox>>> grid(num_rows);
            std::vector<float> col_w(num_cols, 0.0f);
            std::vector<float> row_asc(num_rows, clamped_fs * 0.72f);
            std::vector<float> row_desc(num_rows, clamped_fs * 0.22f);

            for (size_t r = 0; r < num_rows; ++r) {
                grid[r].resize(num_cols);
                for (size_t c = 0; c < node.rows[r].size(); ++c) {
                    auto cell = MeasureMathNode(node.rows[r][c], clamped_fs * 0.92f, false);
                    col_w[c] = std::max(col_w[c], cell->width);
                    row_asc[r] = std::max(row_asc[r], cell->ascent);
                    row_desc[r] = std::max(row_desc[r], cell->descent);
                    grid[r][c] = std::move(cell);
                }
            }

            float col_gap = 12.0f;
            float row_gap = 6.0f;
            float grid_w = 0.0f;
            for (size_t c = 0; c < num_cols; ++c) {
                grid_w += col_w[c];
                if (c + 1 < num_cols) grid_w += col_gap;
            }
            float grid_h = 0.0f;
            for (size_t r = 0; r < num_rows; ++r) {
                grid_h += row_asc[r] + row_desc[r];
                if (r + 1 < num_rows) grid_h += row_gap;
            }

            float lw = DelimiterWidth(node.left_delim, grid_h);
            float rw = DelimiterWidth(node.right_delim, grid_h);
            float axis_y = -clamped_fs * 0.30f;
            float top_y = axis_y - grid_h * 0.5f;

            float cur_y = top_y;
            for (size_t r = 0; r < num_rows; ++r) {
                float row_base = cur_y + row_asc[r];
                float cur_x = lw + 4.0f;
                for (size_t c = 0; c < num_cols; ++c) {
                    if (grid[r][c]) {
                        float cell_dx = cur_x + (col_w[c] - grid[r][c]->width) * 0.5f;
                        box->children.push_back({cell_dx, row_base, std::move(grid[r][c])});
                    }
                    cur_x += col_w[c] + col_gap;
                }
                cur_y += row_asc[r] + row_desc[r] + row_gap;
            }

            box->left_delim = node.left_delim;
            box->right_delim = node.right_delim;
            box->left_delim_w = lw;
            box->right_delim_w = rw;
            box->width = lw + grid_w + rw + 8.0f;
            box->ascent = std::max(clamped_fs * 0.8f, -top_y + 2.0f);
            box->descent = std::max(clamped_fs * 0.3f, (top_y + grid_h) + 2.0f);
            return box;
        }

        case MathNodeType::Accent: {
            auto body = node.first ? MeasureMathNode(*node.first, clamped_fs, display_style)
                                   : std::make_unique<MeasuredMathBox>();
            box->accent = node.accent;
            box->width = body->width + 2.0f;
            float extra_top = (node.accent == MathAccentKind::Underline) ? 0.0f : 5.0f;
            float extra_bot = (node.accent == MathAccentKind::Underline) ? 4.0f : 0.0f;
            box->ascent = body->ascent + extra_top;
            box->descent = body->descent + extra_bot;
            box->children.push_back({1.0f, 0.0f, std::move(body)});
            return box;
        }
    }

    return box;
}

void ChatRenderer::DrawStretchedDelimiter(const std::string& delim, float x,
                                          float top_y, float bottom_y, float width) {
    if (!rt_ || !brush_text_ || delim.empty() || delim == ".") return;
    float h = bottom_y - top_y;
    float mid_y = (top_y + bottom_y) * 0.5f;
    float stroke = 1.25f;

    if (delim == "[") {
        float lx = x + width * 0.35f;
        float rx = x + width * 0.88f;
        rt_->DrawLine(D2D1::Point2F(rx, top_y), D2D1::Point2F(lx, top_y), brush_text_.Get(), stroke);
        rt_->DrawLine(D2D1::Point2F(lx, top_y), D2D1::Point2F(lx, bottom_y), brush_text_.Get(), stroke);
        rt_->DrawLine(D2D1::Point2F(lx, bottom_y), D2D1::Point2F(rx, bottom_y), brush_text_.Get(), stroke);
    } else if (delim == "]") {
        float lx = x + width * 0.12f;
        float rx = x + width * 0.65f;
        rt_->DrawLine(D2D1::Point2F(lx, top_y), D2D1::Point2F(rx, top_y), brush_text_.Get(), stroke);
        rt_->DrawLine(D2D1::Point2F(rx, top_y), D2D1::Point2F(rx, bottom_y), brush_text_.Get(), stroke);
        rt_->DrawLine(D2D1::Point2F(lx, bottom_y), D2D1::Point2F(rx, bottom_y), brush_text_.Get(), stroke);
    } else if (delim == "|") {
        float cx = x + width * 0.5f;
        rt_->DrawLine(D2D1::Point2F(cx, top_y), D2D1::Point2F(cx, bottom_y), brush_text_.Get(), stroke);
    } else if (delim == "||") {
        rt_->DrawLine(D2D1::Point2F(x + width * 0.3f, top_y), D2D1::Point2F(x + width * 0.3f, bottom_y),
                      brush_text_.Get(), stroke);
        rt_->DrawLine(D2D1::Point2F(x + width * 0.7f, top_y), D2D1::Point2F(x + width * 0.7f, bottom_y),
                      brush_text_.Get(), stroke);
    } else if (delim == "(" || delim == ")") {
        platform::ComPtr<ID2D1PathGeometry> path;
        if (SUCCEEDED(d2d_factory_->CreatePathGeometry(path.Put()))) {
            platform::ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(path->Open(sink.Put()))) {
                float x_end = (delim == "(") ? (x + width * 0.85f) : (x + width * 0.15f);
                float x_ctrl = (delim == "(") ? (x + width * 0.10f) : (x + width * 0.90f);
                sink->BeginFigure(D2D1::Point2F(x_end, top_y), D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddBezier(D2D1::BezierSegment(
                    D2D1::Point2F(x_ctrl, top_y + h * 0.25f),
                    D2D1::Point2F(x_ctrl, bottom_y - h * 0.25f),
                    D2D1::Point2F(x_end, bottom_y)));
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->Close();
                rt_->DrawGeometry(path.Get(), brush_text_.Get(), stroke);
            }
        }
    } else if (delim == "{" || delim == "}") {
        platform::ComPtr<ID2D1PathGeometry> path;
        if (SUCCEEDED(d2d_factory_->CreatePathGeometry(path.Put()))) {
            platform::ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(path->Open(sink.Put()))) {
                bool is_left = (delim == "{");
                float x_edge = is_left ? (x + width * 0.85f) : (x + width * 0.15f);
                float x_mid = x + width * 0.50f;
                float x_tip = is_left ? (x + width * 0.12f) : (x + width * 0.88f);
                float q = std::min(h * 0.18f, 8.0f);
                sink->BeginFigure(D2D1::Point2F(x_edge, top_y), D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddBezier(D2D1::BezierSegment(
                    D2D1::Point2F(x_mid, top_y),
                    D2D1::Point2F(x_mid, top_y + q),
                    D2D1::Point2F(x_mid, mid_y - q)));
                sink->AddBezier(D2D1::BezierSegment(
                    D2D1::Point2F(x_mid, mid_y),
                    D2D1::Point2F(x_tip, mid_y),
                    D2D1::Point2F(x_tip, mid_y)));
                sink->AddBezier(D2D1::BezierSegment(
                    D2D1::Point2F(x_mid, mid_y),
                    D2D1::Point2F(x_mid, mid_y + q),
                    D2D1::Point2F(x_mid, bottom_y - q)));
                sink->AddBezier(D2D1::BezierSegment(
                    D2D1::Point2F(x_mid, bottom_y),
                    D2D1::Point2F(x_edge, bottom_y),
                    D2D1::Point2F(x_edge, bottom_y)));
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->Close();
                rt_->DrawGeometry(path.Get(), brush_text_.Get(), stroke);
            }
        }
    }
}

void ChatRenderer::DrawMathBox(const MeasuredMathBox& box, float x, float baseline_y) {
    if (!rt_ || !brush_text_) return;

    if (box.kind == MathNodeType::Text) {
        if (box.text_layout) {
            rt_->DrawTextLayout(
                D2D1::Point2F(x + box.text_offset_x, baseline_y + box.text_offset_y),
                box.text_layout.Get(), brush_text_.Get());
        }
        return;
    }

    // Draw children recursively
    for (const auto& ch : box.children) {
        if (ch.box) {
            DrawMathBox(*ch.box, x + ch.dx, baseline_y + ch.dy);
        }
    }

    if (box.kind == MathNodeType::Fraction) {
        float bar_y = std::round(baseline_y + box.frac_bar_y) + 0.5f;
        rt_->DrawLine(D2D1::Point2F(x + 2.0f, bar_y),
                      D2D1::Point2F(x + box.width - 2.0f, bar_y),
                      brush_text_.Get(), 1.15f);
    } else if (box.kind == MathNodeType::Sqrt) {
        // Find body start (last child is always body)
        float body_x = box.children.empty() ? (x + box.radical_w) : (x + box.children.back().dx);
        float rx0 = body_x - box.radical_w - 1.5f;
        float top_y = baseline_y + box.radical_top_y;
        float bot_y = baseline_y + box.descent - 2.0f;
        // Interpolate within the radical, independent of its document position.
        const float mid_y = top_y + (bot_y - top_y) * 0.55f;

        // Crisp radical tick + diagonal up + horizontal overbar
        rt_->DrawLine(D2D1::Point2F(rx0, mid_y + 2.0f),
                      D2D1::Point2F(rx0 + box.radical_w * 0.25f, mid_y),
                      brush_text_.Get(), 1.15f);
        rt_->DrawLine(D2D1::Point2F(rx0 + box.radical_w * 0.25f, mid_y),
                      D2D1::Point2F(rx0 + box.radical_w * 0.55f, bot_y),
                      brush_text_.Get(), 1.35f);
        rt_->DrawLine(D2D1::Point2F(rx0 + box.radical_w * 0.55f, bot_y),
                      D2D1::Point2F(body_x - 1.0f, top_y),
                      brush_text_.Get(), 1.15f);
        rt_->DrawLine(D2D1::Point2F(body_x - 1.0f, top_y),
                      D2D1::Point2F(x + box.width - 1.5f, top_y),
                      brush_text_.Get(), 1.15f);
    } else if (box.kind == MathNodeType::Delimited || box.kind == MathNodeType::Matrix) {
        float top_y = baseline_y - box.ascent + 2.0f;
        float bot_y = baseline_y + box.descent - 2.0f;
        if (box.left_delim_w > 0.0f) {
            DrawStretchedDelimiter(box.left_delim, x, top_y, bot_y, box.left_delim_w);
        }
        if (box.right_delim_w > 0.0f) {
            DrawStretchedDelimiter(box.right_delim, x + box.width - box.right_delim_w,
                                   top_y, bot_y, box.right_delim_w);
        }
    } else if (box.kind == MathNodeType::Accent) {
        float top_y = baseline_y - box.ascent + 2.5f;
        float cx = x + box.width * 0.5f;
        if (box.accent == MathAccentKind::Overline || box.accent == MathAccentKind::Bar) {
            rt_->DrawLine(D2D1::Point2F(x + 1.5f, top_y),
                          D2D1::Point2F(x + box.width - 1.5f, top_y),
                          brush_text_.Get(), 1.1f);
        } else if (box.accent == MathAccentKind::Underline) {
            float by = baseline_y + box.descent - 1.5f;
            rt_->DrawLine(D2D1::Point2F(x + 1.5f, by),
                          D2D1::Point2F(x + box.width - 1.5f, by),
                          brush_text_.Get(), 1.1f);
        } else if (box.accent == MathAccentKind::Hat) {
            float hw = std::min(5.0f, box.width * 0.35f);
            rt_->DrawLine(D2D1::Point2F(cx - hw, top_y + 2.5f), D2D1::Point2F(cx, top_y - 1.0f),
                          brush_text_.Get(), 1.1f);
            rt_->DrawLine(D2D1::Point2F(cx, top_y - 1.0f), D2D1::Point2F(cx + hw, top_y + 2.5f),
                          brush_text_.Get(), 1.1f);
        } else if (box.accent == MathAccentKind::Vec) {
            rt_->DrawLine(D2D1::Point2F(x + 1.5f, top_y),
                          D2D1::Point2F(x + box.width - 1.5f, top_y),
                          brush_text_.Get(), 1.05f);
            rt_->DrawLine(D2D1::Point2F(x + box.width - 4.5f, top_y - 2.0f),
                          D2D1::Point2F(x + box.width - 1.5f, top_y),
                          brush_text_.Get(), 1.05f);
            rt_->DrawLine(D2D1::Point2F(x + box.width - 4.5f, top_y + 2.0f),
                          D2D1::Point2F(x + box.width - 1.5f, top_y),
                          brush_text_.Get(), 1.05f);
        } else if (box.accent == MathAccentKind::Dot) {
            rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, top_y), 1.3f, 1.3f), brush_text_.Get());
        } else if (box.accent == MathAccentKind::Ddot) {
            rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - 2.2f, top_y), 1.2f, 1.2f), brush_text_.Get());
            rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 2.2f, top_y), 1.2f, 1.2f), brush_text_.Get());
        } else if (box.accent == MathAccentKind::Tilde) {
            float hw = std::min(5.0f, box.width * 0.35f);
            rt_->DrawLine(D2D1::Point2F(cx - hw, top_y + 1.5f), D2D1::Point2F(cx - hw * 0.3f, top_y - 1.0f),
                          brush_text_.Get(), 1.1f);
            rt_->DrawLine(D2D1::Point2F(cx - hw * 0.3f, top_y - 1.0f), D2D1::Point2F(cx + hw * 0.3f, top_y + 1.5f),
                          brush_text_.Get(), 1.1f);
            rt_->DrawLine(D2D1::Point2F(cx + hw * 0.3f, top_y + 1.5f), D2D1::Point2F(cx + hw, top_y - 1.0f),
                          brush_text_.Get(), 1.1f);
        }
    }
}

// ---------------------------------------------------------------------------
// Chat Viewport Layout & Rendering
// ---------------------------------------------------------------------------

platform::ComPtr<ID2D1Bitmap> ChatRenderer::CreateThumbnailFromBase64(
    std::string_view b64, UINT max_w, UINT max_h) {
    platform::ComPtr<ID2D1Bitmap> out;
    if (!rt_ || b64.empty()) return out;

    auto bytes = capture::Base64Decode(b64);
    if (bytes.size() < 16) return out;

    platform::ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(factory.Put()))) || !factory) {
        return out;
    }

    platform::ComPtr<IWICStream> stream;
    if (FAILED(factory->CreateStream(stream.Put())) || !stream) return out;
    if (FAILED(stream->InitializeFromMemory(bytes.data(), static_cast<DWORD>(bytes.size())))) return out;

    platform::ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromStream(
            stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, decoder.Put())) || !decoder) {
        return out;
    }

    platform::ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, frame.Put())) || !frame) return out;

    UINT src_w = 0, src_h = 0;
    if (FAILED(frame->GetSize(&src_w, &src_h)) || src_w == 0 || src_h == 0) return out;

    float sx = static_cast<float>(max_w) / static_cast<float>(src_w);
    float sy = static_cast<float>(max_h) / static_cast<float>(src_h);
    float s = std::min(1.0f, std::min(sx, sy));
    UINT dst_w = std::max<UINT>(1, static_cast<UINT>(std::lround(src_w * s)));
    UINT dst_h = std::max<UINT>(1, static_cast<UINT>(std::lround(src_h * s)));

    IWICBitmapSource* source = frame.Get();
    platform::ComPtr<IWICBitmapScaler> scaler;
    if (dst_w != src_w || dst_h != src_h) {
        if (FAILED(factory->CreateBitmapScaler(scaler.Put())) || !scaler ||
            FAILED(scaler->Initialize(frame.Get(), dst_w, dst_h, WICBitmapInterpolationModeFant))) {
            return out;
        }
        source = scaler.Get();
    }

    platform::ComPtr<IWICFormatConverter> conv;
    if (FAILED(factory->CreateFormatConverter(conv.Put())) || !conv) return out;
    if (FAILED(conv->Initialize(source, GUID_WICPixelFormat32bppPBGRA,
                                WICBitmapDitherTypeNone, nullptr, 0.0,
                                WICBitmapPaletteTypeMedianCut))) {
        return out;
    }

    rt_->CreateBitmapFromWicBitmap(conv.Get(), nullptr, out.Put());
    return out;
}

float ChatRenderer::MeasureAndLayoutMessage(size_t index, const Message& msg, float width,
                                            float top_y, std::vector<HitTarget>& targets, bool can_regenerate) {
    constexpr float kPadX = 18.0f;
    float content_w = std::max(160.0f, width - kPadX * 2.0f);
    size_t chash = HashString(msg.content);
    size_t rhash = HashString(msg.reasoning_content);

    if (cache_.size() <= index) {
        cache_.resize(index + 1);
    }
    auto& entry = cache_[index];
    bool need_rebuild = (entry.msg_id != msg.id) ||
                        entry.status != msg.status ||
                        entry.has_citations != !msg.citations.empty() ||
                        (msg.role == MessageRole::User && entry.thumbnails.size() != msg.images.size()) ||
                        (entry.content_hash != chash) ||
                        (entry.reasoning_hash != rhash) ||
                        (entry.thinking_expanded != msg.thinking_expanded) ||
                        entry.cached_width != content_w;

    if (need_rebuild) {
        auto previous = std::move(entry);
        entry = MessageLayoutCache{};
        const bool same_message = previous.msg_id == msg.id;
        const bool same_width = previous.cached_width == content_w;
        // Persisted attachments are immutable. A change in layout width only
        // changes their destination rectangles, not the decoded bitmaps.
        if (msg.id > 0 && same_message && previous.thumbnails.size() == msg.images.size()) {
            entry.thumbnails = std::move(previous.thumbnails);
        }
        entry.msg_id = msg.id;
        entry.status = msg.status;
        entry.has_citations = !msg.citations.empty();
        entry.content_hash = chash;
        entry.reasoning_hash = rhash;
        entry.thinking_expanded = msg.thinking_expanded;
        entry.cached_width = content_w;

        float y = 0.0f;

        if (msg.role == MessageRole::User) {
            // A right-aligned attachment strip, independent of the width of the text.
            const size_t count = msg.images.size();
            if (count) {
                constexpr float gap = 8.0f;
                float h = std::clamp((content_w + gap) / static_cast<float>(count) - gap, 1.0f, 76.0f);
                float w = h;
                if (count == 1) {
                    const auto& image = msg.images.front();
                    float aspect = image.width > 0 && image.height > 0
                        ? static_cast<float>(image.width) / image.height : 16.0f / 9.0f;
                    w = h * std::clamp(aspect, 0.75f, 2.0f);
                }
                entry.thumbnails.resize(count);
                for (size_t i = 0; i < count; ++i) {
                    float right = width - kPadX - (count - 1 - i) * (w + gap);
                    entry.thumbnails[i].rect = {right - w, y, right, y + h};
                }
                y += h;
                if (!msg.content.empty()) y += gap;
            }
            if (!msg.content.empty()) {
                float max_width = std::min(content_w * 0.82f, 520.0f);
                CachedBlockLayout blk;
                blk.type = BlockType::Paragraph;
                blk.top_offset = y + 9.0f;
                blk.plain_wtext = utf8::ToWide(msg.content);
                dwrite_factory_->CreateTextLayout(
                    blk.plain_wtext.c_str(), static_cast<UINT32>(blk.plain_wtext.size()),
                    fmt_body_.Get(), max_width - 28.0f, 10000.0f, blk.text_layout.Put());
                DWRITE_TEXT_METRICS m{};
                if (blk.text_layout) blk.text_layout->GetMetrics(&m);
                blk.height = std::max(20.0f, m.height);
                float right = width - kPadX;
                float bw = std::min(content_w, m.widthIncludingTrailingWhitespace + 28.0f);
                entry.user_bubble = {right - bw, y, right, y + blk.height + 18.0f};
                y = entry.user_bubble.bottom;
                entry.blocks.push_back(std::move(blk));
            }
            entry.total_height = y + 6.0f;
        } else {
            // Optional collapsible thinking block
            if (!msg.reasoning_content.empty()) {
                entry.thinking_header_h = 26.0f;
                y += entry.thinking_header_h;
                if (msg.thinking_expanded) {
                    if (same_message && same_width && previous.reasoning_hash == rhash && previous.thinking_layout) {
                        entry.thinking_wtext = std::move(previous.thinking_wtext);
                        entry.thinking_layout = std::move(previous.thinking_layout);
                        entry.thinking_body_h = previous.thinking_body_h;
                    } else {
                        auto& wt = entry.thinking_wtext;
                        wt = utf8::ToWide(msg.reasoning_content);
                        dwrite_factory_->CreateTextLayout(
                            wt.c_str(), static_cast<UINT32>(wt.size()),
                            fmt_small_.Get(), content_w - 24.0f, 20000.0f, entry.thinking_layout.Put());
                        DWRITE_TEXT_METRICS tm{};
                        if (entry.thinking_layout) entry.thinking_layout->GetMetrics(&tm);
                        entry.thinking_body_h = tm.height + 16.0f;
                    }
                    y += entry.thinking_body_h;
                }
                y += 8.0f;
            }

            // Reparse so a new line can reinterpret the preceding block, such
            // as when a table separator arrives. Only reuse identical blocks.
            MarkdownDocument doc = ParseMarkdown(msg.content);
            const bool reuse_blocks = same_message && same_width && !previous.streaming_blocks.empty();
            if (reuse_blocks) entry.blocks = std::move(previous.blocks);
            else previous.blocks.clear();
            entry.blocks.resize(doc.blocks.size());
            for (size_t i = 0; i < doc.blocks.size(); ++i) {
                const auto& b = doc.blocks[i];
                auto& cblk = entry.blocks[i];
                if (reuse_blocks && i < previous.streaming_blocks.size() && b == previous.streaming_blocks[i]) {
                    cblk.top_offset = y;
                    y += cblk.height + 8.0f;
                    continue;
                }
                cblk = CachedBlockLayout{};
                cblk.type = b.type;
                cblk.top_offset = y;
                cblk.language = b.language;
                cblk.raw_text = b.raw_text;
                cblk.table_rows = b.table_rows;

                if (b.type == BlockType::CodeBlock) {
                    std::wstring wcode = utf8::ToWide(b.raw_text);
                    cblk.plain_wtext = wcode;
                    dwrite_factory_->CreateTextLayout(
                        wcode.c_str(), static_cast<UINT32>(wcode.size()),
                        fmt_code_.Get(), content_w - 24.0f, 20000.0f, cblk.text_layout.Put());
                    DWRITE_TEXT_METRICS cm{};
                    if (cblk.text_layout) cblk.text_layout->GetMetrics(&cm);
                    cblk.height = cm.height + 42.0f;
                } else if (b.type == BlockType::MathBlock) {
                    // True 2D LaTeX mathematical typesetting!
                    MathNode ast = ParseLatexMath(b.raw_text);
                    cblk.math_box = MeasureMathNode(ast, 16.0f, true);
                    float max_inner_w = std::max(100.0f, content_w - 28.0f);
                    float scale = (cblk.math_box->width > max_inner_w && cblk.math_box->width > 1.0f)
                                      ? (max_inner_w / cblk.math_box->width)
                                      : 1.0f;
                    float mh = (cblk.math_box->ascent + cblk.math_box->descent) * scale;
                    cblk.height = std::max(34.0f, mh + 22.0f);
                } else if (b.type == BlockType::Table) {
                    cblk.height = static_cast<float>(b.table_rows.size()) * 28.0f + 8.0f;
                } else if (b.type == BlockType::HorizontalRule) {
                    cblk.height = 12.0f;
                } else {
                    std::wstring wtext;
                    std::vector<std::pair<DWRITE_TEXT_RANGE, InlineSpanType>> styles;
                    std::vector<std::pair<UINT32, std::unique_ptr<MeasuredMathBox>>> inline_maths;

                    if (b.type == BlockType::UnorderedListItem) {
                        wtext = L"•  ";
                    } else if (b.type == BlockType::OrderedListItem) {
                        wtext = std::to_wstring(b.list_number) + L". ";
                    }

                    float inline_math_fs = (b.type == BlockType::Heading) ? 15.5f : 14.0f;
                    for (const auto& sp : b.spans) {
                        UINT32 start = static_cast<UINT32>(wtext.size());
                        if (sp.type == InlineSpanType::InlineMath && !sp.raw_latex.empty()) {
                            MathNode ast = ParseLatexMath(sp.raw_latex);
                            if (Needs2DMathLayout(ast)) {
                                // Embed real 2D inline math box via IDWriteInlineObject
                                wtext.push_back(L'\uFFFC');
                                cblk.inline_math_latex.push_back({start, sp.raw_latex});
                                inline_maths.push_back({start, MeasureMathNode(ast, inline_math_fs, false)});
                                continue;
                            }
                        }
                        std::wstring w = utf8::ToWide(sp.text);
                        wtext.append(w);
                        UINT32 len = static_cast<UINT32>(w.size());
                        if (len > 0 && sp.type != InlineSpanType::Text) {
                            styles.push_back({DWRITE_TEXT_RANGE{start, len}, sp.type});
                            if (sp.type == InlineSpanType::Link && !sp.url.empty())
                                cblk.links.emplace_back(DWRITE_TEXT_RANGE{start, len}, sp.url);
                        }
                    }

                    IDWriteTextFormat* fmt = fmt_body_.Get();
                    if (b.type == BlockType::Heading) {
                        fmt = (b.heading_level <= 2) ? fmt_heading1_.Get() : fmt_heading2_.Get();
                    }
                    cblk.plain_wtext = wtext;
                    float indent = (b.type == BlockType::BlockQuote) ? 16.0f : 0.0f;
                    dwrite_factory_->CreateTextLayout(
                        wtext.c_str(), static_cast<UINT32>(wtext.size()),
                        fmt, std::max(80.0f, content_w - indent), 20000.0f, cblk.text_layout.Put());
                    if (cblk.text_layout) {
                        for (const auto& [range, st] : styles) {
                            if (st == InlineSpanType::Bold || st == InlineSpanType::BoldItalic) {
                                cblk.text_layout->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, range);
                            }
                            if (st == InlineSpanType::Italic || st == InlineSpanType::BoldItalic) {
                                cblk.text_layout->SetFontStyle(DWRITE_FONT_STYLE_ITALIC, range);
                            }
                            if (st == InlineSpanType::InlineCode) {
                                cblk.text_layout->SetFontFamilyName(L"Consolas", range);
                            }
                            if (st == InlineSpanType::Link) {
                                cblk.text_layout->SetUnderline(TRUE, range);
                            }
                            if (st == InlineSpanType::InlineMath) {
                                cblk.text_layout->SetFontFamilyName(L"Cambria Math", range);
                                cblk.text_layout->SetFontStyle(DWRITE_FONT_STYLE_ITALIC, range);
                            }
                        }
                        for (auto& [pos, mbox] : inline_maths) {
                            auto* obj = new MathInlineObject(this, std::move(mbox));
                            cblk.text_layout->SetInlineObject(obj, DWRITE_TEXT_RANGE{pos, 1});
                            obj->Release();  // TextLayout now owns its ref
                        }
                    }
                    DWRITE_TEXT_METRICS tm{};
                    if (cblk.text_layout) cblk.text_layout->GetMetrics(&tm);
                    cblk.height = std::max(18.0f, tm.height);
                }

                y += cblk.height + 8.0f;
            }
            if (msg.status == MessageStatus::Streaming) entry.streaming_blocks = std::move(doc.blocks);

            if (msg.status == MessageStatus::Error && !msg.error_message.empty()) {
                y += 28.0f;
            }
            if (!msg.citations.empty()) {
                y += 30.0f;
            }
            y += 26.0f;
            entry.total_height = std::max(36.0f, y);
        }
    }

    entry.top_y = top_y;

    // Register interactive hit targets in document coordinates
    if (msg.role == MessageRole::User) {
        for (size_t i = 0; i < entry.thumbnails.size(); ++i) {
            targets.push_back({AtMessageTop(entry.thumbnails[i].rect, top_y),
                               HitActionType::OpenImage, index, {}, i});
        }
        return entry.total_height;
    }

    if (msg.role == MessageRole::Assistant) {
        if (!msg.reasoning_content.empty()) {
            targets.push_back({
                D2D1::RectF(kPadX, top_y, kPadX + kThinkingWidth, top_y + entry.thinking_header_h),
                HitActionType::ToggleThinking,
                index,
                {}
            });
        }
        for (const auto& blk : entry.blocks) {
            float by = top_y + blk.top_offset;
            if (blk.type == BlockType::CodeBlock) {
                targets.push_back({
                    D2D1::RectF(width - kPadX - 64.0f, by + 4.0f, width - kPadX - 8.0f, by + 24.0f),
                    HitActionType::CopyCode,
                    index,
                    blk.raw_text
                });
            }
            if (!blk.text_layout) continue;
            for (const auto& [range, url] : blk.links) {
                float x = kPadX + (blk.type == BlockType::BlockQuote ? 12.f : 0.f);
                UINT32 count = 0;
                blk.text_layout->HitTestTextRange(range.startPosition, range.length, x, by, nullptr, 0, &count);
                if (!count) continue;
                std::vector<DWRITE_HIT_TEST_METRICS> boxes(count);
                if (FAILED(blk.text_layout->HitTestTextRange(range.startPosition, range.length, x, by,
                                                           boxes.data(), count, &count))) continue;
                for (const auto& box : boxes)
                    targets.push_back({{box.left, box.top, box.left+box.width, box.top+box.height},
                                       HitActionType::OpenUrl, index, url});
            }
        }
        if (!msg.citations.empty()) {
            float cy = top_y + entry.total_height - 52.0f;
            float cx = kPadX;
            for (size_t ci = 0; ci < std::min<size_t>(msg.citations.size(), 6); ++ci) {
                float cw = 96.0f;
                if (cx + cw > width - kPadX) break;
                targets.push_back({
                    D2D1::RectF(cx, cy, cx + cw, cy + 22.0f),
                    HitActionType::OpenUrl,
                    index,
                    msg.citations[ci].url
                });
                cx += cw + 6.0f;
            }
        }
        float fy = top_y + entry.total_height - 22.0f;
        if (!msg.content.empty()) targets.push_back({
            D2D1::RectF(kPadX, fy, kPadX + 44.0f, fy + 18.0f),
            HitActionType::CopyMessage,
            index,
            msg.content
        });
        if (can_regenerate) targets.push_back({
            D2D1::RectF(kPadX + 52.0f, fy, kPadX + 112.0f, fy + 18.0f),
            HitActionType::Regenerate,
            index,
            {}
        });
    }

    return entry.total_height;
}

void ChatRenderer::DrawMessage(size_t index, const Message& msg, float width, float top_y,
                               bool is_last_assistant, bool is_streaming) {
    constexpr float kPadX = 18.0f;
    auto& entry = cache_[index];

    if (msg.role == MessageRole::User) {
        std::vector<ImageAttachment> loaded;
        if (msg.load_images && std::any_of(entry.thumbnails.begin(), entry.thumbnails.end(),
                                          [](const auto& t) { return !t.attempted; })) {
            loaded = msg.load_images();
        }
        const auto& images = msg.load_images ? loaded : msg.images;
        for (size_t k = 0; k < entry.thumbnails.size(); ++k) {
            auto& thumb = entry.thumbnails[k];
            auto rect = AtMessageTop(thumb.rect, top_y);
            const auto tile = D2D1::RoundedRect(rect, 9.0f, 9.0f);
            if (!thumb.attempted) {
                thumb.attempted = true;
                const UINT limit = static_cast<UINT>(std::ceil(152 * std::min(1.5f, dpi_scale_)));
                const std::string_view data = k < images.size() ? std::string_view(images[k].base64_data) : std::string_view{};
                auto bitmap = CreateThumbnailFromBase64(data, limit, limit);
                if (bitmap && SUCCEEDED(rt_->CreateBitmapBrush(bitmap.Get(), thumb.brush.Put()))) {
                    thumb.bitmap_size = bitmap->GetSize();
                }
            }
            if (thumb.brush) {
                const auto size = thumb.bitmap_size;
                const float scale = std::max((rect.right - rect.left) / size.width,
                                             (rect.bottom - rect.top) / size.height);
                auto transform = D2D1::Matrix3x2F::Scale(scale, scale);
                transform._31 = (rect.left + rect.right - size.width * scale) * 0.5f;
                transform._32 = (rect.top + rect.bottom - size.height * scale) * 0.5f;
                thumb.brush->SetTransform(transform);
                rt_->FillRoundedRectangle(tile, thumb.brush.Get());
            } else {
                rt_->FillRoundedRectangle(tile, brush_code_bg_.Get());
            }
            rt_->DrawRoundedRectangle(tile, brush_border_.Get(), 1.0f);
        }

        if (entry.blocks.empty() || !entry.blocks.front().text_layout) return;
        const auto& text = entry.blocks.front();
        const auto bubble = AtMessageTop(entry.user_bubble, top_y);
        rt_->FillRoundedRectangle(D2D1::RoundedRect(bubble, 16.0f, 16.0f), brush_user_bg_.Get());
        const auto origin = D2D1::Point2F(bubble.left + 14.0f, top_y + text.top_offset);
        DrawSelectionHighlight(index, 0, text.text_layout.Get(),
                               static_cast<UINT32>(text.plain_wtext.size()), origin.x, origin.y);
        rt_->DrawTextLayout(origin, text.text_layout.Get(), brush_text_.Get(),
                            D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
        return;
    }

    if (!msg.reasoning_content.empty()) {
        rt_->DrawText(L"深度思考", 4, fmt_small_.Get(),
                      {kPadX, top_y + 4, kPadX + kThinkingWidth, top_y + 24},
                      brush_thinking_text_.Get());
        const float x = kPadX + 59, y = top_y + 13;
        auto stroke = [&](float ax, float ay, float bx, float by) {
            rt_->DrawLine({x + ax, y + ay}, {x + bx, y + by}, brush_thinking_text_.Get(), 1.4f);
        };
        if (msg.thinking_expanded) {
            stroke(-4, -2, 0, 2);
            stroke(0, 2, 4, -2);
        } else {
            stroke(-2, -4, 2, 0);
            stroke(2, 0, -2, 4);
        }

        if (msg.thinking_expanded && entry.thinking_layout) {
            float ty = top_y + entry.thinking_header_h + 2.0f;
            rt_->DrawLine({kPadX + 1, ty + 2}, {kPadX + 1, ty + entry.thinking_body_h - 6},
                          brush_border_.Get(), 2.0f);
            DrawSelectionHighlight(index, -2, entry.thinking_layout.Get(),
                                   static_cast<UINT32>(entry.thinking_wtext.size()),
                                   kPadX + 12.0f, ty + 6.0f);
            rt_->DrawTextLayout(D2D1::Point2F(kPadX + 12.0f, ty + 6.0f),
                                entry.thinking_layout.Get(), brush_thinking_text_.Get(),
                                D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
        }
    }

    // Assistant Markdown blocks
    for (size_t bi = 0; bi < entry.blocks.size(); ++bi) {
        const auto& blk = entry.blocks[bi];
        float by = top_y + blk.top_offset;
        if (blk.type == BlockType::CodeBlock) {
            D2D1_ROUNDED_RECT crect = D2D1::RoundedRect(
                D2D1::RectF(kPadX, by, width - kPadX, by + blk.height), 10.0f, 10.0f);
            rt_->FillRoundedRectangle(crect, brush_code_bg_.Get());
            rt_->DrawRoundedRectangle(crect, brush_border_.Get(), 1.0f);

            std::wstring lang = utf8::ToWide(blk.language.empty() ? "code" : blk.language);
            rt_->DrawText(lang.c_str(), static_cast<UINT32>(lang.size()), fmt_small_.Get(),
                          D2D1::RectF(kPadX + 12.0f, by + 6.0f, kPadX + 140.0f, by + 24.0f),
                          brush_secondary_.Get());

            std::wstring copy_lbl = L"复制代码";
            rt_->DrawText(copy_lbl.c_str(), static_cast<UINT32>(copy_lbl.size()), fmt_small_.Get(),
                          D2D1::RectF(width - kPadX - 64.0f, by + 6.0f, width - kPadX - 8.0f, by + 24.0f),
                          brush_accent_.Get());

            rt_->DrawLine(D2D1::Point2F(kPadX, by + 26.0f),
                          D2D1::Point2F(width - kPadX, by + 26.0f), brush_border_.Get(), 1.0f);

            if (blk.text_layout) {
                DrawSelectionHighlight(index, static_cast<int>(bi), blk.text_layout.Get(),
                                       static_cast<UINT32>(blk.plain_wtext.size()),
                                       kPadX + 12.0f, by + 32.0f);
                rt_->DrawTextLayout(D2D1::Point2F(kPadX + 12.0f, by + 32.0f),
                                    blk.text_layout.Get(), brush_text_.Get(),
                                    D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
            }
        } else if (blk.type == BlockType::MathBlock) {
            D2D1_ROUNDED_RECT mrect = D2D1::RoundedRect(
                D2D1::RectF(kPadX, by, width - kPadX, by + blk.height), 10.0f, 10.0f);
            rt_->FillRoundedRectangle(mrect, brush_thinking_bg_.Get());
            rt_->DrawRoundedRectangle(mrect, brush_border_.Get(), 0.75f);

            if (blk.math_box) {
                float card_w = (width - kPadX * 2.0f);
                float max_inner_w = std::max(100.0f, card_w - 28.0f);
                float scale = (blk.math_box->width > max_inner_w && blk.math_box->width > 1.0f)
                                  ? (max_inner_w / blk.math_box->width)
                                  : 1.0f;
                float scaled_w = blk.math_box->width * scale;
                float scaled_h = (blk.math_box->ascent + blk.math_box->descent) * scale;
                float start_x = kPadX + std::max(14.0f, (card_w - scaled_w) * 0.5f);
                float start_top = by + (blk.height - scaled_h) * 0.5f;

                D2D1_MATRIX_3X2_F prev_xf;
                rt_->GetTransform(&prev_xf);
                if (scale < 0.999f) {
                    D2D1_MATRIX_3X2_F local =
                        D2D1::Matrix3x2F::Scale(scale, scale, D2D1::Point2F(start_x, start_top));
                    rt_->SetTransform(local * prev_xf);
                }
                DrawMathBox(*blk.math_box, start_x, start_top + blk.math_box->ascent);
                if (scale < 0.999f) {
                    rt_->SetTransform(prev_xf);
                }
            }
        } else if (blk.type == BlockType::Table && !blk.table_rows.empty()) {
            size_t cols = blk.table_rows[0].size();
            if (cols > 0) {
                float col_w = (width - kPadX * 2.0f) / static_cast<float>(cols);
                for (size_t r = 0; r < blk.table_rows.size(); ++r) {
                    float ry = by + static_cast<float>(r) * 28.0f;
                    D2D1_RECT_F row_rect = D2D1::RectF(kPadX, ry, width - kPadX, ry + 28.0f);
                    if (r == 0) rt_->FillRectangle(row_rect, brush_code_bg_.Get());
                    rt_->DrawRectangle(row_rect, brush_border_.Get(), 0.75f);
                    for (size_t c = 0; c < std::min(cols, blk.table_rows[r].size()); ++c) {
                        std::wstring cell = utf8::ToWide(blk.table_rows[r][c]);
                        rt_->DrawText(cell.c_str(), static_cast<UINT32>(cell.size()), fmt_small_.Get(),
                                      D2D1::RectF(kPadX + static_cast<float>(c) * col_w + 6.0f, ry + 5.0f,
                                                  kPadX + static_cast<float>(c + 1) * col_w - 6.0f, ry + 24.0f),
                                      brush_text_.Get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
                    }
                }
            }
        } else if (blk.type == BlockType::HorizontalRule) {
            rt_->DrawLine(D2D1::Point2F(kPadX, by + 6.0f),
                          D2D1::Point2F(width - kPadX, by + 6.0f), brush_border_.Get(), 1.0f);
        } else {
            float x = kPadX;
            if (blk.type == BlockType::BlockQuote) {
                rt_->FillRoundedRectangle(
                    D2D1::RoundedRect(D2D1::RectF(kPadX, by, kPadX + 3.0f, by + blk.height), 1.5f, 1.5f),
                    brush_accent_.Get());
                x += 12.0f;
            }
            if (blk.text_layout) {
                DrawSelectionHighlight(index, static_cast<int>(bi), blk.text_layout.Get(),
                                       static_cast<UINT32>(blk.plain_wtext.size()),
                                       x, by);
                rt_->DrawTextLayout(D2D1::Point2F(x, by), blk.text_layout.Get(), brush_text_.Get(),
                                    D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
            }
        }
    }

    // Error banner if failed
    if (msg.status == MessageStatus::Error && !msg.error_message.empty()) {
        float ey = top_y + entry.total_height - 52.0f - (msg.citations.empty() ? 0.f : 30.f);
        std::wstring werr = utf8::ToWide("错误：" + msg.error_message);
        rt_->DrawText(werr.c_str(), static_cast<UINT32>(werr.size()), fmt_small_.Get(),
                      D2D1::RectF(kPadX, ey, width - kPadX, ey + 24.0f), brush_danger_.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    // Web search citation chips
    if (!msg.citations.empty()) {
        float cy = top_y + entry.total_height - 52.0f;
        float cx = kPadX;
        for (size_t ci = 0; ci < std::min<size_t>(msg.citations.size(), 6); ++ci) {
            float cw = 96.0f;
            if (cx + cw > width - kPadX) break;
            D2D1_ROUNDED_RECT cr = D2D1::RoundedRect(D2D1::RectF(cx, cy, cx + cw, cy + 22.0f), 11.0f, 11.0f);
            rt_->FillRoundedRectangle(cr, brush_chip_bg_.Get());
            std::string label_utf8 = "[" + std::to_string(ci + 1) + "] " +
                (msg.citations[ci].title.empty() ? "来源" : utf8::TruncateCodePoints(msg.citations[ci].title, 6));
            std::wstring wlbl = utf8::ToWide(label_utf8);
            rt_->DrawText(wlbl.c_str(), static_cast<UINT32>(wlbl.size()), fmt_small_.Get(),
                          D2D1::RectF(cx + 6.0f, cy + 3.0f, cx + cw - 4.0f, cy + 20.0f),
                          brush_chip_text_.Get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
            cx += cw + 6.0f;
        }
    }

    // Footer: Copy, Regenerate, and Token usage
    float fy = top_y + entry.total_height - 22.0f;
    std::wstring copy_txt = !msg.content.empty() ? L"复制" : msg.status == MessageStatus::Aborted ? L"已停止" : L"";
    rt_->DrawText(copy_txt.c_str(), static_cast<UINT32>(copy_txt.size()), fmt_small_.Get(),
                  D2D1::RectF(kPadX, fy, kPadX + 44.0f, fy + 18.0f), brush_secondary_.Get());

    if (is_last_assistant && !is_streaming) {
        std::wstring regen_txt = L"重新生成";
        rt_->DrawText(regen_txt.c_str(), static_cast<UINT32>(regen_txt.size()), fmt_small_.Get(),
                      D2D1::RectF(kPadX + 52.0f, fy, kPadX + 114.0f, fy + 18.0f), brush_secondary_.Get());
    }

    if (msg.status == MessageStatus::Aborted && !msg.content.empty()) {
        rt_->DrawText(L"已停止", 3, fmt_small_.Get(), {kPadX+128,fy,width-kPadX,fy+18}, brush_secondary_.Get());
    } else if (msg.usage.total_tokens > 0) {
        std::wstring tok = std::to_wstring(msg.usage.total_tokens) + L" tokens";
        fmt_small_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
        rt_->DrawText(tok.c_str(), static_cast<UINT32>(tok.size()), fmt_small_.Get(),
                      D2D1::RectF(kPadX + 120.0f, fy, width - kPadX, fy + 18.0f), brush_secondary_.Get());
        fmt_small_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    } else if (is_last_assistant && is_streaming) {
        std::wstring gen = L"生成中...";
        fmt_small_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
        rt_->DrawText(gen.c_str(), static_cast<UINT32>(gen.size()), fmt_small_.Get(),
                      D2D1::RectF(kPadX + 120.0f, fy, width - kPadX, fy + 18.0f), brush_accent_.Get());
        fmt_small_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    }
}

bool ChatRenderer::Render(HWND hwnd,
                          const std::vector<Message>& messages,
                          bool is_streaming,
                          float& io_scroll_y,
                          float& out_total_height,
                          int scroll_to_msg_index, bool follow_tail) {
    if (!EnsureDeviceResources(hwnd)) return false;

    hit_targets_.clear();
    float cur_y = 14.0f;
    for (size_t i = 0; i < messages.size(); ++i) {
        float h = MeasureAndLayoutMessage(i, messages[i], viewport_w_, cur_y, hit_targets_,
                                           !is_streaming && i+1 == messages.size());
        cur_y += h + 14.0f;
    }
    // Keep bottom breathing room for the latest Q&A turn (like official clients) so a newly asked
    // question can align cleanly near the top of the viewport while the reply streams below.
    float effective_height = cur_y;
    if (messages.size() >= 2 &&
        messages[messages.size() - 2].role == MessageRole::User &&
        cache_.size() >= messages.size()) {
        float anchor_top = std::max(0.0f, cache_[messages.size() - 2].top_y - 12.0f);
        effective_height = std::max(cur_y, anchor_top + viewport_h_);
    }
    out_total_height = effective_height;

    if (scroll_to_msg_index >= 0 &&
        static_cast<size_t>(scroll_to_msg_index) < cache_.size()) {
        float target = std::max(0.0f, cache_[static_cast<size_t>(scroll_to_msg_index)].top_y - 12.0f);
        float max_scroll = std::max(0.0f, out_total_height - viewport_h_);
        io_scroll_y = std::clamp(target, 0.0f, max_scroll);
    } else {
        float max_scroll = std::max(0.0f, out_total_height - viewport_h_);
        io_scroll_y = follow_tail ? max_scroll : std::clamp(io_scroll_y, 0.0f, max_scroll);
    }
    float scroll_y = io_scroll_y;

    rt_->BeginDraw();
    rt_->Clear(ui::ToD2DColor(palette_.bg_window));

    if (!messages.empty()) {
        rt_->SetTransform(D2D1::Matrix3x2F::Translation(0.0f, -scroll_y));

        for (size_t i = 0; i < messages.size(); ++i) {
            auto& entry = cache_[i];
            // Keep nearby previews for reverse scrolling, but don't retain every decoded
            // image ever visited. A cache miss reloads only the visible row.
            if (!entry.thumbnails.empty() &&
                (entry.top_y + entry.total_height < scroll_y - 2 * viewport_h_ ||
                 entry.top_y > scroll_y + 3 * viewport_h_)) {
                for (auto& thumb : entry.thumbnails) {
                    if (!thumb.brush) continue;
                    thumb.brush.Reset();
                    thumb.attempted = false;
                }
            }
            if (entry.top_y + entry.total_height < scroll_y - 32.0f ||
                entry.top_y > scroll_y + viewport_h_ + 32.0f) continue;

            bool is_last = (i + 1 == messages.size());
            DrawMessage(i, messages[i], viewport_w_, entry.top_y, is_last, is_streaming);
        }

        rt_->SetTransform(D2D1::Matrix3x2F::Identity());

        // Subtle slim rounded scrollbar thumb when content exceeds viewport
        if (out_total_height > viewport_h_ + 2.0f) {
            float ratio = viewport_h_ / out_total_height;
            float thumb_h = std::max(28.0f, viewport_h_ * ratio);
            float max_scroll = std::max(1.0f, out_total_height - viewport_h_);
            float thumb_y = (scroll_y / max_scroll) * (viewport_h_ - thumb_h - 8.0f) + 4.0f;
            D2D1_ROUNDED_RECT sb = D2D1::RoundedRect(
                D2D1::RectF(viewport_w_ - 7.0f, thumb_y, viewport_w_ - 3.0f, thumb_y + thumb_h),
                2.0f, 2.0f);
            rt_->FillRoundedRectangle(sb, brush_border_.Get());
        }
    }

    HRESULT hr = rt_->EndDraw();
    if (FAILED(hr)) ReleaseDeviceResources();
    return SUCCEEDED(hr);
}

HitTarget ChatRenderer::HitTest(float dip_x, float dip_y, float scroll_y) const {
    float doc_y = dip_y + scroll_y;
    for (const auto& t : hit_targets_) {
        if (dip_x >= t.rect.left && dip_x <= t.rect.right &&
            doc_y >= t.rect.top && doc_y <= t.rect.bottom) {
            return t;
        }
    }
    return {};
}


bool ChatRenderer::CursorLess(const TextCursor& a, const TextCursor& b) noexcept {
    if (a.msg_index != b.msg_index) return a.msg_index < b.msg_index;
    if (a.block_index != b.block_index) return a.block_index < b.block_index;
    return a.text_pos < b.text_pos;
}

bool ChatRenderer::CursorEqual(const TextCursor& a, const TextCursor& b) noexcept {
    return a.valid == b.valid && a.msg_index == b.msg_index &&
           a.block_index == b.block_index && a.text_pos == b.text_pos;
}

void ChatRenderer::ClearSelection() {
    sel_anchor_ = {};
    sel_active_ = {};
}

bool ChatRenderer::HasSelection() const {
    return sel_anchor_.valid && sel_active_.valid && !CursorEqual(sel_anchor_, sel_active_);
}

ChatRenderer::TextCursor ChatRenderer::HitTestTextPosition(float dip_x, float dip_y, float scroll_y) const {
    constexpr float kPadX = 18.0f;
    float doc_y = dip_y + scroll_y;

    struct Candidate {
        size_t msg_idx = 0;
        int blk_idx = -1;
        IDWriteTextLayout* layout = nullptr;
        float draw_x = 0.0f;
        float draw_y = 0.0f;
        float height = 0.0f;
        float dist_y = 1e9f;
    };

    Candidate best{};
    bool found = false;

    for (size_t mi = 0; mi < cache_.size(); ++mi) {
        const auto& entry = cache_[mi];

        // 1. User message bubble (single text block)
        if (entry.user_bubble.right > entry.user_bubble.left && !entry.blocks.empty() && entry.blocks[0].text_layout) {
            float bx = entry.user_bubble.left;
            float dx = bx + 14.0f;
            float dy = entry.top_y + entry.blocks[0].top_offset;
            float h = entry.blocks[0].height;
            float dist = (doc_y < dy) ? (dy - doc_y) : ((doc_y > dy + h) ? (doc_y - (dy + h)) : 0.0f);
            if (!found || dist < best.dist_y) {
                best = {mi, 0, entry.blocks[0].text_layout.Get(), dx, dy, h, dist};
                found = true;
            }
            continue;
        }

        // 2. Expanded thinking block
        if (entry.thinking_layout && entry.thinking_body_h > 0.0f) {
            float dx = kPadX + 12.0f;
            float dy = entry.top_y + entry.thinking_header_h + 8.0f;
            float h = entry.thinking_body_h;
            float dist = (doc_y < dy) ? (dy - doc_y) : ((doc_y > dy + h) ? (doc_y - (dy + h)) : 0.0f);
            if (!found || dist < best.dist_y) {
                best = {mi, -2, entry.thinking_layout.Get(), dx, dy, h, dist};
                found = true;
            }
        }

        // 3. Assistant Markdown blocks
        for (size_t bi = 0; bi < entry.blocks.size(); ++bi) {
            const auto& blk = entry.blocks[bi];
            if (!blk.text_layout) continue;
            float dx = kPadX;
            float dy = entry.top_y + blk.top_offset;
            if (blk.type == BlockType::CodeBlock) {
                dx = kPadX + 12.0f;
                dy += 32.0f;
            } else if (blk.type == BlockType::BlockQuote) {
                dx = kPadX + 12.0f;
            }
            float h = std::max(16.0f, blk.height);
            float dist = (doc_y < dy) ? (dy - doc_y) : ((doc_y > dy + h) ? (doc_y - (dy + h)) : 0.0f);
            if (!found || dist < best.dist_y) {
                best = {mi, static_cast<int>(bi), blk.text_layout.Get(), dx, dy, h, dist};
                found = true;
            }
        }
    }

    if (!found || !best.layout) return {};

    BOOL is_trailing = FALSE;
    BOOL is_inside = FALSE;
    DWRITE_HIT_TEST_METRICS htm{};
    if (FAILED(best.layout->HitTestPoint(dip_x - best.draw_x, doc_y - best.draw_y,
                                         &is_trailing, &is_inside, &htm))) {
        return {};
    }
    UINT32 pos = htm.textPosition + (is_trailing ? htm.length : 0);
    return TextCursor{true, best.msg_idx, best.blk_idx, pos};
}

bool ChatRenderer::IsPointOverText(float dip_x, float dip_y, float scroll_y) const {
    constexpr float kPadX = 18.0f;
    float doc_y = dip_y + scroll_y;
    for (size_t mi = 0; mi < cache_.size(); ++mi) {
        const auto& entry = cache_[mi];
        if (doc_y < entry.top_y - 4.0f || doc_y > entry.top_y + entry.total_height + 4.0f) continue;

        auto test_layout = [&](IDWriteTextLayout* layout, float dx, float dy) -> bool {
            if (!layout) return false;
            BOOL is_trailing = FALSE, is_inside = FALSE;
            DWRITE_HIT_TEST_METRICS htm{};
            if (SUCCEEDED(layout->HitTestPoint(dip_x - dx, doc_y - dy, &is_trailing, &is_inside, &htm))) {
                return is_inside != FALSE;
            }
            return false;
        };

        if (entry.user_bubble.right > entry.user_bubble.left && !entry.blocks.empty()) {
            float bx = entry.user_bubble.left;
            if (test_layout(entry.blocks[0].text_layout.Get(), bx + 14.0f, entry.top_y + entry.blocks[0].top_offset)) return true;
        } else {
            if (entry.thinking_layout &&
                test_layout(entry.thinking_layout.Get(), kPadX + 12.0f, entry.top_y + entry.thinking_header_h + 8.0f)) {
                return true;
            }
            for (const auto& blk : entry.blocks) {
                if (!blk.text_layout) continue;
                float dx = kPadX;
                float dy = entry.top_y + blk.top_offset;
                if (blk.type == BlockType::CodeBlock) { dx += 12.0f; dy += 32.0f; }
                else if (blk.type == BlockType::BlockQuote) { dx += 12.0f; }
                if (test_layout(blk.text_layout.Get(), dx, dy)) return true;
            }
        }
    }
    return false;
}

bool ChatRenderer::BeginSelection(float dip_x, float dip_y, float scroll_y) {
    sel_anchor_ = HitTestTextPosition(dip_x, dip_y, scroll_y);
    sel_active_ = sel_anchor_;
    return sel_anchor_.valid;
}

void ChatRenderer::UpdateSelection(float dip_x, float dip_y, float scroll_y) {
    if (!sel_anchor_.valid) return;
    TextCursor cur = HitTestTextPosition(dip_x, dip_y, scroll_y);
    if (cur.valid) {
        sel_active_ = cur;
    }
}

void ChatRenderer::DrawSelectionHighlight(size_t msg_idx, int blk_idx, IDWriteTextLayout* layout,
                                          UINT32 text_len, float draw_x, float draw_y) {
    if (!HasSelection() || !layout || !brush_selection_ || text_len == 0) return;

    TextCursor s = CursorLess(sel_anchor_, sel_active_) ? sel_anchor_ : sel_active_;
    TextCursor e = CursorLess(sel_anchor_, sel_active_) ? sel_active_ : sel_anchor_;

    TextCursor blk_start{true, msg_idx, blk_idx, 0};
    TextCursor blk_end{true, msg_idx, blk_idx, text_len};
    if (CursorLess(e, blk_start) || CursorLess(blk_end, s)) return;

    UINT32 local_s = (s.msg_index == msg_idx && s.block_index == blk_idx) ? std::min(s.text_pos, text_len) : 0;
    UINT32 local_e = (e.msg_index == msg_idx && e.block_index == blk_idx) ? std::min(e.text_pos, text_len) : text_len;
    if (local_e <= local_s) return;

    UINT32 actual_count = 0;
    layout->HitTestTextRange(local_s, local_e - local_s, draw_x, draw_y, nullptr, 0, &actual_count);
    if (actual_count == 0) return;

    std::vector<DWRITE_HIT_TEST_METRICS> metrics(actual_count);
    if (SUCCEEDED(layout->HitTestTextRange(local_s, local_e - local_s, draw_x, draw_y,
                                           metrics.data(), actual_count, &actual_count))) {
        for (UINT32 i = 0; i < actual_count; ++i) {
            const auto& m = metrics[i];
            if (m.width <= 0.0f || m.height <= 0.0f) continue;
            rt_->FillRectangle(
                D2D1::RectF(m.left, m.top, m.left + m.width, m.top + m.height),
                brush_selection_.Get());
        }
    }
}

std::string ChatRenderer::GetSelectedTextUtf8() const {
    if (!HasSelection()) return {};
    TextCursor s = CursorLess(sel_anchor_, sel_active_) ? sel_anchor_ : sel_active_;
    TextCursor e = CursorLess(sel_anchor_, sel_active_) ? sel_active_ : sel_anchor_;

    std::wstring acc;
    auto append_slice = [&](size_t mi, int bi, const std::wstring& wtext,
                            const std::vector<std::pair<UINT32, std::string>>* math_map) {
        if (wtext.empty()) return;
        UINT32 len = static_cast<UINT32>(wtext.size());
        TextCursor bs{true, mi, bi, 0};
        TextCursor be{true, mi, bi, len};
        if (CursorLess(e, bs) || CursorLess(be, s)) return;

        UINT32 ls = (s.msg_index == mi && s.block_index == bi) ? std::min(s.text_pos, len) : 0;
        UINT32 le = (e.msg_index == mi && e.block_index == bi) ? std::min(e.text_pos, len) : len;
        if (le <= ls) return;

        if (!acc.empty()) acc.push_back(L'\n');
        for (UINT32 p = ls; p < le; ++p) {
            if (wtext[p] == L'\uFFFC' && math_map) {
                bool replaced = false;
                for (const auto& [mp, latex] : *math_map) {
                    if (mp == p) {
                        acc.append(utf8::ToWide(latex));
                        replaced = true;
                        break;
                    }
                }
                if (!replaced) acc.push_back(L' ');
            } else {
                acc.push_back(wtext[p]);
            }
        }
    };

    for (size_t mi = s.msg_index; mi <= e.msg_index && mi < cache_.size(); ++mi) {
        const auto& entry = cache_[mi];
        if (!entry.thinking_wtext.empty()) {
            append_slice(mi, -2, entry.thinking_wtext, nullptr);
        }
        for (size_t bi = 0; bi < entry.blocks.size(); ++bi) {
            append_slice(mi, static_cast<int>(bi), entry.blocks[bi].plain_wtext,
                         &entry.blocks[bi].inline_math_latex);
        }
    }
    return utf8::FromWide(acc);
}

}  // namespace flashask::render

#endif
