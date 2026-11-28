#pragma once

#include "IPreviewer.h"

class TextPreviewer final : public IPreviewer
{
public:
    static bool IsSupported(const FileItem& item);

    bool Load(const FileItem& item) override;
    SIZE PreferredSize() const override;
    void Paint(HDC dc, const RECT& client) override;
    bool Scroll(int steps, POINT cursor) override;
    bool Zoom(int steps, POINT cursor) override;
    bool ResetZoom() override;

private:
    int MeasureContent(HDC dc, int width) const;
    void ClampScroll();
    int FontHeight() const;

    std::wstring m_name;
    std::wstring m_text;
    std::wstring m_status;
    int m_scroll = 0;
    int m_content_height = 0;
    int m_view_height = 0;
    double m_zoom = 1.0;
};
