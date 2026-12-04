#include "pch.h"
#include "FloatingToolbar.h"
#include "Localization.h"

#include "resource.h"

#include <commctrl.h>

// The tooltip class is not declared by the headers of the current Windows SDK.
#ifndef TOOLTCLASSNAME
#define TOOLTCLASSNAME L"tooltips_class32"
#endif

namespace
{
    constexpr UINT_PTR kIdleTimerId = 1;
    constexpr UINT_PTR kHideTimerId = 2;

    // The toolbar disappears when the pointer did not move for that long.
    constexpr UINT kIdleTimeoutMs = 2500;

    // The delay before the toolbar hides after the pointer left the preview.
    constexpr UINT kHideDelayMs = 220;

    constexpr COLORREF kBarColor = RGB(26, 26, 30);
    constexpr COLORREF kBorderColor = RGB(72, 72, 82);
    constexpr COLORREF kTextColor = RGB(238, 238, 242);
    constexpr COLORREF kDimTextColor = RGB(172, 172, 180);
    constexpr COLORREF kHoverColor = RGB(64, 64, 72);
    constexpr COLORREF kAccentColor = RGB(0, 120, 212);
    constexpr COLORREF kCloseHoverColor = RGB(196, 43, 28);

    // Opacity of the toolbar. The colours are premultiplied with it.
    constexpr BYTE kBarAlpha = 236;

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
                           ANTIALIASED_QUALITY,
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
                           ANTIALIASED_QUALITY,
                           DEFAULT_PITCH | FF_DONTCARE,
                           L"Segoe MDL2 Assets");
    }

    void DrawGlyph(HDC dc, HFONT font, const RECT& rect, wchar_t glyph, COLORREF color)
    {
        HGDIOBJ previous = SelectObject(dc, font);
        SetTextColor(dc, color);
        RECT target = rect;
        DrawTextW(dc, &glyph, 1, &target, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, previous);
    }

    int MeasureText(HDC dc, HFONT font, const std::wstring& text, int max_width)
    {
        if (text.empty())
        {
            return 0;
        }

        HGDIOBJ previous = SelectObject(dc, font);
        RECT rect{ 0, 0, std::max(0, max_width), 0 };
        DrawTextW(dc,
                  text.c_str(),
                  -1,
                  &rect,
                  DT_CALCRECT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(dc, previous);
        return rect.right - rect.left;
    }
}

FloatingToolbar::~FloatingToolbar()
{
    ReleaseSurface();
}

void FloatingToolbar::OnDestroy()
{
    // The tooltip is a separate popup. Deactivate it explicitly and destroy it
    // before the toolbar goes away, so no popup is left above a closed preview.
    if (m_tooltip)
    {
        TOOLINFO info{};
        info.cbSize = sizeof(info);
        info.hwnd = m_hWnd;
        info.uId = static_cast<UINT_PTR>(Part::Close);
        ::SendMessageW(m_tooltip, TTM_TRACKACTIVATE, FALSE, reinterpret_cast<LPARAM>(&info));
        if (::IsWindow(m_tooltip))
        {
            ::DestroyWindow(m_tooltip);
        }
        m_tooltip = nullptr;
    }
    KillTimer(kIdleTimerId);
    KillTimer(kHideTimerId);
}

BOOL FloatingToolbar::Create(HWND owner, HWND anchor, Delegate* delegate)
{
    m_delegate = delegate;
    m_owner = owner;
    m_anchor = anchor;

    m_tooltips.resize(static_cast<size_t>(Part::Close) + 1);

    // An owned window always stays above its owner. WS_EX_NOACTIVATE keeps the preview window
    // focused, so that clicking the toolbar does not dismiss the preview.
    RECT rect{ 0, 0, 320, 44 };
    const HWND window = CWindowImpl::Create(owner,
                                             rect,
                                             L"",
                                             WS_POPUP,
                                             WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED);
    return window != nullptr;
}

int FloatingToolbar::Scale(int value) const
{
    return MulDiv(value, static_cast<int>(m_dpi), 96);
}

