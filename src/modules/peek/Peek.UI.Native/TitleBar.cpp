#include "pch.h"
#include "TitleBar.h"

#include "resource.h"

namespace
{
    constexpr int kHeight = 40;

    std::wstring QueryFriendlyAppName(const std::wstring& extension)
    {
        if (extension.empty())
        {
            return {};
        }

        DWORD length = 0;
        if (FAILED(AssocQueryStringW(ASSOCF_VERIFY,
                                     ASSOCSTR_FRIENDLYAPPNAME,
                                     extension.c_str(),
                                     nullptr,
                                     nullptr,
                                     &length)) ||
            length == 0)
        {
            return {};
        }

        std::wstring name(length, L'\0');
        if (FAILED(AssocQueryStringW(ASSOCF_VERIFY,
                                     ASSOCSTR_FRIENDLYAPPNAME,
                                     extension.c_str(),
                                     nullptr,
                                     name.data(),
                                     &length)))
        {
            return {};
        }

        name.resize(wcslen(name.c_str()));
        return name;
    }

    void FillSolidRect(HDC dc, const RECT& rect, COLORREF color)
    {
        HBRUSH brush = CreateSolidBrush(color);
        if (brush)
        {
            FillRect(dc, &rect, brush);
            DeleteObject(brush);
        }
    }

    void DrawGlyph(HDC dc, HFONT font, const RECT& rect, wchar_t glyph, COLORREF color)
    {
        HGDIOBJ previous = SelectObject(dc, font);
        SetTextColor(dc, color);
        RECT target = rect;
        DrawTextW(dc, &glyph, 1, &target, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, previous);
    }

    HFONT CreateUiFont(int height, int weight)
    {
        return CreateFontW(-height,
                           0,
                           0,
                           0,
                           weight,
                           FALSE,
                           FALSE,
                           FALSE,
                           DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY,
                           DEFAULT_PITCH | FF_DONTCARE,
                           L"Segoe UI");
    }

    HFONT CreateGlyphFont(int height)
    {
        return CreateFontW(-height,
                           0,
                           0,
                           0,
                           FW_NORMAL,
                           FALSE,
                           FALSE,
                           FALSE,
                           DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY,
                           DEFAULT_PITCH | FF_DONTCARE,
                           L"Segoe MDL2 Assets");
    }
}

void TitleBar::SetItem(const FileItem* item, size_t index, size_t count)
{
    m_index = index;
    m_count = count;
    m_name = item ? item->name : std::wstring();
    m_extension = (item && !item->is_folder) ? item->path.extension().wstring() : std::wstring();
    m_app_name = m_extension.empty() ? std::wstring() : QueryFriendlyAppName(m_extension);
}

int TitleBar::Height(HWND reference)
{
    UINT dpi = reference ? GetDpiForWindow(reference) : 96;
    if (dpi == 0)
    {
        dpi = 96;
    }

    return MulDiv(kHeight, static_cast<int>(dpi), 96);
}

void TitleBar::Layout(const RECT& client)
{
    const int height = Scale(kHeight);
    const int button_width = Scale(46);
    const int pin_width = Scale(36);
    const int open_width = m_app_name.empty() ? 0 : Scale(150);

    m_caption = { client.left, client.top, client.right, client.top + height };
    m_close = { client.right - button_width, client.top, client.right, client.top + height };
    m_maximize = { m_close.left - button_width, client.top, m_close.left, client.top + height };
    m_minimize = { m_maximize.left - button_width, client.top, m_maximize.left, client.top + height };
    m_pin = { m_minimize.left - pin_width, client.top, m_minimize.left, client.top + height };

    if (open_width > 0)
    {
        m_open_with = { m_pin.left - open_width - Scale(4),
                        client.top + Scale(6),
                        m_pin.left - Scale(4),
                        client.top + height - Scale(6) };
    }
    else
    {
        m_open_with = {};
    }
}

int TitleBar::Scale(int value) const
{
    return MulDiv(value, static_cast<int>(m_dpi), 96);
}

