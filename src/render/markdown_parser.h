#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace flashask::render {

enum class InlineSpanType {
    Text,
    Bold,
    Italic,
    BoldItalic,
    InlineCode,
    Link,
    InlineMath
};

struct InlineSpan {
    InlineSpanType type = InlineSpanType::Text;
    std::string text;      // Display text (for InlineMath, formatted Unicode)
    std::string url;       // Only set for Link (validated http/https)
    std::string raw_latex; // Only set for InlineMath

    bool operator==(const InlineSpan&) const = default;
};

enum class BlockType {
    Paragraph,
    Heading,
    CodeBlock,
    BlockQuote,
    UnorderedListItem,
    OrderedListItem,
    Table,
    MathBlock,
    HorizontalRule
};

struct MarkdownBlock {
    BlockType type = BlockType::Paragraph;
    int heading_level = 0;         // 1..6 for Heading
    int list_number = 0;           // 1..N for OrderedListItem
    std::string language;          // For CodeBlock
    std::string raw_text;          // Raw code (CodeBlock) or raw LaTeX (MathBlock)
    std::vector<InlineSpan> spans; // For Paragraph, Heading, BlockQuote, ListItem
    // For Table:
    std::vector<std::vector<std::string>> table_rows;
    bool has_header_row = false;
    bool math_is_fallback = false;

    bool operator==(const MarkdownBlock&) const = default;
};

struct MarkdownDocument {
    std::vector<MarkdownBlock> blocks;
};

// Lightweight zero-dependency Markdown + LaTeX parser.
// Safely ignores raw HTML (renders as plain text, never executes scripts)
// and restricts link URLs to http:// and https://.
MarkdownDocument ParseMarkdown(std::string_view markdown);

// Parses inline formatting (bold, italic, inline code, links, inline $...$ / \(...\) math).
std::vector<InlineSpan> ParseInlineSpans(std::string_view text);

}  // namespace flashask::render
