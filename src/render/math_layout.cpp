#include "render/math_layout.h"

#include <algorithm>
#include <cctype>
#include <unordered_map>
#include <unordered_set>

namespace flashask::render {

MathNode::MathNode(const MathNode& other)
    : type(other.type),
      text(other.text),
      style(other.style),
      space_em(other.space_em),
      children(other.children),
      first(other.first ? std::make_unique<MathNode>(*other.first) : nullptr),
      second(other.second ? std::make_unique<MathNode>(*other.second) : nullptr),
      third(other.third ? std::make_unique<MathNode>(*other.third) : nullptr),
      limits_above_below(other.limits_above_below),
      left_delim(other.left_delim),
      right_delim(other.right_delim),
      rows(other.rows),
      accent(other.accent) {}

MathNode& MathNode::operator=(const MathNode& other) {
    if (this == &other) return *this;
    type = other.type;
    text = other.text;
    style = other.style;
    space_em = other.space_em;
    children = other.children;
    first = other.first ? std::make_unique<MathNode>(*other.first) : nullptr;
    second = other.second ? std::make_unique<MathNode>(*other.second) : nullptr;
    third = other.third ? std::make_unique<MathNode>(*other.third) : nullptr;
    limits_above_below = other.limits_above_below;
    left_delim = other.left_delim;
    right_delim = other.right_delim;
    rows = other.rows;
    accent = other.accent;
    return *this;
}

namespace {

MathNode MakeText(std::string s, MathTextStyle style) {
    MathNode n;
    n.type = MathNodeType::Text;
    n.text = std::move(s);
    n.style = style;
    return n;
}

MathNode MakeSpace(float em) {
    MathNode n;
    n.type = MathNodeType::Text;
    n.style = MathTextStyle::Space;
    n.space_em = em;
    return n;
}

const std::unordered_map<std::string, std::string>& SymbolMap() {
    static const std::unordered_map<std::string, std::string> kMap = {
        // Greek lowercase
        {"alpha", "α"}, {"beta", "β"}, {"gamma", "γ"}, {"delta", "δ"},
        {"epsilon", "ϵ"}, {"varepsilon", "ε"}, {"zeta", "ζ"}, {"eta", "η"},
        {"theta", "θ"}, {"vartheta", "ϑ"}, {"iota", "ι"}, {"kappa", "κ"},
        {"lambda", "λ"}, {"mu", "μ"}, {"nu", "ν"}, {"xi", "ξ"},
        {"pi", "π"}, {"varpi", "ϖ"}, {"rho", "ρ"}, {"varrho", "ϱ"},
        {"sigma", "σ"}, {"varsigma", "ς"}, {"tau", "τ"}, {"upsilon", "υ"},
        {"phi", "ϕ"}, {"varphi", "φ"}, {"chi", "χ"}, {"psi", "ψ"}, {"omega", "ω"},
        // Greek uppercase
        {"Gamma", "Γ"}, {"Delta", "Δ"}, {"Theta", "Θ"}, {"Lambda", "Λ"},
        {"Xi", "Ξ"}, {"Pi", "Π"}, {"Sigma", "Σ"}, {"Upsilon", "Υ"},
        {"Phi", "Φ"}, {"Psi", "Ψ"}, {"Omega", "Ω"},
        // Symbols & constants
        {"infty", "∞"}, {"partial", "∂"}, {"nabla", "∇"}, {"hbar", "ℏ"},
        {"ell", "ℓ"}, {"Re", "ℜ"}, {"Im", "ℑ"}, {"aleph", "ℵ"},
        {"emptyset", "∅"}, {"varnothing", "∅"}, {"forall", "∀"}, {"exists", "∃"},
        {"neg", "¬"}, {"lnot", "¬"}, {"angle", "∠"}, {"triangle", "△"},
        {"therefore", "∴"}, {"because", "∵"}, {"degree", "°"},
        {"cdots", "⋯"}, {"ldots", "…"}, {"dots", "…"}, {"vdots", "⋮"}, {"ddots", "⋱"},
        {"prime", "′"}, {"circ", "∘"}, {"bullet", "•"}, {"star", "⋆"}
    };
    return kMap;
}

const std::unordered_map<std::string, std::string>& OperatorSymbolMap() {
    static const std::unordered_map<std::string, std::string> kMap = {
        {"pm", "±"}, {"mp", "∓"}, {"times", "×"}, {"cdot", "·"}, {"div", "÷"},
        {"le", "≤"}, {"leq", "≤"}, {"ge", "≥"}, {"geq", "≥"},
        {"ne", "≠"}, {"neq", "≠"}, {"approx", "≈"}, {"equiv", "≡"},
        {"sim", "∼"}, {"simeq", "≃"}, {"cong", "≅"}, {"propto", "∝"},
        {"ll", "≪"}, {"gg", "≫"}, {"perp", "⊥"}, {"parallel", "∥"},
        {"to", "→"}, {"rightarrow", "→"}, {"leftarrow", "←"}, {"leftrightarrow", "↔"},
        {"Rightarrow", "⇒"}, {"Leftarrow", "⇐"}, {"Leftrightarrow", "⇔"},
        {"iff", "⇔"}, {"implies", "⇒"}, {"mapsto", "↦"},
        {"in", "∈"}, {"notin", "∉"}, {"ni", "∋"},
        {"subset", "⊂"}, {"subseteq", "⊆"}, {"supset", "⊃"}, {"supseteq", "⊇"},
        {"cup", "∪"}, {"cap", "∩"}, {"setminus", "∖"},
        {"land", "∧"}, {"lor", "∨"}, {"wedge", "∧"}, {"vee", "∨"},
        {"oplus", "⊕"}, {"otimes", "⊗"}, {"mid", "|"}
    };
    return kMap;
}

const std::unordered_map<std::string, std::pair<std::string, bool>>& LargeOpMap() {
    // {symbol, limits_above_below}
    static const std::unordered_map<std::string, std::pair<std::string, bool>> kMap = {
        {"int", {"∫", false}},
        {"iint", {"∬", false}},
        {"iiint", {"∭", false}},
        {"oint", {"∮", false}},
        {"sum", {"∑", true}},
        {"prod", {"∏", true}},
        {"coprod", {"∐", true}},
        {"bigcup", {"⋃", true}},
        {"bigcap", {"⋂", true}},
        {"bigoplus", {"⨁", true}},
        {"bigotimes", {"⨂", true}}
    };
    return kMap;
}

const std::unordered_set<std::string>& FunctionNames() {
    static const std::unordered_set<std::string> kFuncs = {
        "sin", "cos", "tan", "cot", "sec", "csc",
        "arcsin", "arccos", "arctan", "sinh", "cosh", "tanh", "coth",
        "ln", "log", "exp", "det", "dim", "gcd", "lcm", "arg", "deg", "ker",
        "Pr", "hom", "mod", "bmod", "pmod"
    };
    return kFuncs;
}

const std::unordered_set<std::string>& LimitFunctionNames() {
    static const std::unordered_set<std::string> kLimitFuncs = {
        "lim", "limsup", "liminf", "max", "min", "sup", "inf", "argmax", "argmin"
    };
    return kLimitFuncs;
}

std::string MapBlackboardBold(std::string_view s) {
    std::string out;
    for (char c : s) {
        switch (c) {
            case 'R': out += "ℝ"; break;
            case 'N': out += "ℕ"; break;
            case 'Z': out += "ℤ"; break;
            case 'Q': out += "ℚ"; break;
            case 'C': out += "ℂ"; break;
            case 'E': out += "𝔼"; break;
            case 'P': out += "ℙ"; break;
            case 'H': out += "ℍ"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

class LatexParser {
public:
    explicit LatexParser(std::string_view src) : src_(src) {}

    MathNode ParseExpression(const std::string& stop_cmd = {}, bool stop_on_cell = false) {
        MathNode row;
        row.type = MathNodeType::Row;
        if (depth_ >= kMaxDepth) return row;
        struct DepthGuard {
            int& d;
            DepthGuard(int& v) : d(v) { ++d; }
            ~DepthGuard() { --d; }
        } guard(depth_);

        while (pos_ < src_.size()) {
            SkipSpaces();
            if (pos_ >= src_.size()) break;
            const size_t loop_start_pos = pos_;

            char c = src_[pos_];
            if (c == '}') break;
            if (stop_on_cell && c == '&') break;
            if (stop_on_cell && c == '\\' && pos_ + 1 < src_.size() && src_[pos_ + 1] == '\\') break;

            // Check stop command (\right or \end)
            if (c == '\\' && !stop_cmd.empty()) {
                size_t save = pos_;
                std::string cmd = PeekCommand();
                if (cmd == stop_cmd) {
                    pos_ = save;
                    break;
                }
            }

            MathNode atom = ParseAtom();

            // Attach optional subscripts/superscripts (_ and ^)
            std::unique_ptr<MathNode> sub;
            std::unique_ptr<MathNode> sup;
            bool has_script = false;
            while (pos_ < src_.size()) {
                SkipSpaces();
                if (pos_ >= src_.size()) break;
                if (src_[pos_] == '_' && !sub) {
                    ++pos_;
                    sub = std::make_unique<MathNode>(ParseArg());
                    has_script = true;
                } else if (src_[pos_] == '^' && !sup) {
                    ++pos_;
                    sup = std::make_unique<MathNode>(ParseArg());
                    has_script = true;
                } else if (src_[pos_] == '\'') {
                    // Prime shorthand: f', f''
                    std::string primes;
                    while (pos_ < src_.size() && src_[pos_] == '\'') {
                        primes += "′";
                        ++pos_;
                    }
                    if (!sup) {
                        sup = std::make_unique<MathNode>(MakeText(primes, MathTextStyle::Upright));
                        has_script = true;
                    } else {
                        row.children.push_back(MakeText(primes, MathTextStyle::Upright));
                    }
                } else {
                    break;
                }
            }

            if (has_script) {
                MathNode sc;
                sc.type = MathNodeType::Script;
                sc.limits_above_below = atom.limits_above_below;
                sc.first = std::make_unique<MathNode>(std::move(atom));
                sc.second = std::move(sub);
                sc.third = std::move(sup);
                row.children.push_back(std::move(sc));
            } else {
                row.children.push_back(std::move(atom));
            }
            if (pos_ == loop_start_pos) {
                ++pos_;  // Guaranteed forward progress on malformed/incomplete streaming LaTeX
            }
        }

        if (row.children.size() == 1) {
            return std::move(row.children[0]);
        }
        return row;
    }

private:
    void SkipSpaces() {
        while (pos_ < src_.size() &&
               (src_[pos_] == ' ' || src_[pos_] == '\t' || src_[pos_] == '\r' || src_[pos_] == '\n')) {
            ++pos_;
        }
    }

    std::string PeekCommand() const {
        if (pos_ >= src_.size() || src_[pos_] != '\\') return {};
        size_t i = pos_ + 1;
        if (i >= src_.size()) return {};
        if (!std::isalpha(static_cast<unsigned char>(src_[i]))) {
            return std::string(1, src_[i]);
        }
        while (i < src_.size() && std::isalpha(static_cast<unsigned char>(src_[i]))) {
            ++i;
        }
        return std::string(src_.substr(pos_ + 1, i - pos_ - 1));
    }

    std::string ReadCommand() {
        if (pos_ >= src_.size() || src_[pos_] != '\\') return {};
        ++pos_;
        if (pos_ >= src_.size()) return {};
        if (!std::isalpha(static_cast<unsigned char>(src_[pos_]))) {
            return std::string(1, src_[pos_++]);
        }
        size_t start = pos_;
        while (pos_ < src_.size() && std::isalpha(static_cast<unsigned char>(src_[pos_]))) {
            ++pos_;
        }
        return std::string(src_.substr(start, pos_ - start));
    }

    std::string ReadRawBraceGroup() {
        SkipSpaces();
        if (pos_ >= src_.size()) return {};
        if (src_[pos_] != '{') {
            return std::string(1, src_[pos_++]);
        }
        ++pos_;
        int depth = 1;
        size_t start = pos_;
        while (pos_ < src_.size() && depth > 0) {
            if (src_[pos_] == '\\' && pos_ + 1 < src_.size()) {
                pos_ += 2;
                continue;
            }
            if (src_[pos_] == '{') ++depth;
            else if (src_[pos_] == '}') --depth;
            if (depth > 0) ++pos_;
        }
        std::string content(src_.substr(start, pos_ - start));
        if (pos_ < src_.size() && src_[pos_] == '}') ++pos_;
        return content;
    }

    std::string ReadDelimiterToken() {
        SkipSpaces();
        if (pos_ >= src_.size()) return ".";
        if (src_[pos_] == '\\') {
            std::string cmd = ReadCommand();
            if (cmd == "{" || cmd == "lbrace") return "{";
            if (cmd == "}" || cmd == "rbrace") return "}";
            if (cmd == "|" || cmd == "Vert" || cmd == "lVert" || cmd == "rVert") return "||";
            if (cmd == "vert" || cmd == "lvert" || cmd == "rvert") return "|";
            if (cmd == "langle") return "⟨";
            if (cmd == "rangle") return "⟩";
            if (cmd == "lfloor") return "⌊";
            if (cmd == "rfloor") return "⌋";
            if (cmd == "lceil") return "⌈";
            if (cmd == "rceil") return "⌉";
            return cmd;
        }
        char c = src_[pos_++];
        return std::string(1, c);
    }

    MathNode ParseArg() {
        SkipSpaces();
        if (pos_ >= src_.size()) return MakeText("", MathTextStyle::Upright);
        if (src_[pos_] == '{') {
            ++pos_;
            MathNode inner = ParseExpression();
            if (pos_ < src_.size() && src_[pos_] == '}') ++pos_;
            return inner;
        }
        // Unbraced commands (e.g. nested square roots) bypass ParseExpression.
        if (depth_ >= kMaxDepth) return MakeText("", MathTextStyle::Upright);
        ++depth_;
        MathNode atom = ParseAtom();
        --depth_;
        return atom;
    }

    MathNode ParseOptionalBracketArg() {
        SkipSpaces();
        if (pos_ >= src_.size() || src_[pos_] != '[') return {};
        ++pos_;
        size_t start = pos_;
        int depth = 1;
        while (pos_ < src_.size() && depth > 0) {
            if (src_[pos_] == '[') ++depth;
            else if (src_[pos_] == ']') --depth;
            if (depth > 0) ++pos_;
        }
        std::string_view inside = src_.substr(start, pos_ - start);
        if (pos_ < src_.size() && src_[pos_] == ']') ++pos_;
        LatexParser sub_parser(inside);
        sub_parser.depth_ = depth_;
        return sub_parser.ParseExpression();
    }

    MathNode ParseEnvironment() {
        std::string env = ReadRawBraceGroup();
        // Skip optional column alignment spec for array, e.g. \begin{array}{cc}
        if (env == "array") {
            SkipSpaces();
            if (pos_ < src_.size() && src_[pos_] == '{') {
                ReadRawBraceGroup();
            }
        }

        MathNode mat;
        mat.type = MathNodeType::Matrix;
        if (env == "pmatrix") { mat.left_delim = "("; mat.right_delim = ")"; }
        else if (env == "bmatrix") { mat.left_delim = "["; mat.right_delim = "]"; }
        else if (env == "Bmatrix") { mat.left_delim = "{"; mat.right_delim = "}"; }
        else if (env == "vmatrix") { mat.left_delim = "|"; mat.right_delim = "|"; }
        else if (env == "Vmatrix") { mat.left_delim = "||"; mat.right_delim = "||"; }
        else if (env == "cases" || env == "dcases") { mat.left_delim = "{"; mat.right_delim = "."; }
        else { mat.left_delim = "."; mat.right_delim = "."; }

        std::vector<MathNode> current_row;
        while (pos_ < src_.size()) {
            SkipSpaces();
            if (pos_ >= src_.size()) break;
            if (src_[pos_] == '\\' && PeekCommand() == "end") {
                ReadCommand();
                ReadRawBraceGroup();
                break;
            }
            MathNode cell = ParseExpression("end", true);
            current_row.push_back(std::move(cell));

            SkipSpaces();
            if (pos_ < src_.size() && src_[pos_] == '&') {
                ++pos_;
            } else if (pos_ + 1 < src_.size() && src_[pos_] == '\\' && src_[pos_ + 1] == '\\') {
                pos_ += 2;
                // Optional spacing like \\[4pt]
                SkipSpaces();
                if (pos_ < src_.size() && src_[pos_] == '[') {
                    ParseOptionalBracketArg();
                }
                mat.rows.push_back(std::move(current_row));
                current_row.clear();
            } else if (pos_ < src_.size() && src_[pos_] == '\\' && PeekCommand() == "end") {
                ReadCommand();
                ReadRawBraceGroup();
                break;
            } else {
                break;
            }
        }
        if (!current_row.empty()) {
            mat.rows.push_back(std::move(current_row));
        }
        return mat;
    }

    MathNode ParseAtom() {
        SkipSpaces();
        if (pos_ >= src_.size()) return MakeText("", MathTextStyle::Upright);

        char c = src_[pos_];

        // Braced group
        if (c == '{') {
            ++pos_;
            MathNode inner = ParseExpression();
            if (pos_ < src_.size() && src_[pos_] == '}') ++pos_;
            return inner;
        }

        // LaTeX command
        if (c == '\\') {
            std::string cmd = ReadCommand();
            if (cmd.empty()) return MakeText("", MathTextStyle::Upright);

            // Spacing commands
            if (cmd == "," || cmd == "thinspace") return MakeSpace(0.22f);
            if (cmd == ":" || cmd == ";") return MakeSpace(0.32f);
            if (cmd == " ") return MakeSpace(0.35f);
            if (cmd == "quad") return MakeSpace(0.85f);
            if (cmd == "qquad") return MakeSpace(1.6f);
            if (cmd == "!") return MakeSpace(0.0f);

            // Escaped punctuation
            if (cmd == "{" || cmd == "}" || cmd == "%" || cmd == "&" || cmd == "$" || cmd == "#" || cmd == "_") {
                return MakeText(cmd, MathTextStyle::Upright);
            }
            if (cmd == "\\") {
                return MakeSpace(0.5f);
            }

            // Style switches to ignore gracefully
            if (cmd == "displaystyle" || cmd == "textstyle" || cmd == "scriptstyle" ||
                cmd == "limits" || cmd == "nolimits" || cmd == "big" || cmd == "Big" ||
                cmd == "bigg" || cmd == "Bigg" || cmd == "bigl" || cmd == "bigr" ||
                cmd == "Bigl" || cmd == "Bigr" || cmd == "biggl" || cmd == "biggr") {
                return MakeText("", MathTextStyle::Upright);
            }

            // Fractions
            if (cmd == "frac" || cmd == "dfrac" || cmd == "tfrac" || cmd == "cfrac") {
                MathNode num = ParseArg();
                MathNode den = ParseArg();
                MathNode frac;
                frac.type = MathNodeType::Fraction;
                frac.first = std::make_unique<MathNode>(std::move(num));
                frac.second = std::make_unique<MathNode>(std::move(den));
                return frac;
            }

            // Binomial: \binom{n}{k} -> \left( \frac without bar \right) simplified cleanly as 2x1 pmatrix
            if (cmd == "binom" || cmd == "dbinom" || cmd == "tbinom") {
                MathNode top = ParseArg();
                MathNode bot = ParseArg();
                MathNode mat;
                mat.type = MathNodeType::Matrix;
                mat.left_delim = "(";
                mat.right_delim = ")";
                mat.rows.push_back({std::move(top)});
                mat.rows.push_back({std::move(bot)});
                return mat;
            }

            // Square / nth root
            if (cmd == "sqrt") {
                MathNode root;
                root.type = MathNodeType::Sqrt;
                SkipSpaces();
                if (pos_ < src_.size() && src_[pos_] == '[') {
                    root.first = std::make_unique<MathNode>(ParseOptionalBracketArg());
                }
                root.second = std::make_unique<MathNode>(ParseArg());
                return root;
            }

            // Auto-sizing delimiters: \left ... \right
            if (cmd == "left") {
                std::string ldelim = ReadDelimiterToken();
                MathNode body = ParseExpression("right", false);
                std::string rdelim = ".";
                if (pos_ < src_.size() && src_[pos_] == '\\' && PeekCommand() == "right") {
                    ReadCommand();
                    rdelim = ReadDelimiterToken();
                }
                MathNode del;
                del.type = MathNodeType::Delimited;
                del.left_delim = std::move(ldelim);
                del.right_delim = std::move(rdelim);
                del.first = std::make_unique<MathNode>(std::move(body));
                return del;
            }

            // Environments: \begin{...} ... \end{...}
            if (cmd == "begin") {
                return ParseEnvironment();
            }

            // Accents & overlines
            if (cmd == "overline" || cmd == "underline" || cmd == "hat" || cmd == "widehat" ||
                cmd == "bar" || cmd == "vec" || cmd == "overrightarrow" || cmd == "tilde" ||
                cmd == "widetilde" || cmd == "dot" || cmd == "ddot") {
                MathNode acc;
                acc.type = MathNodeType::Accent;
                if (cmd == "overline") acc.accent = MathAccentKind::Overline;
                else if (cmd == "underline") acc.accent = MathAccentKind::Underline;
                else if (cmd == "hat" || cmd == "widehat") acc.accent = MathAccentKind::Hat;
                else if (cmd == "bar") acc.accent = MathAccentKind::Bar;
                else if (cmd == "vec" || cmd == "overrightarrow") acc.accent = MathAccentKind::Vec;
                else if (cmd == "tilde" || cmd == "widetilde") acc.accent = MathAccentKind::Tilde;
                else if (cmd == "dot") acc.accent = MathAccentKind::Dot;
                else acc.accent = MathAccentKind::Ddot;
                acc.first = std::make_unique<MathNode>(ParseArg());
                return acc;
            }

            // Text / font commands
            if (cmd == "text" || cmd == "textrm" || cmd == "mathrm" || cmd == "operatorname" ||
                cmd == "mbox" || cmd == "hbox") {
                std::string raw = ReadRawBraceGroup();
                return MakeText(raw, MathTextStyle::Upright);
            }
            if (cmd == "mathbf" || cmd == "boldsymbol" || cmd == "bm" || cmd == "textbf") {
                std::string raw = ReadRawBraceGroup();
                return MakeText(raw, MathTextStyle::Bold);
            }
            if (cmd == "mathbb") {
                std::string raw = ReadRawBraceGroup();
                return MakeText(MapBlackboardBold(raw), MathTextStyle::Upright);
            }
            if (cmd == "mathcal" || cmd == "mathscr" || cmd == "mathit") {
                std::string raw = ReadRawBraceGroup();
                return MakeText(raw, MathTextStyle::Italic);
            }
            if (cmd == "color" || cmd == "textcolor") {
                // Skip color name argument, parse inner expression if \textcolor
                ReadRawBraceGroup();
                if (cmd == "textcolor") return ParseArg();
                return MakeText("", MathTextStyle::Upright);
            }

            // Large operators (\int, \sum, \prod, etc.)
            if (auto it = LargeOpMap().find(cmd); it != LargeOpMap().end()) {
                MathNode n = MakeText(it->second.first, MathTextStyle::LargeOp);
                n.limits_above_below = it->second.second;
                return n;
            }

            // Limit-style functions (\lim, \max, \min, \sup, \inf)
            if (LimitFunctionNames().count(cmd)) {
                MathNode n = MakeText(cmd, MathTextStyle::Upright);
                n.limits_above_below = true;
                return n;
            }

            // Standard upright math functions (\sin, \cos, \ln, ...)
            if (FunctionNames().count(cmd)) {
                return MakeText(cmd, MathTextStyle::Upright);
            }

            // Binary / relational operator symbols
            if (auto it = OperatorSymbolMap().find(cmd); it != OperatorSymbolMap().end()) {
                return MakeText(it->second, MathTextStyle::Operator);
            }

            // Greek & math symbols
            if (auto it = SymbolMap().find(cmd); it != SymbolMap().end()) {
                return MakeText(it->second, MathTextStyle::Italic);
            }

            // Unknown command: show cleanly without crashing
            return MakeText(cmd, MathTextStyle::Upright);
        }

        // Numbers (group consecutive digits and decimal point)
        if (std::isdigit(static_cast<unsigned char>(c))) {
            size_t start = pos_;
            while (pos_ < src_.size() &&
                   (std::isdigit(static_cast<unsigned char>(src_[pos_])) || src_[pos_] == '.')) {
                ++pos_;
            }
            return MakeText(std::string(src_.substr(start, pos_ - start)), MathTextStyle::Upright);
        }

        // Binary & relational ASCII operators
        if (c == '=' || c == '+' || c == '<' || c == '>') {
            ++pos_;
            return MakeText(std::string(1, c), MathTextStyle::Operator);
        }
        if (c == '-') {
            ++pos_;
            // Use proper Unicode minus sign (−) for crisp math typography
            return MakeText("−", MathTextStyle::Operator);
        }

        // Single ASCII letter -> italic math variable
        if (std::isalpha(static_cast<unsigned char>(c))) {
            ++pos_;
            return MakeText(std::string(1, c), MathTextStyle::Italic);
        }

        // UTF-8 multibyte character (e.g., Chinese text inside math like "(式2)")
        unsigned char uc = static_cast<unsigned char>(c);
        if (uc >= 0x80) {
            size_t start = pos_;
            while (pos_ < src_.size() && static_cast<unsigned char>(src_[pos_]) >= 0x80) {
                ++pos_;
            }
            return MakeText(std::string(src_.substr(start, pos_ - start)), MathTextStyle::Upright);
        }

        // Other punctuation (parentheses, brackets, commas, colons, etc.)
        ++pos_;
        return MakeText(std::string(1, c), MathTextStyle::Upright);
    }

    static constexpr int kMaxDepth = 48;
    std::string_view src_;
    size_t pos_ = 0;
    int depth_ = 0;
};

}  // namespace

MathNode ParseLatexMath(std::string_view latex) {
    LatexParser parser(latex);
    return parser.ParseExpression();
}

bool Needs2DMathLayout(const MathNode& node) {
    switch (node.type) {
        case MathNodeType::Fraction:
        case MathNodeType::Sqrt:
        case MathNodeType::Script:
        case MathNodeType::Delimited:
        case MathNodeType::Matrix:
        case MathNodeType::Accent:
            return true;
        case MathNodeType::Text:
            return node.style == MathTextStyle::LargeOp;
        case MathNodeType::Row:
            for (const auto& ch : node.children) {
                if (Needs2DMathLayout(ch)) return true;
            }
            return false;
    }
    return false;
}

}  // namespace flashask::render
