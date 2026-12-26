#include "render/markdown_parser.h"
#include "platform/utf8.h"
#include "render/math_formatter.h"

#include <algorithm>

namespace flashask::render {

namespace {

std::string_view Trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) {
        s.remove_suffix(1);
    }
    return s;
}

size_t OrderedListDigitCount(std::string_view line) {
    size_t count = 0;
    while (count < line.size() && line[count] >= '0' && line[count] <= '9') ++count;
    return count > 0 && line.substr(count).starts_with(". ") ? count : 0;
}

bool IsTableSeparatorLine(std::string_view line) {
    std::string_view t = Trim(line);
    if (t.find('|') == std::string_view::npos) return false;
    bool has_dash = false;
    for (char c : t) {
        if (c == '-') has_dash = true;
        else if (c != '|' && c != ':' && c != ' ' && c != '\t') return false;
    }
    return has_dash;
}

std::vector<std::string> SplitTableRow(std::string_view line) {
    std::string_view t = Trim(line);
    if (!t.empty() && t.front() == '|') t.remove_prefix(1);
    if (!t.empty() && t.back() == '|') t.remove_suffix(1);

    std::vector<std::string> cells;
    size_t start = 0;
    for (size_t i = 0; i <= t.size(); ++i) {
        if (i == t.size() || t[i] == '|') {
            cells.emplace_back(Trim(t.substr(start, i - start)));
            start = i + 1;
        }
    }
    return cells;
}

bool IsHorizontalRule(std::string_view line) {
    std::string_view t = Trim(line);
    if (t.size() < 3) return false;
    char ch = t.front();
    if (ch != '-' && ch != '*' && ch != '_') return false;
    int count = 0;
    for (char c : t) {
        if (c == ch) ++count;
        else if (c != ' ') return false;
    }
    return count >= 3;
}

}  // namespace

std::vector<InlineSpan> ParseInlineSpans(std::string_view text) {
    std::vector<InlineSpan> spans;
    std::string plain;

    auto flush_plain = [&]() {
        if (!plain.empty()) {
            spans.push_back({InlineSpanType::Text, std::move(plain), {}, {}});
            plain.clear();
        }
    };

    size_t i = 0;
    while (i < text.size()) {
        // Inline code: `...`
        if (text[i] == '`') {
            size_t end = text.find('`', i + 1);
            if (end != std::string_view::npos) {
                flush_plain();
                spans.push_back({InlineSpanType::InlineCode, std::string(text.substr(i + 1, end - i - 1)), {}, {}});
                i = end + 1;
                continue;
            }
        }

        // Inline LaTeX: \( ... \)
        if (i + 1 < text.size() && text[i] == '\\' && text[i + 1] == '(') {
            size_t end = text.find("\\)", i + 2);
            if (end != std::string_view::npos) {
                flush_plain();
                std::string raw(text.substr(i + 2, end - i - 2));
                auto fmt = FormatLatexToUnicode(raw);
                spans.push_back({InlineSpanType::InlineMath, std::move(fmt.display_text), {}, std::move(raw)});
                i = end + 2;
                continue;
            }
        }

        // Inline LaTeX: $...$ (not $$ and not currency followed by space)
        if (text[i] == '$' && (i + 1 < text.size() && text[i + 1] != '$' && text[i + 1] != ' ')) {
            size_t end = text.find('$', i + 1);
            if (end != std::string_view::npos && end > i + 1 && text[end - 1] != ' ') {
                flush_plain();
                std::string raw(text.substr(i + 1, end - i - 1));
                auto fmt = FormatLatexToUnicode(raw);
                spans.push_back({InlineSpanType::InlineMath, std::move(fmt.display_text), {}, std::move(raw)});
                i = end + 1;
                continue;
            }
        }

        // Markdown link: [label](url)
        if (text[i] == '[') {
            size_t close_br = text.find(']', i + 1);
            if (close_br != std::string_view::npos && close_br + 1 < text.size() && text[close_br + 1] == '(') {
                size_t close_paren = text.find(')', close_br + 2);
                if (close_paren != std::string_view::npos) {
                    std::string_view label = text.substr(i + 1, close_br - i - 1);
                    std::string_view url = Trim(text.substr(close_br + 2, close_paren - close_br - 2));
                    if (utf8::IsSafeHttpUrl(url)) {
                        flush_plain();
                        spans.push_back({InlineSpanType::Link, std::string(label), std::string(url), {}});
                        i = close_paren + 1;
                        continue;
                    }
                }
            }
        }

        // Bold + Italic: ***...***
        if (i + 2 < text.size() && text[i] == '*' && text[i + 1] == '*' && text[i + 2] == '*') {
            size_t end = text.find("***", i + 3);
            if (end != std::string_view::npos && end > i + 3) {
                flush_plain();
                spans.push_back({InlineSpanType::BoldItalic, std::string(text.substr(i + 3, end - i - 3)), {}, {}});
                i = end + 3;
                continue;
            }
        }

        // Bold: **...**
        if (i + 1 < text.size() && text[i] == '*' && text[i + 1] == '*') {
            size_t end = text.find("**", i + 2);
            if (end != std::string_view::npos && end > i + 2) {
                flush_plain();
                spans.push_back({InlineSpanType::Bold, std::string(text.substr(i + 2, end - i - 2)), {}, {}});
                i = end + 2;
                continue;
            }
        }

        // Italic: *...*
        if (text[i] == '*' && i + 1 < text.size() && text[i + 1] != ' ' && text[i + 1] != '*') {
            size_t end = text.find('*', i + 1);
            if (end != std::string_view::npos && end > i + 1 && text[end - 1] != ' ') {
                flush_plain();
                spans.push_back({InlineSpanType::Italic, std::string(text.substr(i + 1, end - i - 1)), {}, {}});
                i = end + 1;
                continue;
            }
        }

        plain.push_back(text[i]);
        ++i;
    }

    flush_plain();
    return spans;
}

