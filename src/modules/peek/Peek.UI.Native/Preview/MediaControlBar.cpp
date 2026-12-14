#include "pch.h"
#include "MediaControlBar.h"
#include "Localization.h"

#include <cmath>

namespace
{
    constexpr UINT_PTR kUpdateTimerId = 1;
    constexpr UINT_PTR kHideTimerId = 2;
    constexpr UINT kUpdateIntervalMs = 250;
    constexpr UINT kHideDelayMs = 220;

    constexpr UINT_PTR kSpeedCommandBase = 40001;

    // The playback speeds offered by the speed selector.
    constexpr double kPlaybackRates[] = { 0.5, 1.0, 1.5, 2.0, 3.0 };

    constexpr COLORREF kBarColor = RGB(26, 26, 30);
    constexpr COLORREF kBorderColor = RGB(72, 72, 82);
    constexpr COLORREF kTextColor = RGB(238, 238, 242);
    constexpr COLORREF kDimTextColor = RGB(172, 172, 180);
    constexpr COLORREF kTrackColor = RGB(92, 92, 100);
    constexpr COLORREF kPlayedColor = RGB(242, 242, 246);
    constexpr COLORREF kHoverColor = RGB(64, 64, 72);

    // Opacity of the bar. The colours are premultiplied with it.
    constexpr BYTE kBarAlpha = 236;

    std::wstring FormatTime(double seconds)
    {
        if (!std::isfinite(seconds) || seconds < 0)
        {
            return L"--:--";
        }

        const long total = static_cast<long>(seconds);
        const long hours = total / 3600;
        const long minutes = (total % 3600) / 60;
        const long rest = total % 60;

        wchar_t buffer[32]{};
        if (hours > 0)
        {
            swprintf_s(buffer, L"%ld:%02ld:%02ld", hours, minutes, rest);
        }
        else
        {
            swprintf_s(buffer, L"%ld:%02ld", minutes, rest);
        }

        return buffer;
    }

    std::wstring FormatRate(double rate)
    {
        wchar_t buffer[16]{};
        if (std::abs(rate - 1.0) < 0.01)
        {
            swprintf_s(buffer, L"1x");
        }
        else
        {
            swprintf_s(buffer, L"%.1fx", rate);
        }

        return buffer;
    }
}

MediaControlBar::~MediaControlBar()
{
    if (m_tooltip.IsWindow())
    {
        m_tooltip.DestroyWindow();
    }
    ReleaseSurface();
}

BOOL MediaControlBar::Create(HWND owner, HWND anchor, Delegate* delegate)
{
    m_delegate = delegate;
    m_owner = owner;
    m_anchor = anchor;

    // An owned window always stays above its owner. WS_EX_NOACTIVATE keeps the preview window
    // focused, so clicking the controls does not dismiss the preview.
    RECT rect{ 0, 0, 560, 48 };
    const HWND window = CWindowImpl::Create(owner,
                                             rect,
                                             L"",
                                             WS_POPUP,
                                             WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED);
    if (!window)
    {
        return false;
    }

    return true;
}

int MediaControlBar::Scale(int value) const
{
    return MulDiv(value, static_cast<int>(m_dpi), 96);
}

int MediaControlBar::OnCreate(LPCREATESTRUCT)
{
    const UINT dpi = GetDpiForWindow(m_hWnd);
    m_dpi = dpi == 0 ? 96 : dpi;

    m_tooltip.Create(m_hWnd,
                     nullptr,
                     nullptr,
                     TTS_NOPREFIX | TTS_ALWAYSTIP,
                     WS_EX_TOPMOST);
    m_tooltip.SetDelayTime(TTDT_INITIAL, 350);
    // The info tip contains a path and several property lines.
    m_tooltip.SetMaxTipWidth(Scale(460));
    return 0;
}

