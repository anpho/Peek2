#pragma once

#include <windows.h>

#include <filesystem>
#include <string>

// Draws a page of html.
//
// The renderer understands the elements that the documents of a repository use:
// headings, paragraphs, lists, tables, code blocks, quotes, rules, pictures and
// links. The text is drawn with the font of the interface, the code with a font
// of a fixed width.
namespace html
{
    // Draws the page into the area. The content is moved up by the offset, so that
    // the page can be scrolled. The height of the whole page is returned.
    //
    // Pictures are read from the disk. A relative address is resolved against the
    // base directory, which is normally the directory of the document.
    int Render(HDC dc,
               const RECT& area,
               const std::wstring& page,
               UINT dpi,
               int offset,
               const std::filesystem::path& base_directory = {});

    // Drops the pictures that were decoded for earlier pages. A previewer calls this
    // when it is closed, so that a long lived process does not hold on to them.
    void ReleaseImages();
}
