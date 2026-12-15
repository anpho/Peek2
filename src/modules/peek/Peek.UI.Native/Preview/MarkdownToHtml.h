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
    // Language family inferred from a file extension. plain = no highlighting.
    enum class CodeLanguage { plain, c_like, python_like, json, markup };

    // Syntax highlighting color scheme. Settings stores the integer value.
    enum class HighlightTheme
    {
        github_light = 0,
        atom_light = 1,
        google_light = 2,
        github_dark = 3,
        atom_dark = 4,
        vscode_dark = 5,
    };

    std::wstring ToPlainTextHtml(const std::wstring& text,
                                 const std::wstring& title,
                                 const std::wstring& font_family = {},
                                 int font_size = 15,
                                 CodeLanguage language = CodeLanguage::plain,
                                 HighlightTheme theme = HighlightTheme::github_light);

    CodeLanguage LanguageForExtension(const std::wstring& extension);

    // Escapes text and wraps lexical tokens in <span class="tok-*"> so the
    // WebView2 text previewer can show lightweight syntax highlighting with
    // no external script or network dependency.
    std::wstring HighlightCode(const std::wstring& text, CodeLanguage language);
}