void MediaControlBar::Show()
{
    if (!m_hWnd)
    {
        return;
    }

    KillTimer(kHideTimerId);

    if (!m_visible)
    {
        m_visible = true;
        ::ShowWindow(m_hWnd, SW_SHOWNOACTIVATE);
    }

    SetTimer(kUpdateTimerId, kUpdateIntervalMs, nullptr);
    UpdateState();
}

void MediaControlBar::Hide()
{
    if (!m_hWnd)
    {
        return;
    }

    KillTimer(kUpdateTimerId);
    KillTimer(kHideTimerId);

    if (m_visible)
    {
        m_visible = false;
        ::ShowWindow(m_hWnd, SW_HIDE);
    }
}

void MediaControlBar::ScheduleHide()
{
    if (!m_hWnd || !m_visible)
    {
        return;
    }

    SetTimer(kHideTimerId, kHideDelayMs, nullptr);
}

bool MediaControlBar::EnsureSurface(int width, int height)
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

void MediaControlBar::ReleaseSurface()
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

void MediaControlBar::Layout()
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

    POINT origin{ 0, 0 };
    if (!::ClientToScreen(m_anchor, &origin))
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
    const int height = std::min(Scale(48), area_height);
    const int max_width = Scale(560);
    const int min_width = Scale(320);

    int width = std::min(area_width - 2 * margin, max_width);
    if (width < min_width)
    {
        width = std::min(min_width, area_width - 2 * margin);
    }

    if (width <= 0 || height <= 0)
    {
        return;
    }

    // The rectangles below are relative to the client area of the bar itself.
    const int pad = Scale(10);
    const int play_size = Scale(30);
    m_play_rect = { pad, (height - play_size) / 2, pad + play_size, (height + play_size) / 2 };

    const int button_size = Scale(30);
    const int button_gap = Scale(4);
    m_open_with_rect = {};
    m_pin_rect = {};
    m_info_rect = {};
    int action_right = width - pad;

    // The info button occupies the rightmost slot of the bar.
    if (!m_info_text.empty())
    {
        m_info_rect = { action_right - button_size,
                        (height - button_size) / 2,
                        action_right,
                        (height + button_size) / 2 };
        action_right = m_info_rect.left - button_gap;
    }

    if (m_open_with)
    {
        m_open_with_rect = { action_right - button_size,
                             (height - button_size) / 2,
                             action_right,
                             (height + button_size) / 2 };
        action_right = m_open_with_rect.left - button_gap;
    }

    m_pin_rect = { action_right - button_size,
                   (height - button_size) / 2,
                   action_right,
                   (height + button_size) / 2 };

    const int speed_width = Scale(46);
    const int speed_height = Scale(26);
    m_speed_rect = { m_pin_rect.left - button_gap - speed_width,
                     (height - speed_height) / 2,
                     m_pin_rect.left - button_gap,
                     (height + speed_height) / 2 };

    const int time_width = Scale(102);
    m_time_rect = { m_play_rect.right + pad, 0, m_play_rect.right + pad + time_width, height };

    const int track_height = Scale(4);
    const int progress_left = m_time_rect.right + Scale(12);
    const int progress_right = m_speed_rect.left - Scale(12);
    m_progress_rect = { progress_left,
                        (height - track_height) / 2,
                        std::max(progress_left + track_height, progress_right),
                        (height + track_height) / 2 };

    if (!EnsureSurface(width, height))
    {
        return;
    }

    Render();

    if (width != m_tooltip_width || height != m_tooltip_height)
    {
        m_tooltip_width = width;
        m_tooltip_height = height;
        RebuildTooltips();
    }
}

