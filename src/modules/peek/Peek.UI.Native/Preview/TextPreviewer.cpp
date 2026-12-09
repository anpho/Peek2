#include "pch.h"
#include "TextPreviewer.h"
#include "TextFile.h"
#include "FileTypeDetector.h"
#include "Localization.h"

namespace
{
    constexpr unsigned long long kPreviewBytes = 2ull * 1024ull * 1024ull;
    constexpr int kMargin = 24;
    constexpr int kScrollbarGap = 6;
    constexpr int kLinesPerScrollStep = 3;
    constexpr int kBaseFontHeight = 16;
    constexpr int kNoticeHeight = 28;

    constexpr double kZoomLevels[] = { 0.5, 0.75, 1.0, 1.25, 1.5, 2.0, 3.0, 4.0 };

    double NextZoomLevel(double current, int steps)
    {
        int index = 0;
        for (int i = 0; i < static_cast<int>(std::size(kZoomLevels)); ++i)
        {
            if (std::abs(kZoomLevels[i] - current) < 0.001)
            {
                index = i;
                break;
            }
        }

        index = std::clamp(index + steps, 0, static_cast<int>(std::size(kZoomLevels)) - 1);
        return kZoomLevels[index];
    }
}

bool TextPreviewer::IsSupported(const FileItem& item)
{
    if (item.is_folder) return false;
    if (preview::IsNonTextByPath(item.path)) return false;
    if (preview::IsTextByPath(item.path)) return true;
    return preview::Detect(item.path).looks_like_text;
}

TextPreviewer::~TextPreviewer()
{
    DestroyScrollbar();
}

bool TextPreviewer::Load(const FileItem& item)
{
    m_name = item.name;
    m_status.clear();
    m_notice.clear();
    m_first_line = 0;
    m_view_height = 0;
    m_visible_lines = 0;
    m_zoom = 1.0;
    m_has_scrollbar = false;
    m_scroll_rect = {};
    if (m_scrollbar) ShowWindow(m_scrollbar, SW_HIDE);

    bool truncated = false;
    m_text = preview::ReadTextFile(item.path, &m_status, kPreviewBytes, &truncated);
    RebuildLines();

    if (truncated)
    {
        std::error_code ec;
        const auto total = std::filesystem::file_size(item.path, ec);
        const std::wstring total_text = ec ? std::wstring(L"?") : preview::FormatBytes(total);
        m_notice = i18n::Format(StringId::TextPreviewTruncated,
                                preview::FormatBytes(kPreviewBytes), total_text);
    }
    return true;
}

void TextPreviewer::RebuildLines()
{
    m_lines.clear();
    size_t start = 0;
    while (start <= m_text.size())
    {
        const size_t newline = m_text.find(L'\n', start);
        if (newline == std::wstring::npos)
        {
            if (start < m_text.size())
                m_lines.emplace_back(m_text.data() + start, m_text.size() - start);
            break;
        }

        size_t end = newline;
        if (end > start && m_text[end - 1] == L'\r') --end;
        m_lines.emplace_back(m_text.data() + start, end - start);
        start = newline + 1;
    }
}

SIZE TextPreviewer::PreferredSize() const
{
    return { 1040, 680 };
}

int TextPreviewer::FontHeight() const
{
    return std::clamp(static_cast<int>(std::lround(kBaseFontHeight * m_zoom)), 8, 160);
}

int TextPreviewer::LineHeight() const
{
    return std::max(8, FontHeight() * 4 / 3);
}

int TextPreviewer::MaxFirstLine() const
{
    return std::max(0, static_cast<int>(m_lines.size()) - std::max(1, m_view_height / LineHeight()));
}

void TextPreviewer::SetFirstLine(int line)
{
    m_first_line = std::clamp(line, 0, MaxFirstLine());
}

void TextPreviewer::SetHostWindow(HWND window)
{
    if (m_host == window) return;
    DestroyScrollbar();
    m_host = window;
}

void TextPreviewer::EnsureScrollbar()
{
    if (!m_host || !::IsWindow(m_host) || m_scrollbar) return;

    m_scrollbar = ::CreateWindowExW(0,
                                    L"ScrollBar",
                                    nullptr,
                                    WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | SBS_VERT,
                                    0, 0, 0, 0,
                                    m_host, nullptr, nullptr, nullptr);
}

void TextPreviewer::DestroyScrollbar()
{
    if (m_scrollbar && ::IsWindow(m_scrollbar)) DestroyWindow(m_scrollbar);
    m_scrollbar = nullptr;
}

void TextPreviewer::SyncScrollbar(const RECT& rect)
{
    EnsureScrollbar();
    if (!m_scrollbar || !::IsWindow(m_scrollbar)) return;

    if (!m_has_scrollbar || rect.right <= rect.left || rect.bottom <= rect.top)
    {
        ShowWindow(m_scrollbar, SW_HIDE);
        return;
    }

    SetWindowPos(m_scrollbar,
                 HWND_TOP,
                 rect.left,
                 rect.top,
                 rect.right - rect.left,
                 rect.bottom - rect.top,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);

    SCROLLINFO info{};
    info.cbSize = sizeof(info);
    info.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    info.nMin = 0;
    info.nMax = MaxFirstLine();
    info.nPage = static_cast<UINT>(std::max(1, m_visible_lines));
    info.nPos = m_first_line;
    SendMessageW(m_scrollbar, SBM_SETSCROLLINFO, TRUE, reinterpret_cast<LPARAM>(&info));
}

