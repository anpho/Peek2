#pragma once

#include <string>

// Turns a document written in markdown into a page of html, so that it can be
// shown by the web view of the system.
//
// The supported markup is the part that the documents of a repository use most:
// headings, paragraphs, lists, code blocks, quotes, rules and tables. Inside a
// line the emphasis, the code, the links and the pictures are marked up.
namespace markdown
{
    // font_family empty selects the system UI font stack; font_size is the
    // body size in CSS pixels.
    std::wstring ToHtml(const std::wstring& text,
                        const std::wstring& title,
                        const std::wstring& font_family = {},
                        int font_size = 15);

    // Renders a plain text file as an HTML page that preserves whitespace and
    // wraps long lines. WebView2 renders color glyphs (emoji) in color, unlike
    // the GDI text previewer which forced a single foreground color.
    // language_class is the highlight.js language name (e.g. "cpp"); empty
    // means no highlighting. The embedded highlight.js is injected by the
    // previewer, so the page itself only carries the language hint.
    std::wstring ToPlainTextHtml(const std::wstring& text,
                                 const std::wstring& title,
                                 const std::wstring& font_family = {},
                                 int font_size = 15,
                                 const std::wstring& language_class = {});

    // Returns the highlight.js language name for a file extension, or an empty
    // string when the extension has no language definition.
    std::wstring LanguageClassForExtension(const std::wstring& extension);
}
