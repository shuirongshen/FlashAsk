#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace flashask::render {

enum class MathNodeType {
    Row,        // Horizontal sequence of child nodes
    Text,       // Text run (variable, number, operator, symbol, upright text)
    Fraction,   // Vertical stacked fraction: num / den
    Sqrt,       // Radical with optional nth-root index
    Script,     // Base with optional subscript and/or superscript
    Delimited,  // Auto-sizing delimiters: \left( ... \right), \left[ ... \right], etc.
    Matrix,     // 2D grid (pmatrix, bmatrix, vmatrix, cases, aligned, array)
    Accent      // Overline, underline, hat, bar, vec, tilde, dot, ddot
};

enum class MathTextStyle {
    Italic,     // Math variables (x, y, u, v, e, ...)
    Upright,    // Digits, function names (sin, cos, ln, dx), \text{...}
    Bold,       // \mathbf{...}, \boldsymbol{...}
    Operator,   // Binary/relational operators (=, +, -, ×, ·, ≤, ≥, →) with extra horizontal spacing
    LargeOp,    // Tall operators (∫, ∮, ∑, ∏)
    Space       // Thin/medium/quad horizontal whitespace
};

enum class MathAccentKind {
    Overline,
    Underline,
    Hat,
    Bar,
    Vec,
    Tilde,
    Dot,
    Ddot
};

struct MathNode {
    MathNodeType type = MathNodeType::Row;

    // For Text:
    std::string text;
    MathTextStyle style = MathTextStyle::Upright;
    float space_em = 0.0f;  // Used when style == MathTextStyle::Space

    // For Row:
    std::vector<MathNode> children;

    // For Fraction (num/den), Sqrt (index/body), Script (base/sub/sup), Delimited (body), Accent (body):
    std::unique_ptr<MathNode> first;
    std::unique_ptr<MathNode> second;
    std::unique_ptr<MathNode> third;

    // For Script:
    bool limits_above_below = false;  // True for \sum, \prod, \lim, \max, \min in display mode

    // For Delimited & Matrix:
    std::string left_delim;   // "(", "[", "{", "|", "||", "." (invisible)
    std::string right_delim;  // ")", "]", "}", "|", "||", "." (invisible)

    // For Matrix:
    std::vector<std::vector<MathNode>> rows;

    // For Accent:
    MathAccentKind accent = MathAccentKind::Overline;

    // Deep-copy helpers
    MathNode() = default;
    MathNode(MathNode&&) noexcept = default;
    MathNode& operator=(MathNode&&) noexcept = default;
    MathNode(const MathNode& other);
    MathNode& operator=(const MathNode& other);
};

// Parses a LaTeX math expression into a structured 2D AST for native Direct2D typesetting.
MathNode ParseLatexMath(std::string_view latex);

// Returns true if the parsed AST contains 2D structural constructs (fractions, roots, scripts,
// large operators, matrices, accents, or auto-sized delimiters) that benefit from 2D rendering.
bool Needs2DMathLayout(const MathNode& node);

}  // namespace flashask::render