int FloatingToolbar::OnCreate(LPCREATESTRUCT)
{
    const UINT dpi = GetDpiForWindow(m_hWnd);
    m_dpi = dpi == 0 ? 96 : dpi;

    m_tooltip = CreateWindowExW(0,
                                TOOLTCLASSNAME,
                                L"",
                                WS_POPUP,
                                0,
                                0,
                                0,
                                0,
                                m_hWnd,
                                nullptr,
                                GetModuleHandleW(nullptr),
                                nullptr);
    if (m_tooltip)
    {
        // Every button gets its own tool, so that the tooltip control finds the button under
        // the pointer by itself. A single tool would always show the text of the button the
        // pointer was on before.
        for (Part part : { Part::OpenWith, Part::Pin, Part::Minimize, Part::Maximize,
                           Part::RotateLeft, Part::RotateRight, Part::Close })
        {
            TOOLINFO info{};
            info.cbSize = sizeof(info);
            info.uFlags = TTF_SUBCLASS | TTF_TRANSPARENT;
            info.hwnd = m_hWnd;
            info.uId = static_cast<UINT_PTR>(part);
            info.hinst = GetModuleHandleW(nullptr);
            info.lpszText = m_tooltips[static_cast<size_t>(part)].data();
            info.rect = { 0, 0, 0, 0 };
            ::SendMessageW(m_tooltip, TTM_ADDTOOL, 0, reinterpret_cast<LPARAM>(&info));
        }
    }

    m_tooltips[static_cast<size_t>(Part::OpenWith)] = i18n::Get(StringId::TooltipOpenWith);
    // The text of the button that opens the file with another program is completed as soon
    // as the toolbar knows the name of the program.
    m_tooltips[static_cast<size_t>(Part::Pin)] = i18n::Get(StringId::TooltipPin);
    m_tooltips[static_cast<size_t>(Part::Minimize)] = i18n::Get(StringId::TooltipMinimize);
    m_tooltips[static_cast<size_t>(Part::Maximize)] = i18n::Get(StringId::TooltipMaximize);
    m_tooltips[static_cast<size_t>(Part::RotateLeft)] = i18n::Get(StringId::TooltipRotateLeft);
    m_tooltips[static_cast<size_t>(Part::RotateRight)] = i18n::Get(StringId::TooltipRotateRight);
    m_tooltips[static_cast<size_t>(Part::Close)] = i18n::Get(StringId::TooltipClose);

    return 0;
}

void FloatingToolbar::SetItem(const FileItem* item, size_t index, size_t count)
{
    m_index = index;
    m_count = count;
    m_name = item ? item->name : std::wstring();
    Layout();
}

void FloatingToolbar::SetPinned(bool pinned)
{
    if (m_pinned == pinned)
    {
        return;
    }

    m_pinned = pinned;
    m_tooltips[static_cast<size_t>(Part::Pin)] =
        i18n::Get(pinned ? StringId::TooltipUnpin : StringId::TooltipPin);
    Layout();
}

void FloatingToolbar::SetMaximized(bool maximized)
{
    if (m_maximized == maximized)
    {
        return;
    }

    m_maximized = maximized;
    m_tooltips[static_cast<size_t>(Part::Maximize)] =
        i18n::Get(maximized ? StringId::TooltipRestore : StringId::TooltipMaximize);
    Layout();
}

void FloatingToolbar::Show()
{
    if (!m_hWnd)
    {
        return;
    }

    KillTimer(kHideTimerId);
    SetTimer(kIdleTimerId, kIdleTimeoutMs, nullptr);

    if (!m_visible)
    {
        m_visible = true;
        ::ShowWindow(m_hWnd, SW_SHOWNOACTIVATE);

        // The surface is only rebuilt when the toolbar appears again, so that moving the
        // pointer over the preview does not redraw it on every step.
        Layout();
    }
}

void FloatingToolbar::Hide()
{
    if (!m_hWnd)
    {
        return;
    }

    KillTimer(kIdleTimerId);
    KillTimer(kHideTimerId);

    // A tracked tooltip is a separate popup window. Hiding the toolbar alone
    // leaves it on screen, so deactivate it before the toolbar disappears.
    if (m_tooltip)
    {
        TOOLINFO info{};
        info.cbSize = sizeof(info);
        info.hwnd = m_hWnd;
        info.uId = static_cast<UINT_PTR>(Part::Close);
        ::SendMessageW(m_tooltip, TTM_TRACKACTIVATE, FALSE, reinterpret_cast<LPARAM>(&info));
    }
    m_hot = Part::None;

    if (m_visible)
    {
        m_visible = false;
        ::ShowWindow(m_hWnd, SW_HIDE);
    }
}