void TextPreviewer::DrawNotice(HDC dc, RECT area) const
{
    if (m_notice.empty()) return;

    FillRect(dc, &area, static_cast<HBRUSH>(GetStockObject(LTGRAY_BRUSH)));
    SetTextColor(dc, RGB(70, 70, 70));
    DrawTextW(dc, m_notice.c_str(), -1, &area,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
}

void TextPreviewer::Paint(HDC dc, const RECT& client)
{
    FillRect(dc, &client, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
    SetBkMode(dc, TRANSPARENT);

    HFONT font = CreateFontW(-FontHeight(),
                             0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
    HGDIOBJ old_font = SelectObject(dc, font);

    const int notice_height = m_notice.empty() ? 0 : kNoticeHeight;
    RECT text_area{ client.left + kMargin,
                    client.top + kMargin + notice_height,
                    client.right - kMargin,
                    client.bottom - kMargin };

    m_view_height = std::max(0, static_cast<int>(text_area.bottom - text_area.top));
    m_visible_lines = std::max(1, m_view_height / LineHeight());
    m_has_scrollbar = m_status.empty() && !m_lines.empty() &&
                      m_lines.size() > static_cast<size_t>(m_visible_lines);

    if (m_has_scrollbar)
    {
        const int bar_width = std::max(8, GetSystemMetrics(SM_CXVSCROLL));
        m_scroll_rect = { text_area.right - bar_width, text_area.top,
                          text_area.right, text_area.bottom };
        text_area.right = m_scroll_rect.left - kScrollbarGap;
    }
    else
    {
        m_scroll_rect = {};
    }

    m_first_line = std::clamp(m_first_line, 0, MaxFirstLine());
    SyncScrollbar(m_scroll_rect);

    if (notice_height > 0)
    {
        RECT notice_text{ client.left + kMargin, client.top,
                          client.right - kMargin, client.top + notice_height };
        DrawNotice(dc, notice_text);
    }

    const int saved_clip = SaveDC(dc);
    IntersectClipRect(dc, text_area.left, text_area.top, text_area.right, text_area.bottom);

    SetTextColor(dc, RGB(32, 32, 32));
    if (!m_status.empty())
    {
        DrawTextW(dc, m_status.c_str(), -1, &text_area, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
    }
    else if (m_lines.empty())
    {
        DrawTextW(dc, L"Empty file", -1, &text_area, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
    }
    else
    {
        SIZE tab_measure{};
        GetTextExtentPoint32W(dc, L"    ", 4, &tab_measure);
        const int tab_width = static_cast<int>(std::max<LONG>(1, tab_measure.cx));
        const int line_height = LineHeight();
        const int last = std::min(static_cast<int>(m_lines.size()),
                                  m_first_line + m_view_height / line_height + 2);
        for (int line = m_first_line; line < last; ++line)
        {
            const std::wstring_view view = m_lines[static_cast<size_t>(line)];
            if (view.empty()) continue;

            const int y = text_area.top + (line - m_first_line) * line_height;
            if (y >= text_area.bottom) break;

            TabbedTextOutW(dc, text_area.left, y, view.data(),
                           static_cast<int>(view.size()), 1, &tab_width, 0);
        }
    }

    RestoreDC(dc, saved_clip);
    SelectObject(dc, old_font);
    DeleteObject(font);
}

bool TextPreviewer::Scroll(int steps, POINT)
{
    if (steps == 0 || m_lines.empty()) return false;

    const int previous = m_first_line;
    SetFirstLine(m_first_line + steps * kLinesPerScrollStep);
    if (m_first_line != previous) SyncScrollbar(m_scroll_rect);
    return m_first_line != previous;
}

bool TextPreviewer::OnVScroll(UINT code, int position)
{
    if (!m_has_scrollbar) return false;

    const int previous = m_first_line;
    const int page = std::max(1, m_visible_lines - 1);

    switch (code)
    {
    case SB_LINEUP: SetFirstLine(m_first_line - 1); break;
    case SB_LINEDOWN: SetFirstLine(m_first_line + 1); break;
    case SB_PAGEUP: SetFirstLine(m_first_line - page); break;
    case SB_PAGEDOWN: SetFirstLine(m_first_line + page); break;
    case SB_THUMBPOSITION:
    case SB_THUMBTRACK: SetFirstLine(position); break;
    case SB_TOP: SetFirstLine(0); break;
    case SB_BOTTOM: SetFirstLine(MaxFirstLine()); break;
    default: return false;
    }

    if (m_first_line != previous) SyncScrollbar(m_scroll_rect);
    return true;
}

bool TextPreviewer::Zoom(int steps, POINT)
{
    if (m_lines.empty() || steps == 0) return false;

    const double previous = m_zoom;
    m_zoom = NextZoomLevel(m_zoom, steps);
    return m_zoom != previous;
}

bool TextPreviewer::ResetZoom()
{
    if (m_zoom == 1.0) return false;
    m_zoom = 1.0;
    return true;
}
