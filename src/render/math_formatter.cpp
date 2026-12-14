#include "render/math_formatter.h"

#include <cctype>
#include <unordered_map>

namespace flashask::render {

namespace {

const std::unordered_map<std::string_view, std::string_view>& SymbolMap() {
    static const std::unordered_map<std::string_view, std::string_view> kMap = {
        // Greek lowercase
        {"alpha", "α"}, {"beta", "β"}, {"gamma", "γ"}, {"delta", "δ"},
        {"epsilon", "ε"}, {"varepsilon", "ε"}, {"zeta", "ζ"}, {"eta", "η"},
        {"theta", "θ"}, {"vartheta", "ϑ"}, {"iota", "ι"}, {"kappa", "κ"},
        {"lambda", "λ"}, {"mu", "μ"}, {"nu", "ν"}, {"xi", "ξ"},
        {"pi", "π"}, {"varpi", "ϖ"}, {"rho", "ρ"}, {"sigma", "σ"},
        {"tau", "τ"}, {"upsilon", "υ"}, {"phi", "φ"}, {"varphi", "φ"},
        {"chi", "χ"}, {"psi", "ψ"}, {"omega", "ω"},
        // Greek uppercase
        {"Gamma", "Γ"}, {"Delta", "Δ"}, {"Theta", "Θ"}, {"Lambda", "Λ"},
        {"Xi", "Ξ"}, {"Pi", "Π"}, {"Sigma", "Σ"}, {"Upsilon", "Υ"},
        {"Phi", "Φ"}, {"Psi", "Ψ"}, {"Omega", "Ω"},
        // Operators & relations
        {"times", "×"}, {"cdot", "·"}, {"div", "÷"}, {"pm", "±"}, {"mp", "∓"},
        {"le", "≤"}, {"leq", "≤"}, {"ge", "≥"}, {"geq", "≥"}, {"neq", "≠"}, {"ne", "≠"},
        {"approx", "≈"}, {"equiv", "≡"}, {"sim", "∼"}, {"simeq", "≃"}, {"propto", "∝"},
        {"infty", "∞"}, {"partial", "∂"}, {"nabla", "∇"}, {"forall", "∀"}, {"exists", "∃"},
        {"in", "∈"}, {"notin", "∉"}, {"subset", "⊂"}, {"subseteq", "⊆"},
        {"supset", "⊃"}, {"supseteq", "⊇"}, {"cup", "∪"}, {"cap", "∩"}, {"emptyset", "∅"},
        {"sum", "∑"}, {"prod", "∏"}, {"int", "∫"}, {"iint", "∬"}, {"oint", "∮"},
        {"to", "→"}, {"rightarrow", "→"}, {"leftarrow", "←"}, {"leftrightarrow", "↔"},
        {"Rightarrow", "⇒"}, {"Leftarrow", "⇐"}, {"Leftrightarrow", "⇔"}, {"iff", "⇔"},
        {"implies", "⇒"}, {"mapsto", "↦"}, {"ldots", "…"}, {"cdots", "⋯"}, {"dots", "…"},
        {"angle", "∠"}, {"perp", "⊥"}, {"parallel", "∥"}, {"degree", "°"},
        {"neg", "¬"}, {"land", "∧"}, {"lor", "∨"}, {"oplus", "⊕"}, {"otimes", "⊗"},
        // Spacing commands
        {"quad", "  "}, {"qquad", "    "}, {",", " "}, {";", " "}, {"!", ""},
        {"left", ""}, {"right", ""}, {"big", ""}, {"Big", ""}, {"displaystyle", ""}
    };
    return kMap;
}

std::string ToSuperscript(std::string_view s, bool& all_converted) {
    static const std::unordered_map<char, std::string_view> kSup = {
        {'0', "⁰"}, {'1', "¹"}, {'2', "²"}, {'3', "³"}, {'4', "⁴"},
        {'5', "⁵"}, {'6', "⁶"}, {'7', "⁷"}, {'8', "⁸"}, {'9', "⁹"},
        {'+', "⁺"}, {'-', "⁻"}, {'=', "⁼"}, {'(', "⁽"}, {')', "⁾"},
        {'n', "ⁿ"}, {'i', "ⁱ"}, {'x', "ˣ"}, {'y', "ʸ"}, {'a', "ᵃ"},
        {'b', "ᵇ"}, {'c', "ᶜ"}, {'d', "ᵈ"}, {'e', "ᵉ"}, {'k', "ᵏ"},
        {'m', "ᵐ"}, {'t', "ᵗ"}
    };
    std::string out;
    all_converted = true;
    for (char c : s) {
        auto it = kSup.find(c);
        if (it != kSup.end()) {
            out.append(it->second);
        } else {
            all_converted = false;
            return {};
        }
    }
    return out;
}

std::string ToSubscript(std::string_view s, bool& all_converted) {
    static const std::unordered_map<char, std::string_view> kSub = {
        {'0', "₀"}, {'1', "₁"}, {'2', "₂"}, {'3', "₃"}, {'4', "₄"},
        {'5', "₅"}, {'6', "₆"}, {'7', "₇"}, {'8', "₈"}, {'9', "₉"},
        {'+', "₊"}, {'-', "₋"}, {'=', "₌"}, {'(', "₍"}, {')', "₎"},
        {'a', "ₐ"}, {'e', "ₑ"}, {'i', "ᵢ"}, {'j', "ⱼ"}, {'k', "ₖ"},
        {'m', "ₘ"}, {'n', "ₙ"}, {'o', "ₒ"}, {'p', "ₚ"}, {'r', "ᵣ"},
        {'s', "ₛ"}, {'t', "ₜ"}, {'u', "ᵤ"}, {'v', "ᵥ"}, {'x', "ₓ"}
    };
    std::string out;
    all_converted = true;
    for (char c : s) {
        auto it = kSub.find(c);
        if (it != kSub.end()) {
            out.append(it->second);
        } else {
            all_converted = false;
            return {};
        }
    }
    return out;
}

std::string ReadGroup(std::string_view s, size_t& pos) {
    while (pos < s.size() && s[pos] == ' ') ++pos;
    if (pos >= s.size()) return {};
    if (s[pos] == '{') {
        ++pos;
        int depth = 1;
        size_t start = pos;
        while (pos < s.size() && depth > 0) {
            if (s[pos] == '\\' && pos + 1 < s.size()) {
                pos += 2;
                continue;
            }
            if (s[pos] == '{') ++depth;
            else if (s[pos] == '}') --depth;
            if (depth > 0) ++pos;
        }
        std::string inner(s.substr(start, pos - start));
        if (pos < s.size() && s[pos] == '}') ++pos;
        return inner;
    }
    return std::string(1, s[pos++]);
}

std::string MapBlackboard(std::string_view arg) {
    if (arg == "R") return "ℝ";
    if (arg == "N") return "ℕ";
    if (arg == "Z") return "ℤ";
    if (arg == "Q") return "ℚ";
    if (arg == "C") return "ℂ";
    if (arg == "E") return "𝔼";
    if (arg == "P") return "ℙ";
    return std::string(arg);
}

}  // namespace

static FormattedMath FormatGroup(std::string_view latex, unsigned depth) {
    if (depth >= 48) return {std::string(latex), true};
    FormattedMath result;
    std::string out;
    out.reserve(latex.size() * 2);

    size_t i = 0;
    while (i < latex.size()) {
        char c = latex[i];
        if (c == '\\') {
            ++i;
            if (i >= latex.size()) break;

            // Escaped punctuation (e.g., \{, \}, \%, \,)
            if (!std::isalpha(static_cast<unsigned char>(latex[i]))) {
                std::string_view sym(&latex[i], 1);
                ++i;
                if (sym == "\\" ) {
                    out.push_back('\n');
                } else {
                    auto it = SymbolMap().find(sym);
                    if (it != SymbolMap().end()) out.append(it->second);
                    else out.append(sym);
                }
                continue;
            }

            size_t cmd_start = i;
            while (i < latex.size() && std::isalpha(static_cast<unsigned char>(latex[i]))) {
                ++i;
            }
            std::string_view cmd = latex.substr(cmd_start, i - cmd_start);

            if (cmd == "frac" || cmd == "dfrac" || cmd == "tfrac") {
                std::string num = FormatGroup(ReadGroup(latex, i), depth + 1).display_text;
                std::string den = FormatGroup(ReadGroup(latex, i), depth + 1).display_text;
                bool wrap_num = num.find(' ') != std::string::npos || num.find('+') != std::string::npos || num.find('-') != std::string::npos;
                bool wrap_den = den.find(' ') != std::string::npos || den.find('+') != std::string::npos || den.find('-') != std::string::npos;
                if (wrap_num) out.push_back('(');
                out.append(num);
                if (wrap_num) out.push_back(')');
                out.push_back('/');
                if (wrap_den) out.push_back('(');
                out.append(den);
                if (wrap_den) out.push_back(')');
                continue;
            }
            if (cmd == "sqrt") {
                // Optional [n] root index
                if (i < latex.size() && latex[i] == '[') {
                    ++i;
                    size_t rstart = i;
                    while (i < latex.size() && latex[i] != ']') ++i;
                    std::string_view root = latex.substr(rstart, i - rstart);
                    if (i < latex.size()) ++i;
                    bool ok = false;
                    std::string sup = ToSuperscript(root, ok);
                    out.append(ok ? sup : std::string(root));
                }
                std::string arg = FormatGroup(ReadGroup(latex, i), depth + 1).display_text;
                out.append("√(");
                out.append(arg);
                out.push_back(')');
                continue;
            }
            if (cmd == "text" || cmd == "mathrm" || cmd == "mathbf" || cmd == "mathit" || cmd == "operatorname") {
                out.append(ReadGroup(latex, i));
                continue;
            }
            if (cmd == "mathbb") {
                out.append(MapBlackboard(ReadGroup(latex, i)));
                continue;
            }
            if (cmd == "begin" || cmd == "end") {
                std::string env = ReadGroup(latex, i);
                result.is_fallback = true;
                if (cmd == "begin") {
                    out.append("[" + env + "]\n");
                }
                continue;
            }

            auto it = SymbolMap().find(cmd);
            if (it != SymbolMap().end()) {
                out.append(it->second);
            } else {
                // Common functions: sin, cos, log, lim, max, min, exp, det
                out.append(cmd);
            }
        } else if (c == '^' || c == '_') {
            ++i;
            std::string grp = ReadGroup(latex, i);
            std::string formatted = FormatGroup(grp, depth + 1).display_text;
            bool ok = false;
            std::string converted = (c == '^') ? ToSuperscript(formatted, ok) : ToSubscript(formatted, ok);
            if (ok && !converted.empty()) {
                out.append(converted);
            } else {
                out.push_back(c);
                if (formatted.size() > 1) out.push_back('(');
                out.append(formatted);
                if (formatted.size() > 1) out.push_back(')');
            }
        } else if (c == '{' || c == '}') {
            ++i;
        } else {
            out.push_back(c);
            ++i;
        }
    }

    result.display_text = std::move(out);
    return result;
}

FormattedMath FormatLatexToUnicode(std::string_view latex) {
    return FormatGroup(latex, 0);
}

}  // namespace flashask::render