void MediaControlBar::RebuildTooltips()
{
    if (!m_tooltip.IsWindow())
    {
        return;
    }

    struct Tool
    {
        Part part;
        RECT rect;
    };

    const Tool tools[] = {
        { Part::PlayPause, m_play_rect },
        { Part::Progress, m_progress_rect },
        { Part::Speed, m_speed_rect },
        { Part::OpenWith, m_open_with_rect },
        { Part::Pin, m_pin_rect },
        { Part::Info, m_info_rect },
    };

    // Keep the old buffers alive until every tool has been replaced.
    std::vector<std::vector<wchar_t>> new_texts;
    for (const auto& tool : tools)
    {
        if (tool.rect.left >= tool.rect.right)
        {
            continue;
        }

        const UINT_PTR id = static_cast<UINT_PTR>(tool.part) + 1;
        m_tooltip.DelTool(m_hWnd, id);

        TOOLINFOW info{};
        info.cbSize = sizeof(info);
        info.uFlags = TTF_SUBCLASS;
        info.hwnd = m_hWnd;
        info.uId = id;
        info.rect = tool.rect;
        const std::wstring value = TooltipText(tool.part);
        std::vector<wchar_t> text(value.begin(), value.end());
        text.push_back(L'\0');
        new_texts.push_back(std::move(text));
        info.lpszText = new_texts.back().data();
        m_tooltip.AddTool(&info);
    }
    m_tooltip_texts = std::move(new_texts);
}

std::wstring MediaControlBar::TooltipText(Part part) const
{
    switch (part)
    {
    case Part::PlayPause:
        return i18n::Get(m_playing ? StringId::TooltipPause : StringId::TooltipPlay);
    case Part::Progress:
        return i18n::Get(StringId::TooltipSeek);
    case Part::Speed:
    {
        wchar_t rate[32];
        swprintf_s(rate, L"%g", m_rate);
        return i18n::Format(StringId::TooltipSpeed, std::wstring(rate));
    }
    case Part::OpenWith:
        return m_open_with_text.empty() ? i18n::Get(StringId::MenuOpenWith) : m_open_with_text;
    case Part::Pin:
        return i18n::Get(m_pinned ? StringId::TooltipUnpin : StringId::TooltipPin);
    case Part::Info:
        return m_info_text;
    default:
        return {};
    }
}

void MediaControlBar::UpdateTooltips()
{
    if (!m_tooltip.IsWindow())
    {
        return;
    }

    const Part dynamic_parts[] = { Part::PlayPause, Part::Speed };
    for (Part part : dynamic_parts)
    {
        std::wstring text = TooltipText(part);
        m_tooltip.UpdateTipText(text.c_str(), m_hWnd, static_cast<UINT_PTR>(part) + 1);
    }
}

void MediaControlBar::SetActions(bool open_with,
                                 bool pinned,
                                 const std::wstring& open_with_text,
                                 const std::wstring& info_text)
{
    if (m_open_with == open_with && m_pinned == pinned &&
        m_open_with_text == open_with_text && m_info_text == info_text)
    {
        return;
    }

    m_open_with = open_with;
    m_pinned = pinned;
    m_open_with_text = open_with_text;
    m_info_text = info_text;
    // Layout only redraws the surface; visibility belongs to Show/Hide.
    Layout();
    RebuildTooltips();
}

void MediaControlBar::Render()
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
    PaintPlayPause(m_surface_dc);
    PaintTime(m_surface_dc);
    PaintProgress(m_surface_dc);
    PaintSpeed(m_surface_dc);
    PaintActions(m_surface_dc);

    ApplyAlphaMask();

    // The bar has to follow the topmost state of the window it belongs to, otherwise a
    // space activated preview would cover it.
    const LONG owner_style = m_owner ? ::GetWindowLongW(m_owner, GWL_EXSTYLE) : 0;
    const bool topmost = (owner_style & WS_EX_TOPMOST) != 0;

    RECT anchor_client{};
    ::GetClientRect(m_anchor, &anchor_client);
    POINT origin{ 0, 0 };
    ::ClientToScreen(m_anchor, &origin);

    const int area_width = anchor_client.right - anchor_client.left;
    const int area_height = anchor_client.bottom - anchor_client.top;
    const int margin = Scale(12);
    const int left = origin.x + (area_width - width) / 2;
    const int top = origin.y + area_height - margin - height;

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

void MediaControlBar::ApplyAlphaMask()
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

