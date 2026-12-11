#pragma once

#include "IPreviewer.h"

#include <filesystem>
#include <string>

// Shows a web page or a document written in markdown with the renderer of the
// program. The page is drawn with the fonts of the interface, so that it looks
// like a document and not like the source of a program.
//
// It is used for the documents written in markdown and for the pages of the web
// when the web view of the system is not there.
class HtmlPreviewer : public IPreviewer
{
public:
    static bool IsSupported(const FileItem& item);

    bool Load(const FileItem& item) override;
    void SetFont(const std::wstring& family, int size) override;
    SIZE PreferredSize() const override { return { 1000, 700 }; }
    void Paint(HDC dc, const RECT& client) override;
    bool Scroll(int steps, POINT cursor) override;

private:
    void ClampScroll();

    std::wstring m_page;
    std::wstring m_font_family;
    int m_font_size = 15;
    std::filesystem::path m_base;
    int m_content_height = 0;
    int m_view_height = 0;
    int m_scroll = 0;
};