void TitleBar::Paint(HDC dc, const RECT& client, bool dark_mode)
{
    Layout(client);

    const COLORREF background = dark_mode ? RGB(32, 32, 32) : RGB(243, 243, 243);
    const COLORREF foreground = dark_mode ? RGB(255, 255, 255) : RGB(26, 26, 26);
    const COLORREF hover = dark_mode ? RGB(58, 58, 58) : RGB(229, 229, 229);
    const COLORREF accent = RGB(0, 120, 212);
    const COLORREF close_hover = RGB(196, 43, 28);

    FillSolidRect(dc, m_caption, background);
    SetBkMode(dc, TRANSPARENT);

    const int icon_size = Scale(16);
    HICON icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),
                                               MAKEINTRESOURCEW(IDI_PEEK_ICON),
                                               IMAGE_ICON,
                                               icon_size,
                                               icon_size,
                                               LR_DEFAULTCOLOR));
    if (icon)
    {
        const int icon_y = m_caption.top + ((m_caption.bottom - m_caption.top) - icon_size) / 2;
        DrawIconEx(dc, Scale(12), icon_y, icon, icon_size, icon_size, 0, nullptr, DI_NORMAL);
        DestroyIcon(icon);
    }

    HFONT text_font = CreateUiFont(Scale(12), FW_NORMAL);
    HFONT bold_font = CreateUiFont(Scale(12), FW_SEMIBOLD);
    HFONT glyph_font = CreateGlyphFont(Scale(14));
    if (!text_font || !bold_font || !glyph_font)
    {
        if (text_font)
        {
            DeleteObject(text_font);
        }

        if (bold_font)
        {
            DeleteObject(bold_font);
        }

        if (glyph_font)
        {
            DeleteObject(glyph_font);
        }

        return;
    }

    int text_left = Scale(12) + icon_size + Scale(10);
    const int text_right = (m_open_with.left > 0 ? m_open_with.left : m_pin.left) - Scale(8);

    if (m_count > 1)
    {
        wchar_t counter[32]{};
        swprintf_s(counter, L"(%zu/%zu)", m_index + 1, m_count);

        HGDIOBJ previous = SelectObject(dc, bold_font);
        SetTextColor(dc, foreground);
        SIZE counter_size{};
        GetTextExtentPoint32W(dc, counter, static_cast<int>(wcslen(counter)), &counter_size);

        RECT counter_rect{ text_left, m_caption.top, text_left + counter_size.cx, m_caption.bottom };
        DrawTextW(dc, counter, -1, &counter_rect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, previous);

        text_left += counter_size.cx + Scale(8);
    }

    if (text_left < text_right)
    {
        HGDIOBJ previous = SelectObject(dc, text_font);
        SetTextColor(dc, foreground);
        RECT name_rect{ text_left, m_caption.top, text_right, m_caption.bottom };
        DrawTextW(dc, m_name.c_str(), -1, &name_rect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(dc, previous);
    }

    if (!m_app_name.empty())
    {
        if (m_hot == Part::OpenWith)
        {
            FillSolidRect(dc, m_open_with, hover);
        }

        RECT glyph_rect = m_open_with;
        glyph_rect.right = glyph_rect.left + Scale(28);
        DrawGlyph(dc, glyph_font, glyph_rect, L'\xE8E5', foreground);

        HGDIOBJ previous = SelectObject(dc, text_font);
        SetTextColor(dc, foreground);
        const std::wstring label = L"Open with " + m_app_name;
        RECT label_rect{ m_open_with.left + Scale(26), m_open_with.top, m_open_with.right - Scale(6), m_open_with.bottom };
        DrawTextW(dc, label.c_str(), -1, &label_rect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(dc, previous);
    }

    if (m_hot == Part::Pin)
    {
        FillSolidRect(dc, m_pin, hover);
    }

    DrawGlyph(dc, glyph_font, m_pin, m_pinned ? L'\xE77A' : L'\xE718', m_pinned ? accent : foreground);

    if (m_hot == Part::Minimize)
    {
        FillSolidRect(dc, m_minimize, hover);
    }

    DrawGlyph(dc, glyph_font, m_minimize, L'\xE921', foreground);

    if (m_hot == Part::Maximize)
    {
        FillSolidRect(dc, m_maximize, hover);
    }

    DrawGlyph(dc, glyph_font, m_maximize, m_maximized ? L'\xE923' : L'\xE922', foreground);

    if (m_hot == Part::Close)
    {
        FillSolidRect(dc, m_close, close_hover);
    }

    DrawGlyph(dc, glyph_font, m_close, L'\xE8BB', m_hot == Part::Close ? RGB(255, 255, 255) : foreground);

    DeleteObject(text_font);
    DeleteObject(bold_font);
    DeleteObject(glyph_font);
}

TitleBar::Part TitleBar::HitTest(POINT point) const
{
    if (!m_app_name.empty() && PtInRect(&m_open_with, point))
    {
        return Part::OpenWith;
    }

    if (PtInRect(&m_pin, point))
    {
        return Part::Pin;
    }

    if (PtInRect(&m_minimize, point))
    {
        return Part::Minimize;
    }

    if (PtInRect(&m_maximize, point))
    {
        return Part::Maximize;
    }

    if (PtInRect(&m_close, point))
    {
        return Part::Close;
    }

    return Part::None;
}

RECT TitleBar::PartRect(Part part) const
{
    switch (part)
    {
    case Part::OpenWith:
        return m_open_with;
    case Part::Pin:
        return m_pin;
    case Part::Minimize:
        return m_minimize;
    case Part::Maximize:
        return m_maximize;
    case Part::Close:
        return m_close;
    default:
        return {};
    }
}