void MediaControlBar::PaintActions(HDC dc)
{
    const wchar_t* glyph_face = L"Segoe MDL2 Assets";
    HFONT font = CreateFontW(-Scale(12),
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
                             glyph_face);
    HGDIOBJ previous_font = font ? SelectObject(dc, font) : nullptr;
    SetBkMode(dc, TRANSPARENT);

    auto paint_button = [&](const RECT& rect, wchar_t glyph, Part part) {
        if (rect.left >= rect.right)
        {
            return;
        }

        const bool hot = m_hot == part;
        HBRUSH brush = CreateSolidBrush(hot ? kHoverColor : RGB(48, 48, 56));
        HGDIOBJ previous_brush = SelectObject(dc, brush);
        RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, Scale(6), Scale(6));
        SelectObject(dc, previous_brush);
        DeleteObject(brush);

        SetTextColor(dc, kTextColor);
        RECT glyph_rect = rect;
        DrawTextW(dc, &glyph, 1, &glyph_rect,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    };

    if (m_open_with)
    {
        paint_button(m_open_with_rect, L'\xE8E5', Part::OpenWith);
    }
    paint_button(m_pin_rect, m_pinned ? L'\xE77A' : L'\xE718', Part::Pin);

    if (!m_info_text.empty())
    {
        const bool hot = m_hot == Part::Info;
        HBRUSH brush = CreateSolidBrush(hot ? kHoverColor : RGB(48, 48, 56));
        const HGDIOBJ previous_brush = SelectObject(dc, brush);
        const HGDIOBJ previous_pen = SelectObject(dc, GetStockObject(NULL_PEN));
        RoundRect(dc,
                  m_info_rect.left,
                  m_info_rect.top,
                  m_info_rect.right,
                  m_info_rect.bottom,
                  Scale(6),
                  Scale(6));
        SelectObject(dc, previous_pen);
        SelectObject(dc, previous_brush);
        DeleteObject(brush);

        HFONT info_font = CreateFontW(-Scale(13),
                                      0,
                                      0,
                                      0,
                                      FW_SEMIBOLD,
                                      FALSE,
                                      FALSE,
                                      FALSE,
                                      DEFAULT_CHARSET,
                                      OUT_DEFAULT_PRECIS,
                                      CLIP_DEFAULT_PRECIS,
                                      CLEARTYPE_QUALITY,
                                      DEFAULT_PITCH | FF_DONTCARE,
                                      L"Segoe UI");
        const HGDIOBJ previous_info_font = info_font ? SelectObject(dc, info_font) : nullptr;
        SetTextColor(dc, kTextColor);
        RECT letter_rect = m_info_rect;
        const wchar_t letter = L'i';
        DrawTextW(dc, &letter, 1, &letter_rect,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        if (previous_info_font)
        {
            SelectObject(dc, previous_info_font);
        }
        if (info_font)
        {
            DeleteObject(info_font);
        }
    }

    if (previous_font)
    {
        SelectObject(dc, previous_font);
    }
    if (font)
    {
        DeleteObject(font);
    }
}

MediaControlBar::Part MediaControlBar::HitTest(POINT point) const
{
    if (PtInRect(&m_play_rect, point))
    {
        return Part::PlayPause;
    }

    if (PtInRect(&m_speed_rect, point))
    {
        return Part::Speed;
    }

    if (PtInRect(&m_open_with_rect, point))
    {
        return Part::OpenWith;
    }

    if (PtInRect(&m_pin_rect, point))
    {
        return Part::Pin;
    }

    if (PtInRect(&m_info_rect, point))
    {
        return Part::Info;
    }

    RECT progress_hit = m_progress_rect;
    const int extra = Scale(8);
    progress_hit.top -= extra;
    progress_hit.bottom += extra;
    if (PtInRect(&progress_hit, point))
    {
        return Part::Progress;
    }

    return Part::None;
}

void MediaControlBar::UpdateHotPart(POINT point)
{
    const Part part = HitTest(point);
    if (part != m_hot)
    {
        m_hot = part;
        Render();
    }
}

void MediaControlBar::UpdateState()
{
    if (!m_delegate)
    {
        return;
    }

    // The preview may have been closed in the meantime; the bar has to disappear with it.
    if (m_owner && !::IsWindowVisible(m_owner))
    {
        Hide();
        return;
    }

    m_playing = m_delegate->IsPlaying();
    m_rate = m_delegate->PlaybackRate();
    m_duration = m_delegate->Duration();
    m_position = m_delegate->CurrentTime();

    Layout();
    UpdateTooltips();
}

BOOL MediaControlBar::OnEraseBackground(HDC)
{
    // The bar is drawn into its own surface, there is nothing to erase.
    return TRUE;
}

void MediaControlBar::PaintBackground(HDC dc)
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

void MediaControlBar::PaintPlayPause(HDC dc)
{
    const bool hot = m_hot == Part::PlayPause;

    if (hot)
    {
        HBRUSH brush = CreateSolidBrush(kHoverColor);
        HGDIOBJ previous_brush = SelectObject(dc, brush);
        HGDIOBJ previous_pen = SelectObject(dc, GetStockObject(NULL_PEN));
        Ellipse(dc, m_play_rect.left, m_play_rect.top, m_play_rect.right, m_play_rect.bottom);
        SelectObject(dc, previous_pen);
        SelectObject(dc, previous_brush);
        DeleteObject(brush);
    }

    const int size = Scale(13);
    const int center_x = (m_play_rect.left + m_play_rect.right) / 2;
    const int center_y = (m_play_rect.top + m_play_rect.bottom) / 2;

    HBRUSH brush = CreateSolidBrush(kTextColor);
    HGDIOBJ previous_brush = SelectObject(dc, brush);
    HGDIOBJ previous_pen = SelectObject(dc, GetStockObject(NULL_PEN));

    if (m_playing)
    {
        const int bar_width = std::max(2, Scale(4));
        const int gap = Scale(3);
        Rectangle(dc, center_x - gap - bar_width, center_y - size / 2, center_x - gap, center_y + size / 2);
        Rectangle(dc, center_x + gap, center_y - size / 2, center_x + gap + bar_width, center_y + size / 2);
    }
    else
    {
        POINT points[3]{};
        points[0] = { center_x - size / 2, center_y - size / 2 };
        points[1] = { center_x + size / 2, center_y };
        points[2] = { center_x - size / 2, center_y + size / 2 };
        Polygon(dc, points, 3);
    }

    SelectObject(dc, previous_pen);
    SelectObject(dc, previous_brush);
    DeleteObject(brush);
}

void MediaControlBar::PaintTime(HDC dc)
{
    const std::wstring text = FormatTime(m_position) + L" / " + FormatTime(m_duration);

    HFONT font = CreateFontW(-MulDiv(12, static_cast<int>(m_dpi), 96),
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
                             L"Segoe UI");
    if (!font)
    {
        return;
    }

    HGDIOBJ previous_font = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, m_duration > 0 ? kTextColor : kDimTextColor);

    RECT rect = m_time_rect;
    DrawTextW(dc, text.c_str(), -1, &rect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

    SelectObject(dc, previous_font);
    DeleteObject(font);
}

void MediaControlBar::PaintProgress(HDC dc)
{
    const int radius = (m_progress_rect.bottom - m_progress_rect.top) / 2;

    HBRUSH track = CreateSolidBrush(kTrackColor);
    HGDIOBJ previous_brush = SelectObject(dc, track);
    HGDIOBJ previous_pen = SelectObject(dc, GetStockObject(NULL_PEN));
    RoundRect(dc, m_progress_rect.left, m_progress_rect.top, m_progress_rect.right, m_progress_rect.bottom, radius, radius);

    int played_right = m_progress_rect.left;
    if (m_duration > 0)
    {
        const double ratio = std::clamp(m_position / m_duration, 0.0, 1.0);
        played_right = m_progress_rect.left + static_cast<int>((m_progress_rect.right - m_progress_rect.left) * ratio);
    }

    if (played_right > m_progress_rect.left)
    {
        HBRUSH played = CreateSolidBrush(kPlayedColor);
        SelectObject(dc, played);
        RoundRect(dc, m_progress_rect.left, m_progress_rect.top, played_right, m_progress_rect.bottom, radius, radius);
        SelectObject(dc, previous_brush);
        DeleteObject(played);
    }

    if (m_duration > 0)
    {
        const int thumb = Scale(6);
        const int center_y = (m_progress_rect.top + m_progress_rect.bottom) / 2;
        HBRUSH brush = CreateSolidBrush(kPlayedColor);
        SelectObject(dc, brush);
        Ellipse(dc, played_right - thumb, center_y - thumb, played_right + thumb, center_y + thumb);
        SelectObject(dc, previous_brush);
        DeleteObject(brush);
    }

    SelectObject(dc, previous_pen);
    SelectObject(dc, previous_brush);
    DeleteObject(track);
}

void MediaControlBar::PaintSpeed(HDC dc)
{
    const bool hot = m_hot == Part::Speed;

    HBRUSH brush = CreateSolidBrush(hot ? kHoverColor : RGB(48, 48, 56));
    HGDIOBJ previous_brush = SelectObject(dc, brush);
    HGDIOBJ previous_pen = SelectObject(dc, GetStockObject(NULL_PEN));
    const int radius = Scale(6);
    RoundRect(dc, m_speed_rect.left, m_speed_rect.top, m_speed_rect.right, m_speed_rect.bottom, radius, radius);

    HFONT font = CreateFontW(-MulDiv(12, static_cast<int>(m_dpi), 96),
                             0,
                             0,
                             0,
                             FW_SEMIBOLD,
                             FALSE,
                             FALSE,
                             FALSE,
                             DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS,
                             ANTIALIASED_QUALITY,
                             DEFAULT_PITCH | FF_DONTCARE,
                             L"Segoe UI");
    if (font)
    {
        HGDIOBJ previous_font = SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, kTextColor);

        RECT rect = m_speed_rect;
        DrawTextW(dc, FormatRate(m_rate).c_str(), -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

        SelectObject(dc, previous_font);
        DeleteObject(font);
    }

    SelectObject(dc, previous_pen);
    SelectObject(dc, previous_brush);
    DeleteObject(brush);
}

void MediaControlBar::OnLButtonDown(UINT, CPoint point)
{
    const Part part = HitTest(point);
    m_pressed = part;

    if (part == Part::PlayPause)
    {
        if (m_delegate)
        {
            m_delegate->OnTogglePlayPause();
        }

        UpdateState();
        return;
    }

    if (part == Part::Speed)
    {
        ShowSpeedMenu();
        return;
    }

    if (part == Part::OpenWith)
    {
        if (m_delegate)
        {
            m_delegate->OnOpenWith();
        }
        return;
    }

    if (part == Part::Pin)
    {
        if (m_delegate)
        {
            m_delegate->OnTogglePin();
        }
        return;
    }

    if (part == Part::Progress)
    {
        SetCapture();
        m_dragging = true;
        SeekToPoint(point);
    }
}

void MediaControlBar::OnLButtonUp(UINT, CPoint point)
{
    const Part part = m_pressed;
    m_pressed = Part::None;

    if (m_dragging)
    {
        m_dragging = false;
        if (GetCapture() == m_hWnd)
        {
            ReleaseCapture();
        }

        SeekToPoint(point);
    }
    else if (part == Part::Progress)
    {
        SeekToPoint(point);
    }
}

void MediaControlBar::OnCaptureChanged(HWND)
{
    m_dragging = false;
}

void MediaControlBar::OnMouseMove(UINT flags, CPoint point)
{
    if (m_tooltip.IsWindow())
    {
        MSG message{};
        message.hwnd = m_hWnd;
        message.message = WM_MOUSEMOVE;
        message.wParam = flags;
        message.lParam = MAKELPARAM(point.x, point.y);
        message.time = GetMessageTime();
        GetCursorPos(&message.pt);
        m_tooltip.RelayEvent(&message);
    }

    if (!m_mouse_tracked)
    {
        TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE, m_hWnd, 0 };
        TrackMouseEvent(&track);
        m_mouse_tracked = true;
    }

    // Moving inside the bar keeps it open.
    KillTimer(kHideTimerId);
    UpdateHotPart(point);

    if (m_dragging)
    {
        SeekToPoint(point);
    }
}

