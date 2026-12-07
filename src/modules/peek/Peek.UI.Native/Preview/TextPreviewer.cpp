#include "pch.h"
#include "TextPreviewer.h"
#include "TextFile.h"
#include "FileTypeDetector.h"
#include "Localization.h"

namespace
{
    // Only the beginning of a large file is decoded. With line-based painting the
    // size of the text no longer controls the time to the first frame, but a bound
    // still keeps memory and line indexing predictable.
    constexpr unsigned long long kPreviewBytes = 2ull * 1024ull * 1024ull;
    constexpr int kMargin = 24;
    constexpr int kLinesPerScrollStep = 3;
    constexpr int kBaseFontHeight = 16;
    constexpr int kNoticeHeight = 28;

    // The zoom levels scale the font of the text preview.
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
    if (item.is_folder)
    {
        return false;
    }

    // The name-based table is a cheap fast path for source files. Everything else
    // gets one 1 KiB sniff, so extensionless scripts and unusual suffixes still
    // open as text while archives and executables do not.
    if (preview::IsTextByPath(item.path))
    {
        return true;
    }

    return preview::Detect(item.path).looks_like_text;
}

bool TextPreviewer::Load(const FileItem& item)
{
    m_name = item.name;
    m_status.clear();
    m_notice.clear();
    m_first_line = 0;
    m_view_height = 0;
    m_zoom = 1.0;

    bool truncated = false;
    m_text = preview::ReadTextFile(item.path, &m_status, kPreviewBytes, &truncated);
    RebuildLines();

    if (truncated)
    {
        std::error_code ec;
        const auto total = std::filesystem::file_size(item.path, ec);
        const std::wstring total_text = ec ? std::wstring(L"?") : preview::FormatBytes(total);
        m_notice = i18n::Format(StringId::TextPreviewTruncated,
                                preview::FormatBytes(kPreviewBytes),
                                total_text);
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
            {
                m_lines.emplace_back(m_text.data() + start, m_text.size() - start);
            }
            break;
        }

        size_t end = newline;
        if (end > start && m_text[end - 1] == L'\r')
        {
            --end; // CRLF: the carriage return is not part of the line
        }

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
    const int visible_lines = std::max(1, m_view_height / LineHeight());
    return std::max(0, static_cast<int>(m_lines.size()) - visible_lines);
}

void TextPreviewer::DrawNotice(HDC dc, RECT area) const
{
    if (m_notice.empty())
    {
        return;
    }

    RECT background = area;
    FillRect(dc, &background, static_cast<HBRUSH>(GetStockObject(LTGRAY_BRUSH)));
    SetTextColor(dc, RGB(70, 70, 70));
    DrawTextW(dc, m_notice.c_str(), -1, &area,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
}

void TextPreviewer::Paint(HDC dc, const RECT& client)
{
    FillRect(dc, &client, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
    SetBkMode(dc, TRANSPARENT);

    HFONT font = CreateFontW(-FontHeight(),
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
                             FIXED_PITCH | FF_MODERN,
                             L"Consolas");
    HGDIOBJ old_font = SelectObject(dc, font);

    const int notice_height = m_notice.empty() ? 0 : kNoticeHeight;
    RECT text_area{ client.left + kMargin,
                    client.top + kMargin + notice_height,
                    client.right - kMargin,
                    client.bottom - kMargin };

    m_view_height = std::max(0, static_cast<int>(text_area.bottom - text_area.top));
    m_first_line = std::clamp(m_first_line, 0, MaxFirstLine());

    if (notice_height > 0)
    {
        RECT notice_text{ client.left + kMargin, client.top, client.right - kMargin, client.top + notice_height };
        DrawNotice(dc, notice_text);
    }

    IntersectClipRect(dc, text_area.left, text_area.top, text_area.right, text_area.bottom);

    SetTextColor(dc, RGB(32, 32, 32));
    if (!m_status.empty())
    {
        DrawTextW(dc, m_status.c_str(), -1, &text_area,
                  DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX);
    }
    else if (m_lines.empty())
    {
        DrawTextW(dc, L"Empty file", -1, &text_area,
                  DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
    }
    else
    {
        // Tabs advance in fixed increments; no per-line copy is needed and only the
        // lines inside the clip rectangle are drawn.
        SIZE tab_measure{};
        GetTextExtentPoint32W(dc, L"    ", 4, &tab_measure);
        const int tab_width = static_cast<int>(std::max<LONG>(1, tab_measure.cx));
        const int line_height = LineHeight();

        const int last = std::min(static_cast<int>(m_lines.size()), m_first_line + m_view_height / line_height + 2);
        for (int line = m_first_line; line < last; ++line)
        {
            const std::wstring_view view = m_lines[static_cast<size_t>(line)];
            if (view.empty())
            {
                continue;
            }

            const int y = text_area.top + (line - m_first_line) * line_height;
            if (y >= text_area.bottom)
            {
                break;
            }

            TabbedTextOutW(dc,
                           text_area.left,
                           y,
                           view.data(),
                           static_cast<int>(view.size()),
                           1,
                           &tab_width,
                           0);
        }
    }

    SelectObject(dc, old_font);
    DeleteObject(font);
}

bool TextPreviewer::Scroll(int steps, POINT)
{
    if (steps == 0 || m_lines.empty())
    {
        return false;
    }

    const int previous = m_first_line;
    m_first_line = std::clamp(m_first_line + steps * kLinesPerScrollStep, 0, MaxFirstLine());
    return m_first_line != previous;
}

bool TextPreviewer::Zoom(int steps, POINT)
{
    if (m_lines.empty() || steps == 0)
    {
        return false;
    }

    const double previous = m_zoom;
    m_zoom = NextZoomLevel(m_zoom, steps);
    return m_zoom != previous;
}

bool TextPreviewer::ResetZoom()
{
    if (m_zoom == 1.0)
    {
        return false;
    }

    m_zoom = 1.0;
    return true;
}