void FloatingToolbar::ScheduleHide()
{
    if (!m_hWnd || !m_visible)
    {
        return;
    }

    SetTimer(kHideTimerId, kHideDelayMs, nullptr);
}

bool FloatingToolbar::EnsureSurface(int width, int height)
{
    if (m_surface_dc && m_surface_width == width && m_surface_height == height)
    {
        return true;
    }

    ReleaseSurface();

    HDC screen = ::GetDC(nullptr);
    if (!screen)
    {
        return false;
    }

    m_surface_dc = CreateCompatibleDC(screen);
    ::ReleaseDC(nullptr, screen);
    if (!m_surface_dc)
    {
        return false;
    }

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;

    m_surface_bitmap = CreateDIBSection(m_surface_dc, &info, DIB_RGB_COLORS, &m_surface_bits, nullptr, 0);
    if (!m_surface_bitmap)
    {
        ReleaseSurface();
        return false;
    }

    m_surface_old_bitmap = SelectObject(m_surface_dc, m_surface_bitmap);
    m_surface_width = width;
    m_surface_height = height;
    return true;
}

void FloatingToolbar::ReleaseSurface()
{
    if (m_surface_dc)
    {
        if (m_surface_old_bitmap)
        {
            SelectObject(m_surface_dc, m_surface_old_bitmap);
            m_surface_old_bitmap = nullptr;
        }

        if (m_surface_bitmap)
        {
            DeleteObject(m_surface_bitmap);
            m_surface_bitmap = nullptr;
        }

        DeleteDC(m_surface_dc);
        m_surface_dc = nullptr;
    }

    m_surface_bits = nullptr;
    m_surface_width = 0;
    m_surface_height = 0;
}

void FloatingToolbar::Layout()
{
    if (!m_hWnd || !m_anchor)
    {
        return;
    }

    RECT client{};
    if (!::GetClientRect(m_anchor, &client))
    {
        return;
    }

    const int area_width = client.right - client.left;
    const int area_height = client.bottom - client.top;
    if (area_width <= 0 || area_height <= 0)
    {
        return;
    }

    const int margin = Scale(12);
    const int height = std::min(Scale(44), area_height);
    const int pad = Scale(12);
    const int gap = Scale(8);
    const int icon_size = Scale(16);
    const int separator = Scale(12);

    const int close_width = Scale(42);
    const int button_width = Scale(38);
    const int pin_width = Scale(34);
    const bool has_open_with = m_delegate && !m_delegate->OpenWithAppName().empty();
    const bool can_rotate = m_delegate && m_delegate->CanRotate();

    const int buttons_width = close_width + button_width + button_width + pin_width +
                              (has_open_with ? button_width : 0) +
                              (can_rotate ? 2 * button_width : 0);

    HFONT text_font = CreateUiFont(Scale(12), FW_NORMAL);
    HFONT bold_font = CreateUiFont(Scale(12), FW_SEMIBOLD);
    if (!text_font || !bold_font)
    {
        if (text_font)
        {
            DeleteObject(text_font);
        }

        if (bold_font)
        {
            DeleteObject(bold_font);
        }

        return;
    }

    HDC measure = ::GetDC(m_hWnd);
    const int available = std::max(Scale(160), area_width - 2 * margin);
    int caption_width = icon_size + gap;

    if (m_count > 1)
    {
        const std::wstring counter = i18n::Format(StringId::CounterFormat,
                                                   std::to_wstring(m_index + 1),
                                                   std::to_wstring(m_count));
        caption_width += MeasureText(measure, bold_font, counter, available) + gap;
    }

    // The name of the file is shortened until the toolbar fits into the window.
    const int name_space = std::max(0, available - buttons_width - 2 * pad - separator - caption_width);
    const int name_width = MeasureText(measure, text_font, m_name, name_space);
    caption_width += name_width;

    if (measure)
    {
        ::ReleaseDC(m_hWnd, measure);
    }

    const int width = std::min(available, 2 * pad + separator + caption_width + buttons_width);
    if (width <= 0 || height <= 0)
    {
        DeleteObject(text_font);
        DeleteObject(bold_font);
        return;
    }

    // The buttons are placed from the right to the left, the caption uses the rest.
    int right = width - pad;
    m_close = { right - close_width, 0, right, height };
    right = m_close.left;
    m_maximize = { right - button_width, 0, right, height };
    right = m_maximize.left;
    m_minimize = { right - button_width, 0, right, height };
    right = m_minimize.left;
    m_rotate_left = {};
    m_rotate_right = {};
    if (can_rotate)
    {
        m_rotate_right = { right - button_width, 0, right, height };
        right = m_rotate_right.left;
        m_rotate_left = { right - button_width, 0, right, height };
        right = m_rotate_left.left;
    }

    m_pin = { right - pin_width, 0, right, height };
    right = m_pin.left;
    m_open_with = {};
    if (has_open_with)
    {
        m_open_with = { right - button_width, 0, right, height };
        right = m_open_with.left;
    }

    const int caption_right = right - separator;
    m_caption = { pad, 0, std::max(pad, caption_right), height };

    DeleteObject(text_font);
    DeleteObject(bold_font);

    UpdateTooltips();

    if (!EnsureSurface(width, height))
    {
        return;
    }

    Render();
}

