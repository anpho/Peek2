#pragma once

#include "IPreviewer.h"

#include <string>
#include <string_view>
#include <vector>

class TextPreviewer final : public IPreviewer
{
public:
    static bool IsSupported(const FileItem& item);

    ~TextPreviewer() override;

    bool Load(const FileItem& item) override;
    SIZE PreferredSize() const override;
    void Paint(HDC dc, const RECT& client) override;
    bool Scroll(int steps, POINT cursor) override;
    bool OnVScroll(UINT code, int position) override;
    bool ScrollMetrics(int& position, int& page, int& maximum) const override;
    bool Zoom(int steps, POINT cursor) override;
    bool ResetZoom() override;
    void SetHostWindow(HWND window) override;

    // Empty family selects the system UI font, which renders CJK correctly.
    void SetFont(const std::wstring& family, int size_points) override;

private:
    int FontHeight() const;
    int LineHeight() const;
    int MaxFirstLine() const;
    void SetFirstLine(int line);
    // Soft-wraps the logical lines into visual lines that fit the given pixel
    // width. Views point into m_text, which is stable after Load().
    void RebuildVisualLines(HDC dc, int width);
    void DrawNotice(HDC dc, RECT area) const;

    std::wstring m_name;
    // Stable storage: the visual-line views below point into this string and
    // are never rewritten after Load().
    std::wstring m_text;
    // Visual lines (after soft wrapping), not physical lines. Scrolling and
    // the scrollbar are measured in these.
    std::vector<std::wstring_view> m_lines;
    std::wstring m_status;
    std::wstring m_notice;
    std::wstring m_font_family;
    int m_font_size = 10;
    int m_first_line = 0;
    int m_view_height = 0;
    int m_visible_lines = 0;
    double m_zoom = 1.0;
    // Cache key for the visual-line wrapping; wrapping depends on pixel width
    // and font height (which already includes zoom).
    int m_wrap_width = -1;
    int m_wrap_font_height = -1;

    HWND m_host = nullptr;
    bool m_has_scrollbar = false;
};
