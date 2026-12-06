#include "pch.h"
#include "TitleBar.h"

#include "resource.h"

namespace
{
    constexpr int kSystemButtonWidth = 46;
    constexpr int kExtraButtonWidth = 34;
    // Character height of the icon font. The glyphs fill more than their nominal size (the
    // 13 px font drew 16 px marks), so 10 px gives the ~12 px marks of a native title bar.
    constexpr int kGlyphSize = 10;
    constexpr int kIconSize = 16;
    constexpr int kLeftPadding = 10;
    constexpr int kIconGap = 8;
    constexpr int kGroupGap = 6;

    constexpr COLORREF kLightBackground = RGB(243, 243, 243);
    constexpr COLORREF kDarkBackground = RGB(32, 32, 32);
    constexpr COLORREF kLightText = RGB(32, 32, 32);
    constexpr COLORREF kDarkText = RGB(255, 255, 255);
    constexpr COLORREF kLightInactiveText = RGB(120, 120, 120);
    constexpr COLORREF kDarkInactiveText = RGB(160, 160, 160);
    constexpr COLORREF kLightHover = RGB(229, 229, 229);
    constexpr COLORREF kDarkHover = RGB(58, 58, 58);
    constexpr COLORREF kCloseHover = RGB(196, 43, 28);
    constexpr COLORREF kAccent = RGB(0, 120, 212);

    int CALLBACK CollectFont(const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM lparam)
    {
        *reinterpret_cast<bool*>(lparam) = true;
        return 0;
    }

    bool HasFontFace(const wchar_t* face)
    {
        HDC dc = GetDC(nullptr);
        if (!dc)
        {
            return false;
        }

        LOGFONTW query{};
        query.lfCharSet = DEFAULT_CHARSET;
        wcscpy_s(query.lfFaceName, face);

        bool found = false;
        EnumFontFamiliesExW(dc, &query, CollectFont, reinterpret_cast<LPARAM>(&found), 0);
        ReleaseDC(nullptr, dc);
        return found;
    }

    // Segoe Fluent Icons ships with Windows 11, Segoe MDL2 Assets with Windows 10.
    const wchar_t* GlyphFace()
    {
        static const wchar_t* face =
            HasFontFace(L"Segoe Fluent Icons") ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets";
        return face;
    }

    wchar_t GlyphFor(TitleBar::Part part, bool pinned, bool maximized)
    {
        switch (part)
        {
        case TitleBar::Part::OpenWith:
            return L'\xE8E5';
        case TitleBar::Part::Pin:
            return pinned ? L'\xE77A' : L'\xE718';
        // The two rotate glyphs render opposite to their names, so they are swapped here.
        case TitleBar::Part::RotateLeft:
            return L'\xE80C';
        case TitleBar::Part::RotateRight:
            return L'\xE80D';
        case TitleBar::Part::Minimize:
            return L'\xE921';
        case TitleBar::Part::Maximize:
            return maximized ? L'\xE923' : L'\xE922';
        case TitleBar::Part::Close:
            return L'\xE8BB';
        default:
            return L' ';
        }
    }
}

TitleBar::~TitleBar()
{
    if (m_text_font)
    {
        DeleteObject(m_text_font);
    }

    if (m_glyph_font)
    {
        DeleteObject(m_glyph_font);
    }
}

int TitleBar::Scale(int value) const
{
    return MulDiv(value, static_cast<int>(m_dpi), 96);
}

int TitleBar::Height(HWND window) const
{
    const UINT dpi = window ? GetDpiForWindow(window) : 96;
    const int height = GetSystemMetricsForDpi(SM_CYCAPTION, dpi == 0 ? 96 : dpi);
    return std::max(height, MulDiv(32, static_cast<int>(dpi == 0 ? 96 : dpi), 96));
}

void TitleBar::EnsureFonts(HWND window)
{
    const UINT dpi = window ? GetDpiForWindow(window) : 96;
    const UINT effective = dpi == 0 ? 96 : dpi;
    if (m_text_font && effective == m_dpi)
    {
        return;
    }

    m_dpi = effective;

    if (m_text_font)
    {
        DeleteObject(m_text_font);
    }

    if (m_glyph_font)
    {
        DeleteObject(m_glyph_font);
    }

    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, m_dpi))
    {
        m_text_font = CreateFontIndirectW(&metrics.lfCaptionFont);
    }

    m_glyph_font = CreateFontW(-Scale(kGlyphSize),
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
                               ANTIALIASED_QUALITY,
                               DEFAULT_PITCH | FF_DONTCARE,
                               GlyphFace());
}

void TitleBar::SetState(HWND window, const State& state)
{
    m_window = window;

    const bool same = state.open_with == m_state.open_with &&
                      state.can_rotate == m_state.can_rotate &&
                      state.pinned == m_state.pinned &&
                      state.maximized == m_state.maximized && state.active == m_state.active;
    if (same)
    {
        return;
    }

    m_state = state;

    if (window)
    {
        RECT client{};
        GetClientRect(window, &client);
        Layout(window, client.right);
        InvalidateRect(window, &m_strip, FALSE);
    }
}

void TitleBar::SetDarkMode(HWND window, bool dark)
{
    if (m_dark == dark)
    {
        return;
    }

    m_dark = dark;
    if (window)
    {
        InvalidateRect(window, &m_strip, FALSE);
    }
}