void FloatingToolbar::Render()
{
    if (!m_hWnd || !m_surface_dc || !m_surface_bits)
    {
        return;
    }

    const int width = m_surface_width;
    const int height = m_surface_height;

    // Start from a transparent surface.
    memset(m_surface_bits, 0, static_cast<size_t>(width) * height * 4);

    PaintBackground(m_surface_dc);
    PaintCaption(m_surface_dc);
    PaintButtons(m_surface_dc);

    ApplyAlphaMask();

    // The toolbar has to follow the topmost state of the window it belongs to, otherwise a
    // space activated preview would cover it.
    const LONG owner_style = m_owner ? ::GetWindowLongW(m_owner, GWL_EXSTYLE) : 0;
    const bool topmost = (owner_style & WS_EX_TOPMOST) != 0;

    RECT anchor_client{};
    ::GetClientRect(m_anchor, &anchor_client);
    POINT origin{ 0, 0 };
    ::ClientToScreen(m_anchor, &origin);

    const int area_width = anchor_client.right - anchor_client.left;
    const int margin = Scale(12);
    const int left = origin.x + std::max(0, (area_width - width) / 2);
    const int top = origin.y + margin;

    POINT destination{ left, top };
    SIZE size{ width, height };
    POINT source{ 0, 0 };
    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat = AC_SRC_ALPHA;

    HDC screen = ::GetDC(nullptr);
    const BOOL updated = UpdateLayeredWindow(m_hWnd,
                                             screen,
                                             &destination,
                                             &size,
                                             m_surface_dc,
                                             &source,
                                             0,
                                             &blend,
                                             ULW_ALPHA);
    ::ReleaseDC(nullptr, screen);
    if (!updated)
    {
        return;
    }

    ::SetWindowPos(m_hWnd,
                   topmost ? HWND_TOPMOST : HWND_NOTOPMOST,
                   left,
                   top,
                   width,
                   height,
                   SWP_NOACTIVATE);
}

void FloatingToolbar::ApplyAlphaMask()
{
    const int width = m_surface_width;
    const int height = m_surface_height;
    const int radius = Scale(11);

    auto* pixels = static_cast<unsigned char*>(m_surface_bits);
    for (int y = 0; y < height; ++y)
    {
        for (int x = 0; x < width; ++x)
        {
            const double center_x = (x < radius) ? radius : (x > width - 1 - radius ? width - 1 - radius : x);
            const double center_y = (y < radius) ? radius : (y > height - 1 - radius ? height - 1 - radius : y);
            const double distance = std::hypot(static_cast<double>(x - center_x), static_cast<double>(y - center_y));

            double coverage = radius + 0.5 - distance;
            coverage = std::clamp(coverage, 0.0, 1.0);

            const BYTE alpha = static_cast<BYTE>(kBarAlpha * coverage);
            unsigned char* pixel = pixels + (static_cast<size_t>(y) * width + x) * 4;
            if (alpha == 0)
            {
                pixel[0] = 0;
                pixel[1] = 0;
                pixel[2] = 0;
                pixel[3] = 0;
                continue;
            }

            // The colours have to be premultiplied with the alpha.
            for (int channel = 0; channel < 3; ++channel)
            {
                pixel[channel] = static_cast<unsigned char>((pixel[channel] * alpha + 127) / 255);
            }

            pixel[3] = alpha;
        }
    }
}

