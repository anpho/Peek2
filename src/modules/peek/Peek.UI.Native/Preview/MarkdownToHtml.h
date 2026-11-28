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
    std::wstring ToHtml(const std::wstring& text, const std::wstring& title);
}
