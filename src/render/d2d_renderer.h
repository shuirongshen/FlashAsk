#pragma once

#ifdef _WIN32

#include "platform/win_raii.h"
#include "render/markdown_parser.h"
#include "render/math_layout.h"
#include "storage/models.h"
#include "ui/theme.h"

#include <d2d1.h>
#include <dwrite.h>
#include <windows.h>

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace flashask::render {

enum class HitActionType {
    None,
    ToggleThinking,
    CopyCode,
    CopyMessage,
    Regenerate,
    OpenUrl,
    OpenImage
};

struct HitTarget {
    D2D1_RECT_F rect{};  // Document-space coordinates (before scroll_y offset)
    HitActionType action = HitActionType::None;
    size_t message_index = 0;
    std::string payload;  // Code text, message text, or safe http/https URL
    size_t image_index = 0;
};

// Measured 2D mathematical box tree (coordinates relative to own top-left/baseline).
struct MeasuredMathBox {
    MathNodeType kind = MathNodeType::Text;
    float width = 0.0f;
    float ascent = 0.0f;   // Distance above baseline
    float descent = 0.0f;  // Distance below baseline
    float font_size = 14.0f;

    // For Text leaves:
    platform::ComPtr<IDWriteTextLayout> text_layout;
    float text_offset_x = 0.0f;
    float text_offset_y = 0.0f;  // Relative to baseline

    // For Fraction:
    float frac_bar_y = 0.0f;  // Relative to baseline (negative = above baseline)

    // For Sqrt:
    float radical_w = 0.0f;
    float radical_top_y = 0.0f;  // Relative to baseline

    // For Delimited / Matrix:
    std::string left_delim;
    std::string right_delim;
    float left_delim_w = 0.0f;
    float right_delim_w = 0.0f;

    // For Accent:
    MathAccentKind accent = MathAccentKind::Overline;

    struct ChildPlacement {
        float dx = 0.0f;
        float dy = 0.0f;  // Baseline offset relative to parent's baseline
        std::unique_ptr<MeasuredMathBox> box;
    };
    std::vector<ChildPlacement> children;
};

// Direct2D + DirectWrite chat viewport renderer with native 2D mathematical typesetting.
// - Incremental per-message layout caching (only relayouts dirty/streaming messages or on resize).
// - Viewport virtualization: skips drawing messages completely outside [scroll_y, scroll_y + height].
// - Native 2D LaTeX math engine for both block ($$...$$) and inline ($...$) formulas.
// - Releases GPU render target & brushes on ReleaseDeviceResources() when window is hidden.
class ChatRenderer {
public:
    ChatRenderer() = default;
    ~ChatRenderer();

    ChatRenderer(const ChatRenderer&) = delete;
    ChatRenderer& operator=(const ChatRenderer&) = delete;

    bool InitializeFactories();
    void ReleaseDeviceResources();

    void SetTheme(const ui::ThemePalette& palette);
    void Resize(HWND hwnd, UINT width_px, UINT height_px, float dpi_scale);

    // Recomputes layout for dirty messages and renders the visible viewport.
    void Render(HWND hwnd,
                const std::vector<Message>& messages,
                bool is_streaming,
                float& io_scroll_y,
                float& out_total_height,
                int scroll_to_msg_index = -1);

    // Hit-tests a DIP coordinate (relative to chat viewport top-left) with current scroll_y.
    HitTarget HitTest(float dip_x, float dip_y, float scroll_y) const;

    void InvalidateLayout();

    // Partial text drag-selection & copy (zero extra RAM overhead).
    bool BeginSelection(float dip_x, float dip_y, float scroll_y);
    void UpdateSelection(float dip_x, float dip_y, float scroll_y);
    void ClearSelection();
    bool HasSelection() const;
    bool IsPointOverText(float dip_x, float dip_y, float scroll_y) const;
    std::string GetSelectedTextUtf8() const;

    // Public for MathInlineObject callback
    void DrawMathBox(const MeasuredMathBox& box, float x, float baseline_y);
    ID2D1HwndRenderTarget* RenderTarget() const noexcept { return rt_.Get(); }

private:
    bool EnsureDeviceResources(HWND hwnd);
    void DrawEmptyState(float width, float height);
    float MeasureAndLayoutMessage(size_t index, const Message& msg, float width, float top_y,
                                  std::vector<HitTarget>& targets);
    void DrawMessage(size_t index, const Message& msg, float width, float top_y,
                     bool is_last_assistant, bool is_streaming);

    IDWriteTextFormat* GetMathTextFormat(bool is_cjk, DWRITE_FONT_WEIGHT weight,
                                         DWRITE_FONT_STYLE style, float font_size);
    std::unique_ptr<MeasuredMathBox> MeasureMathNode(const MathNode& node, float font_size,
                                                     bool display_style);
    void DrawStretchedDelimiter(const std::string& delim, float x, float top_y, float bottom_y,
                                float width);
    platform::ComPtr<ID2D1Bitmap> CreateThumbnailFromBase64(std::string_view b64, UINT max_w, UINT max_h);

    struct TextCursor {
        bool valid = false;
        size_t msg_index = 0;
        int block_index = -1;  // -2 = thinking block, >= 0 = blocks[block_index]
        UINT32 text_pos = 0;
    };

    TextCursor HitTestTextPosition(float dip_x, float dip_y, float scroll_y) const;
    void DrawSelectionHighlight(size_t msg_idx, int blk_idx, IDWriteTextLayout* layout,
                                UINT32 text_len, float draw_x, float draw_y);
    static bool CursorLess(const TextCursor& a, const TextCursor& b) noexcept;
    static bool CursorEqual(const TextCursor& a, const TextCursor& b) noexcept;

    struct CachedBlockLayout {
        BlockType type = BlockType::Paragraph;
        float top_offset = 0.0f;
        float height = 0.0f;
        platform::ComPtr<IDWriteTextLayout> text_layout;
        std::wstring plain_wtext;
        std::vector<std::pair<UINT32, std::string>> inline_math_latex;
        std::unique_ptr<MeasuredMathBox> math_box;  // For BlockType::MathBlock
        std::string language;
        std::string raw_text;
        std::vector<std::vector<std::string>> table_rows;
        std::vector<InlineSpan> spans;
    };

    struct MessageLayoutCache {
        int64_t msg_id = 0;
        size_t content_hash = 0;
        size_t reasoning_hash = 0;
        bool thinking_expanded = false;
        float cached_width = 0.0f;
        float top_y = 0.0f;
        float total_height = 0.0f;
        float thinking_header_h = 0.0f;
        float thinking_body_h = 0.0f;
        platform::ComPtr<IDWriteTextLayout> thinking_layout;
        std::wstring thinking_wtext;
        std::vector<platform::ComPtr<ID2D1Bitmap>> thumb_bitmaps;
        std::vector<bool> thumb_attempted;
        float user_bubble_w = 0.0f;
        float user_bubble_h = 0.0f;
        std::vector<CachedBlockLayout> blocks;
    };

    platform::ComPtr<ID2D1Factory> d2d_factory_;
    platform::ComPtr<IDWriteFactory> dwrite_factory_;
    platform::ComPtr<ID2D1HwndRenderTarget> rt_;

    platform::ComPtr<IDWriteTextFormat> fmt_body_;
    platform::ComPtr<IDWriteTextFormat> fmt_small_;
    platform::ComPtr<IDWriteTextFormat> fmt_code_;
    platform::ComPtr<IDWriteTextFormat> fmt_heading1_;
    platform::ComPtr<IDWriteTextFormat> fmt_heading2_;
    platform::ComPtr<IDWriteTextFormat> fmt_math_;
    std::unordered_map<uint64_t, platform::ComPtr<IDWriteTextFormat>> math_fmt_cache_;

    platform::ComPtr<ID2D1SolidColorBrush> brush_text_;
    platform::ComPtr<ID2D1SolidColorBrush> brush_secondary_;
    platform::ComPtr<ID2D1SolidColorBrush> brush_thinking_text_;
    platform::ComPtr<ID2D1SolidColorBrush> brush_accent_;
    platform::ComPtr<ID2D1SolidColorBrush> brush_user_bg_;
    platform::ComPtr<ID2D1SolidColorBrush> brush_code_bg_;
    platform::ComPtr<ID2D1SolidColorBrush> brush_thinking_bg_;
    platform::ComPtr<ID2D1SolidColorBrush> brush_border_;
    platform::ComPtr<ID2D1SolidColorBrush> brush_chip_bg_;
    platform::ComPtr<ID2D1SolidColorBrush> brush_chip_text_;
    platform::ComPtr<ID2D1SolidColorBrush> brush_danger_;
    platform::ComPtr<ID2D1SolidColorBrush> brush_selection_;

    ui::ThemePalette palette_ = ui::LightPalette();
    float dpi_scale_ = 1.0f;
    float viewport_w_ = 640.0f;
    float viewport_h_ = 320.0f;
    std::vector<MessageLayoutCache> cache_;
    std::vector<HitTarget> hit_targets_;
    TextCursor sel_anchor_{};
    TextCursor sel_active_{};
};

}  // namespace flashask::render

#endif