void FloatingToolbar::PaintBackground(HDC dc)
{
    HBRUSH brush = CreateSolidBrush(kBarColor);
    HGDIOBJ previous_brush = SelectObject(dc, brush);

    HPEN pen = CreatePen(PS_SOLID, 1, kBorderColor);
    HGDIOBJ previous_pen = SelectObject(dc, pen);

    const int diameter = Scale(11);
    RoundRect(dc, 0, 0, m_surface_width, m_surface_height, diameter, diameter);

    SelectObject(dc, previous_pen);
    SelectObject(dc, previous_brush);
    DeleteObject(pen);
    DeleteObject(brush);
}

void FloatingToolbar::PaintCaption(HDC dc)
{
    if (m_caption.right <= m_caption.left)
    {
        return;
    }

    const int gap = Scale(8);
    const int icon_size = Scale(16);

    int left = m_caption.left;

    HICON icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),
                                               MAKEINTRESOURCEW(IDI_PEEK_ICON),
                                               IMAGE_ICON,
                                               icon_size,
                                               icon_size,
                                               LR_DEFAULTCOLOR));
    if (icon)
    {
        const int icon_y = (m_caption.bottom - m_caption.top - icon_size) / 2;
        DrawIconEx(dc, left, icon_y, icon, icon_size, icon_size, 0, nullptr, DI_NORMAL);
        DestroyIcon(icon);
    }

    left += icon_size + gap;

    HFONT text_font = CreateUiFont(Scale(12), FW_NORMAL);
    HFONT bold_font = CreateUiFont(Scale(12), FW_SEMIBOLD);
    if (!text_font || !bold_font)
    {
        if (text_font)
        {
            DeleteObject(text_font);
        }

        if (bold_font)
        {
            DeleteObject(bold_font);
        }

        return;
    }

    SetBkMode(dc, TRANSPARENT);

    if (m_count > 1)
    {
        const std::wstring counter = i18n::Format(StringId::CounterFormat,
                                                   std::to_wstring(m_index + 1),
                                                   std::to_wstring(m_count));

        HGDIOBJ previous = SelectObject(dc, bold_font);
        SetTextColor(dc, kTextColor);

        SIZE size{};
        GetTextExtentPoint32W(dc, counter.c_str(), static_cast<int>(counter.size()), &size);

        RECT rect{ left, m_caption.top, left + size.cx, m_caption.bottom };
        DrawTextW(dc, counter.c_str(), -1, &rect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, previous);

        left += size.cx + gap;
    }

    if (!m_name.empty() && left < m_caption.right)
    {
        HGDIOBJ previous = SelectObject(dc, text_font);
        SetTextColor(dc, kTextColor);

        RECT rect{ left, m_caption.top, m_caption.right, m_caption.bottom };
        DrawTextW(dc,
                  m_name.c_str(),
                  -1,
                  &rect,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(dc, previous);
    }

    DeleteObject(text_font);
    DeleteObject(bold_font);
}

void FloatingToolbar::PaintButton(HDC dc,
                                   const RECT& rect,
                                   wchar_t glyph,
                                   COLORREF color,
                                   bool hot,
                                   COLORREF hover_color)
{
    if (rect.right <= rect.left)
    {
        return;
    }

    if (hot)
    {
        HBRUSH brush = CreateSolidBrush(hover_color);
        HGDIOBJ previous_brush = SelectObject(dc, brush);
        HGDIOBJ previous_pen = SelectObject(dc, GetStockObject(NULL_PEN));
        const int radius = Scale(6);
        RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, radius, radius);
        SelectObject(dc, previous_pen);
        SelectObject(dc, previous_brush);
        DeleteObject(brush);
    }

    HFONT glyph_font = CreateGlyphFont(Scale(14));
    if (!glyph_font)
    {
        return;
    }

    DrawGlyph(dc, glyph_font, rect, glyph, color);
    DeleteObject(glyph_font);
}