void MediaControlBar::OnMouseLeave()
{
    m_mouse_tracked = false;
    if (m_hot != Part::None)
    {
        m_hot = Part::None;
        Render();
    }

    ScheduleHide();
}

void MediaControlBar::OnTimer(UINT_PTR timer)
{
    if (timer == kHideTimerId)
    {
        KillTimer(kHideTimerId);
        Hide();
        return;
    }

    if (timer == kUpdateTimerId)
    {
        UpdateState();
    }
}

BOOL MediaControlBar::OnSetCursor(HWND, UINT hit_test, UINT)
{
    if (hit_test == HTCLIENT)
    {
        ::SetCursor(::LoadCursorW(nullptr, IDC_HAND));
    }

    return TRUE;
}

LRESULT MediaControlBar::OnMouseActivate(HWND, UINT, UINT)
{
    return MA_NOACTIVATE;
}

void MediaControlBar::ShowSpeedMenu()
{
    if (!m_delegate)
    {
        return;
    }

    HMENU menu = CreatePopupMenu();
    if (!menu)
    {
        return;
    }

    for (size_t index = 0; index < std::size(kPlaybackRates); ++index)
    {
        AppendMenuW(menu, MF_STRING, kSpeedCommandBase + index, FormatRate(kPlaybackRates[index]).c_str());
    }

    int selected = 1;
    for (size_t index = 0; index < std::size(kPlaybackRates); ++index)
    {
        if (std::abs(kPlaybackRates[index] - m_delegate->PlaybackRate()) < 0.01)
        {
            selected = static_cast<int>(index);
            break;
        }
    }

    CheckMenuRadioItem(menu,
                       kSpeedCommandBase,
                       kSpeedCommandBase + std::size(kPlaybackRates) - 1,
                       kSpeedCommandBase + selected,
                       MF_BYCOMMAND);

    RECT anchor = m_speed_rect;
    MapWindowPoints(HWND_DESKTOP, reinterpret_cast<LPRECT>(&anchor));

    // The menu has to belong to the foreground window, otherwise it does not close when the
    // user clicks somewhere else. The bar itself never takes the focus.
    if (m_owner)
    {
        SetForegroundWindow(m_owner);
    }

    const UINT command = static_cast<UINT>(TrackPopupMenu(menu,
                                                           TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_RIGHTALIGN,
                                                           anchor.left,
                                                           anchor.top,
                                                           0,
                                                           m_owner ? m_owner : m_hWnd,
                                                           nullptr));
    DestroyMenu(menu);

    if (command >= kSpeedCommandBase && command < kSpeedCommandBase + std::size(kPlaybackRates))
    {
        m_delegate->OnSetPlaybackRate(kPlaybackRates[command - kSpeedCommandBase]);
        UpdateState();
    }
}

void MediaControlBar::SeekToPoint(POINT point)
{
    if (!m_delegate)
    {
        return;
    }

    const double duration = m_delegate->Duration();
    const int width = m_progress_rect.right - m_progress_rect.left;
    if (duration <= 0 || width <= 0)
    {
        return;
    }

    const double ratio = std::clamp((static_cast<double>(point.x) - m_progress_rect.left) / width, 0.0, 1.0);
    m_delegate->OnSeek(ratio * duration);
}