void TitleBar::Layout(HWND window, int width)
{
    m_window = window;
    EnsureFonts(window);

    const int height = Height(window);
    m_strip = { 0, 0, std::max(0, width), height };
    m_slots.clear();

    if (width <= 0)
    {
        m_title = {};
        return;
    }

    const int system_width = Scale(kSystemButtonWidth);
    const int extra_width = Scale(kExtraButtonWidth);
    int right = width - Scale(4);

    auto place = [&](Part part, int part_width)
    {
        Slot slot;
        slot.part = part;
        slot.rect = { right - part_width, 0, right, height };
        m_slots.push_back(slot);
        right -= part_width;
    };

    place(Part::Close, system_width);
    place(Part::Maximize, system_width);
    place(Part::Minimize, system_width);

    right -= Scale(kGroupGap);

    if (m_state.can_rotate)
    {
        place(Part::RotateRight, extra_width);
        place(Part::RotateLeft, extra_width);
    }

    place(Part::Pin, extra_width);

    if (m_state.open_with)
    {
        place(Part::OpenWith, extra_width);
    }

    const int icon_size = Scale(kIconSize);
    const int text_left = Scale(kLeftPadding) + icon_size + Scale(kIconGap);
    m_title = { text_left, 0, std::max(text_left, right - Scale(kIconGap)), height };
}

void TitleBar::Paint(HWND window, HDC dc, const std::wstring& title)
{
    if (!window || !dc || m_strip.right <= m_strip.left)
    {
        return;
    }

    EnsureFonts(window);

    const COLORREF background = m_dark ? kDarkBackground : kLightBackground;
    HBRUSH brush = CreateSolidBrush(background);
    if (brush)
    {
        FillRect(dc, &m_strip, brush);
        DeleteObject(brush);
    }

    const int icon_size = Scale(kIconSize);
    HICON icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),
                                               MAKEINTRESOURCEW(IDI_PEEK_ICON),
                                               IMAGE_ICON,
                                               icon_size,
                                               icon_size,
                                               LR_DEFAULTCOLOR));
    if (icon)
    {
        const int icon_y = (m_strip.bottom - m_strip.top - icon_size) / 2;
        DrawIconEx(dc, Scale(kLeftPadding), icon_y, icon, icon_size, icon_size, 0, nullptr, DI_NORMAL);
        DestroyIcon(icon);
    }

    const COLORREF text_color = m_state.active ? (m_dark ? kDarkText : kLightText)
                                               : (m_dark ? kDarkInactiveText : kLightInactiveText);

    SetBkMode(dc, TRANSPARENT);

    if (!title.empty() && m_title.right > m_title.left)
    {
        HGDIOBJ previous = m_text_font ? SelectObject(dc, m_text_font) : nullptr;
        SetTextColor(dc, text_color);

        RECT rect = m_title;
        DrawTextW(dc,
                  title.c_str(),
                  -1,
                  &rect,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

        if (previous)
        {
            SelectObject(dc, previous);
        }
    }

    if (m_glyph_font)
    {
        HGDIOBJ previous = SelectObject(dc, m_glyph_font);

        // Icon glyphs carry their own bearings and sit above the baseline, so DT_VCENTER
        // (which centres the font cell, descender included) leaves them visibly low. Draw the
        // glyph on its baseline and centre its visible outline instead.
        const MAT2 identity = { { 0, 1 }, { 0, 0 }, { 0, 0 }, { 0, 1 } };
        const UINT previous_align = SetTextAlign(dc, TA_LEFT | TA_BASELINE);
        auto draw_glyph = [&](const RECT& target, wchar_t code)
        {
            GLYPHMETRICS metrics{};
            if (GetGlyphOutlineW(dc, code, GGO_METRICS, &metrics, 0, nullptr, &identity) != GDI_ERROR &&
                metrics.gmBlackBoxX > 0 && metrics.gmBlackBoxY > 0)
            {
                const int center_x = (target.left + target.right) / 2;
                const int center_y = (target.top + target.bottom) / 2;
                const int x = center_x - metrics.gmptGlyphOrigin.x -
                              static_cast<int>(metrics.gmBlackBoxX) / 2;
                const int baseline = center_y + metrics.gmptGlyphOrigin.y -
                                     static_cast<int>(metrics.gmBlackBoxY) / 2;
                TextOutW(dc, x, baseline, &code, 1);
                return;
            }

            RECT rect = target;
            DrawTextW(dc, &code, 1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        };

        for (const Slot& slot : m_slots)
        {
            const bool close = slot.part == Part::Close;
            COLORREF glyph = text_color;

            if (slot.part == Part::Pin && m_state.pinned)
            {
                glyph = kAccent;
            }

            if (slot.part == m_hot)
            {
                const COLORREF hover = close ? kCloseHover : (m_dark ? kDarkHover : kLightHover);
                HBRUSH hover_brush = CreateSolidBrush(hover);
                if (hover_brush)
                {
                    FillRect(dc, &slot.rect, hover_brush);
                    DeleteObject(hover_brush);
                }

                if (close)
                {
                    glyph = RGB(255, 255, 255);
                }
            }

            SetTextColor(dc, glyph);
            draw_glyph(slot.rect, GlyphFor(slot.part, m_state.pinned, m_state.maximized));
        }

        if (previous_align != GDI_ERROR)
        {
            SetTextAlign(dc, previous_align);
        }

        SelectObject(dc, previous);
    }
}

TitleBar::Part TitleBar::HitTest(POINT client_point) const
{
    if (!PtInRect(&m_strip, client_point))
    {
        return Part::None;
    }

    for (const Slot& slot : m_slots)
    {
        if (PtInRect(&slot.rect, client_point))
        {
            return slot.part;
        }
    }

    return Part::Title;
}

void TitleBar::SetHot(HWND window, Part part)
{
    if (m_hot == part)
    {
        return;
    }

    m_hot = part;
    if (window)
    {
        InvalidateRect(window, &m_strip, FALSE);
    }
}