void FloatingToolbar::PaintButtons(HDC dc)
{
    if (m_delegate && !m_delegate->OpenWithAppName().empty())
    {
        PaintButton(dc,
                    m_open_with,
                    L'\xE8E5',
                    m_hot == Part::OpenWith ? kTextColor : kDimTextColor,
                    m_hot == Part::OpenWith,
                    kHoverColor);
    }

    PaintButton(dc,
                m_pin,
                m_pinned ? L'\xE77A' : L'\xE718',
                m_pinned ? kAccentColor : kTextColor,
                m_hot == Part::Pin,
                kHoverColor);
    PaintButton(dc, m_minimize, L'\xE921', kTextColor, m_hot == Part::Minimize, kHoverColor);
    PaintButton(dc,
                m_maximize,
                m_maximized ? L'\xE923' : L'\xE922',
                kTextColor,
                m_hot == Part::Maximize,
                kHoverColor);
    // Segoe MDL2's RotateMapRight/Left glyphs render opposite to their names in this
    // toolbar's context, so the visual direction is swapped here.
    PaintButton(dc,
                m_rotate_left,
                L'\xE80C',
                kTextColor,
                m_hot == Part::RotateLeft,
                kHoverColor);
    PaintButton(dc,
                m_rotate_right,
                L'\xE80D',
                kTextColor,
                m_hot == Part::RotateRight,
                kHoverColor);
    PaintButton(dc,
                m_close,
                L'\xE8BB',
                m_hot == Part::Close ? RGB(255, 255, 255) : kTextColor,
                m_hot == Part::Close,
                kCloseHoverColor);
}

FloatingToolbar::Part FloatingToolbar::HitTest(POINT point) const
{
    if (m_close.right > m_close.left && PtInRect(&m_close, point))
    {
        return Part::Close;
    }

    if (m_maximize.right > m_maximize.left && PtInRect(&m_maximize, point))
    {
        return Part::Maximize;
    }

    if (m_minimize.right > m_minimize.left && PtInRect(&m_minimize, point))
    {
        return Part::Minimize;
    }

    if (m_rotate_left.right > m_rotate_left.left && PtInRect(&m_rotate_left, point))
    {
        return Part::RotateLeft;
    }

    if (m_rotate_right.right > m_rotate_right.left && PtInRect(&m_rotate_right, point))
    {
        return Part::RotateRight;
    }

    if (m_pin.right > m_pin.left && PtInRect(&m_pin, point))
    {
        return Part::Pin;
    }

    if (m_open_with.right > m_open_with.left && PtInRect(&m_open_with, point))
    {
        return Part::OpenWith;
    }

    if (m_caption.right > m_caption.left && PtInRect(&m_caption, point))
    {
        return Part::Caption;
    }

    return Part::None;
}

void FloatingToolbar::UpdateHotPart(POINT point)
{
    const Part part = HitTest(point);
    if (part == m_hot)
    {
        return;
    }

    m_hot = part;
    ShowTooltip(part);
    Render();
}

void FloatingToolbar::UpdateTooltips()
{
    if (!m_tooltip)
    {
        return;
    }

    // The name of the application that opens the file is only known when the toolbar is
    // built, so the text of that button changes from time to time.
    if (m_delegate)
    {
        m_tooltips[static_cast<size_t>(Part::OpenWith)] =
            i18n::Format(StringId::TooltipOpenWith, m_delegate->OpenWithAppName());
    }

    // The position of the buttons is only known after the layout, so the tools get their
    // rectangles every time it changes.
    for (Part part : { Part::OpenWith, Part::Pin, Part::Minimize, Part::Maximize,
                       Part::RotateLeft, Part::RotateRight, Part::Close })
    {
        TOOLINFO info{};
        info.cbSize = sizeof(info);
        info.uFlags = TTF_SUBCLASS | TTF_TRANSPARENT;
        info.hwnd = m_hWnd;
        info.uId = static_cast<UINT_PTR>(part);
        info.hinst = GetModuleHandleW(nullptr);
        info.lpszText = m_tooltips[static_cast<size_t>(part)].data();
        info.rect = PartRect(part);
        ::SendMessageW(m_tooltip, TTM_UPDATETIPTEXT, 0, reinterpret_cast<LPARAM>(&info));
    }
}

void FloatingToolbar::ShowTooltip(Part part)
{
    if (!m_tooltip)
    {
        return;
    }

    if (part == Part::None || part == Part::Caption)
    {
        // TTM_TRACKACTIVATE needs the id of a registered tool. Part::None is not
        // registered, so use any real one - the tooltip control deactivates
        // whichever tracked tool is active regardless of the id passed here.
        TOOLINFO info{};
        info.cbSize = sizeof(info);
        info.hwnd = m_hWnd;
        info.uId = static_cast<UINT_PTR>(Part::Close);
        ::SendMessageW(m_tooltip, TTM_TRACKACTIVATE, FALSE, reinterpret_cast<LPARAM>(&info));
        return;
    }

    std::wstring text = m_tooltips[static_cast<size_t>(part)];
    if (part == Part::OpenWith && m_delegate)
    {
        text = i18n::Format(StringId::TooltipOpenWith, m_delegate->OpenWithAppName());
    }

    m_tooltip_text = std::move(text);

    TOOLINFO info{};
    info.cbSize = sizeof(info);
    info.uFlags = TTF_SUBCLASS | TTF_TRANSPARENT;
    info.hwnd = m_hWnd;
    info.uId = static_cast<UINT_PTR>(part);
    info.hinst = GetModuleHandleW(nullptr);
    info.lpszText = m_tooltip_text.data();
    info.rect = PartRect(part);
    ::SendMessageW(m_tooltip, TTM_TRACKACTIVATE, TRUE, reinterpret_cast<LPARAM>(&info));
}

