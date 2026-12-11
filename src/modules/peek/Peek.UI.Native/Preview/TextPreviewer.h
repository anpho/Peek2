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
    void RebuildLines();
    void DrawNotice(HDC dc, RECT area) const;

    std::wstring m_name;
    // Stable storage: the line views below point into this string and are never
    // rewritten after Load().
    std::wstring m_text;
    std::vector<std::wstring_view> m_lines;
    std::wstring m_status;
    std::wstring m_notice;
    std::wstring m_font_family;
    int m_font_size = 10;
    int m_first_line = 0;
    int m_view_height = 0;
    int m_visible_lines = 0;
    double m_zoom = 1.0;

    HWND m_host = nullptr;
    bool m_has_scrollbar = false;
};
