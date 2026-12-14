#pragma once

#include <string>
#include <string_view>

namespace flashask::render {

struct FormattedMath {
    std::string display_text;   // Clean Unicode math representation for DirectWrite
    bool is_fallback = false;   // True if complex TeX constructs (e.g. \begin{matrix}) remain simplified
};

// Converts LaTeX math expressions (inline or block) into readable Unicode mathematical typography.
// Handles Greek letters, operators, relations, arrows, superscripts/subscripts, \frac, \sqrt,
// \mathbb, \text, and common calculus/algebra symbols without executing any script or browser engine.
FormattedMath FormatLatexToUnicode(std::string_view latex);

}  // namespace flashask::render
