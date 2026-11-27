#pragma once

#include "Model/FileItem.h"

// Custom title bar drawn by PeekWindow: app icon, file counter, file name,
// "open with" action, pin toggle, and close button. The bar lives in the
// window's client area above the preview host.
class TitleBar
{
public:
    enum class Part
    {
        None,
        OpenWith,
        Pin,
        Minimize,
        Maximize,
        Close,
    };

    void SetItem(const FileItem* item, size_t index, size_t count);
    void SetPinned(bool pinned) { m_pinned = pinned; }
    void SetMaximized(bool maximized) { m_maximized = maximized; }
    void SetHotPart(Part part) { m_hot = part; }
    void SetDpi(UINT dpi) { m_dpi = dpi; }

    bool IsPinned() const { return m_pinned; }
    const std::wstring& AppName() const { return m_app_name; }
    Part HotPart() const { return m_hot; }

    static int Height(HWND reference);

    void Paint(HDC dc, const RECT& client, bool dark_mode);
    Part HitTest(POINT point) const;
    RECT PartRect(Part part) const;

private:
    void Layout(const RECT& client);
    int Scale(int value) const;

    std::wstring m_name;
    std::wstring m_extension;
    std::wstring m_app_name;
    size_t m_index = 0;
    size_t m_count = 0;
    bool m_pinned = false;
    bool m_maximized = false;
    Part m_hot = Part::None;
    UINT m_dpi = 96;

    RECT m_caption{};
    RECT m_open_with{};
    RECT m_pin{};
    RECT m_minimize{};
    RECT m_maximize{};
    RECT m_close{};
};