MarkdownDocument ParseMarkdown(std::string_view markdown) {
    MarkdownDocument doc;
    // Split into lines
    std::vector<std::string_view> lines;
    size_t pos = 0;
    while (pos <= markdown.size()) {
        size_t nl = markdown.find('\n', pos);
        if (nl == std::string_view::npos) {
            std::string_view line = markdown.substr(pos);
            if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
            lines.push_back(line);
            break;
        }
        std::string_view line = markdown.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        lines.push_back(line);
        pos = nl + 1;
    }

    size_t i = 0;
    while (i < lines.size()) {
        const size_t prev_i = i;
        std::string_view line = lines[i];
        std::string_view trimmed = Trim(line);

        if (trimmed.empty()) {
            ++i;
            continue;
        }

        // Fenced code block: ```lang
        if (trimmed.starts_with("```")) {
            MarkdownBlock blk;
            blk.type = BlockType::CodeBlock;
            blk.language = std::string(Trim(trimmed.substr(3)));
            ++i;
            std::string code;
            while (i < lines.size()) {
                if (Trim(lines[i]).starts_with("```")) {
                    ++i;
                    break;
                }
                if (!code.empty()) code.push_back('\n');
                code.append(lines[i]);
                ++i;
            }
            blk.raw_text = std::move(code);
            doc.blocks.push_back(std::move(blk));
            continue;
        }

        // Block math: $$ ... $$ or \[ ... \]
        if (trimmed.starts_with("$$") || trimmed.starts_with("\\[")) {
            bool is_dollar = trimmed.starts_with("$$");
            std::string_view close_tok = is_dollar ? "$$" : "\\]";
            std::string raw;

            // Single-line $$ expr $$
            if (trimmed.size() > 4 && trimmed.ends_with(close_tok)) {
                raw = std::string(Trim(trimmed.substr(2, trimmed.size() - 4)));
                ++i;
            } else {
                std::string_view first = Trim(trimmed.substr(2));
                if (!first.empty()) raw.append(first);
                ++i;
                while (i < lines.size()) {
                    std::string_view t = Trim(lines[i]);
                    if (t == close_tok) {
                        ++i;
                        break;
                    }
                    if (t.ends_with(close_tok)) {
                        if (!raw.empty()) raw.push_back('\n');
                        raw.append(Trim(t.substr(0, t.size() - 2)));
                        ++i;
                        break;
                    }
                    if (!raw.empty()) raw.push_back('\n');
                    raw.append(lines[i]);
                    ++i;
                }
            }
            auto fmt = FormatLatexToUnicode(raw);
            MarkdownBlock blk;
            blk.type = BlockType::MathBlock;
            blk.raw_text = std::move(raw);
            blk.math_is_fallback = fmt.is_fallback;
            blk.spans.push_back({InlineSpanType::InlineMath, std::move(fmt.display_text), {}, blk.raw_text});
            doc.blocks.push_back(std::move(blk));
            continue;
        }

        // Heading: #..######
        if (trimmed.front() == '#') {
            int level = 0;
            while (level < 6 && static_cast<size_t>(level) < trimmed.size() && trimmed[level] == '#') {
                ++level;
            }
            if (level > 0 && static_cast<size_t>(level) < trimmed.size() && trimmed[level] == ' ') {
                MarkdownBlock blk;
                blk.type = BlockType::Heading;
                blk.heading_level = level;
                blk.spans = ParseInlineSpans(Trim(trimmed.substr(level + 1)));
                doc.blocks.push_back(std::move(blk));
                ++i;
                continue;
            }
        }

        // Horizontal rule
        if (IsHorizontalRule(trimmed)) {
            MarkdownBlock blk;
            blk.type = BlockType::HorizontalRule;
            doc.blocks.push_back(std::move(blk));
            ++i;
            continue;
        }

        // Blockquote: > ...
        if (trimmed.front() == '>') {
            std::string quote_text;
            while (i < lines.size() && Trim(lines[i]).starts_with(">")) {
                std::string_view q = Trim(lines[i]).substr(1);
                if (!q.empty() && q.front() == ' ') q.remove_prefix(1);
                if (!quote_text.empty()) quote_text.push_back('\n');
                quote_text.append(q);
                ++i;
            }
            MarkdownBlock blk;
            blk.type = BlockType::BlockQuote;
            blk.spans = ParseInlineSpans(quote_text);
            doc.blocks.push_back(std::move(blk));
            continue;
        }

        // GFM Table: header row + separator row
        if (trimmed.find('|') != std::string_view::npos &&
            i + 1 < lines.size() &&
            IsTableSeparatorLine(lines[i + 1])) {
            MarkdownBlock blk;
            blk.type = BlockType::Table;
            blk.has_header_row = true;
            blk.table_rows.push_back(SplitTableRow(lines[i]));
            i += 2;  // skip header + separator
            while (i < lines.size() && !Trim(lines[i]).empty() &&
                   lines[i].find('|') != std::string_view::npos) {
                blk.table_rows.push_back(SplitTableRow(lines[i]));
                ++i;
            }
            doc.blocks.push_back(std::move(blk));
            continue;
        }

        // Unordered list item: - , * , +
        if (trimmed.size() >= 2 &&
            (trimmed[0] == '-' || trimmed[0] == '*' || trimmed[0] == '+') &&
            trimmed[1] == ' ') {
            MarkdownBlock blk;
            blk.type = BlockType::UnorderedListItem;
            blk.spans = ParseInlineSpans(trimmed.substr(2));
            doc.blocks.push_back(std::move(blk));
            ++i;
            continue;
        }

        // Ordered list item: 1. ... (overflow-safe, never throws std::out_of_range)
        if (const size_t digits = OrderedListDigitCount(trimmed); digits > 0) {
            int num = 0;
            for (size_t k = 0; k < std::min<size_t>(digits, 9); ++k) {
                num = num * 10 + (trimmed[k] - '0');
            }
            MarkdownBlock blk;
            blk.type = BlockType::OrderedListItem;
            blk.list_number = num;
            blk.spans = ParseInlineSpans(trimmed.substr(digits + 2));
            doc.blocks.push_back(std::move(blk));
            ++i;
            continue;
        }

        // Regular paragraph (merge consecutive plain lines; ALWAYS consume the first line so
        // partial streaming tokens like "#" or "###" before a space can NEVER infinite-loop!)
        std::string para;
        while (i < lines.size()) {
            std::string_view t = Trim(lines[i]);
            if (!para.empty()) {
                bool is_valid_heading = false;
                if (!t.empty() && t.front() == '#') {
                    size_t lvl = 0;
                    while (lvl < 6 && lvl < t.size() && t[lvl] == '#') ++lvl;
                    is_valid_heading = (lvl > 0 && lvl < t.size() && t[lvl] == ' ');
                }
                if (t.empty() || t.starts_with("```") || t.starts_with("$$") || t.starts_with("\\[") ||
                    is_valid_heading || t.starts_with(">") || IsHorizontalRule(t) || OrderedListDigitCount(t) > 0 ||
                    (t.size() >= 2 && (t[0] == '-' || t[0] == '*' || t[0] == '+') && t[1] == ' ')) {
                    break;
                }
                if (t.find('|') != std::string_view::npos && i + 1 < lines.size() && IsTableSeparatorLine(lines[i + 1])) {
                    break;
                }
            }
            if (!para.empty()) para.push_back('\n');
            para.append(lines[i]);
            ++i;
        }
        MarkdownBlock blk;
        blk.type = BlockType::Paragraph;
        blk.spans = ParseInlineSpans(para);
        doc.blocks.push_back(std::move(blk));
        if (i == prev_i) ++i;  // Guaranteed forward progress invariant
    }

    return doc;
}

}  // namespace flashask::render