RECT FloatingToolbar::PartRect(Part part) const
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
    case Part::RotateLeft:
        return m_rotate_left;
    case Part::RotateRight:
        return m_rotate_right;
    case Part::Close:
        return m_close;
    default:
        return {};
    }
}

BOOL FloatingToolbar::OnEraseBackground(HDC)
{
    // The toolbar is drawn into its own surface, there is nothing to erase.
    return TRUE;
}

void FloatingToolbar::OnTimer(UINT_PTR timer)
{
    if (timer == kHideTimerId)
    {
        KillTimer(kHideTimerId);
        Hide();
        return;
    }

    if (timer == kIdleTimerId)
    {
        // The pointer did not move for a while, so the toolbar hides itself.
        Hide();
    }
}

void FloatingToolbar::OnMouseMove(UINT, CPoint point)
{
    if (!m_mouse_tracked)
    {
        TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE, m_hWnd, 0 };
        TrackMouseEvent(&track);
        m_mouse_tracked = true;
    }

    // Moving inside the toolbar keeps it open.
    KillTimer(kHideTimerId);
    SetTimer(kIdleTimerId, kIdleTimeoutMs, nullptr);
    UpdateHotPart(point);
}

void FloatingToolbar::OnMouseLeave()
{
    m_mouse_tracked = false;
    if (m_hot != Part::None)
    {
        m_hot = Part::None;
        ShowTooltip(Part::None);
        Render();
    }

    ScheduleHide();
}

void FloatingToolbar::OnLButtonDown(UINT, CPoint point)
{
    const Part part = HitTest(point);
    if (part == Part::Caption)
    {
        // The name of the file acts as the drag handle of the window, because the window has
        // no title bar.
        if (m_owner)
        {
            ::SendMessageW(m_owner, WM_NCLBUTTONDOWN, HTCAPTION, 0);
        }

        return;
    }

    if (part != Part::None)
    {
        SetCapture();
    }
}

void FloatingToolbar::OnLButtonDoubleClick(UINT, CPoint point)
{
    if (HitTest(point) == Part::Caption && m_owner)
    {
        ::SendMessageW(m_owner, WM_NCLBUTTONDBLCLK, HTCAPTION, 0);
    }
}

void FloatingToolbar::OnLButtonUp(UINT, CPoint point)
{
    if (GetCapture() == m_hWnd)
    {
        ReleaseCapture();
    }

    const Part part = HitTest(point);
    if (!m_delegate)
    {
        return;
    }

    switch (part)
    {
    case Part::OpenWith:
        m_delegate->OnToolbarOpenWith();
        break;
    case Part::Pin:
        m_delegate->OnToolbarTogglePin();
        break;
    case Part::Minimize:
        m_delegate->OnToolbarMinimize();
        break;
    case Part::Maximize:
        m_delegate->OnToolbarToggleMaximize();
        break;
    case Part::RotateLeft:
        m_delegate->OnToolbarRotate(-1);
        break;
    case Part::RotateRight:
        m_delegate->OnToolbarRotate(1);
        break;
    case Part::Close:
        m_delegate->OnToolbarClose();
        break;
    default:
        break;
    }
}

void FloatingToolbar::ResetHotPart()
{
    if (m_hot == Part::None)
    {
        return;
    }

    m_hot = Part::None;
    Render();
}

BOOL FloatingToolbar::OnSetCursor(HWND, UINT hit_test, UINT)
{
    if (hit_test == HTCLIENT)
    {
        ::SetCursor(::LoadCursorW(nullptr, IDC_HAND));
    }

    return TRUE;
}

LRESULT FloatingToolbar::OnMouseActivate(HWND, UINT, UINT)
{
    return MA_NOACTIVATE;
}
