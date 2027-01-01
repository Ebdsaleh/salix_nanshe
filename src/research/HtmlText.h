#pragma once
// Bounded, passive HTML -> plain text extraction for untrusted web pages (M01).
// No DOM, scripts, styles, network, or URL resolution: the extractor only drops markup and
// non-content elements (script/style/noscript/template/svg/iframe/object/embed/canvas/head
// except <title>, nav, footer, form, select, button), decodes common character references,
// turns block boundaries into line breaks and collapses whitespace. Text that LOOKS like an
// instruction is preserved verbatim as data; it is never interpreted.
#include <cstddef>
#include <string>
namespace nanshe::research {
struct ExtractedText {
    std::string title;      // <title> text, collapsed, <= 200 bytes
    std::string text;       // UTF-8, '\n' separated paragraphs, <= max_bytes
    bool truncated = false; // more content existed beyond max_bytes
};
ExtractedText html_to_text(const std::string& html, std::size_t max_bytes = 65536);
// Plain text normalisation (control characters removed, whitespace collapsed, capped).
ExtractedText plain_to_text(const std::string& text, std::size_t max_bytes = 65536);
// UTF-8-safe prefix of at most `max_bytes` bytes.
std::string utf8_prefix(const std::string& s, std::size_t max_bytes);
} // namespace nanshe::research
