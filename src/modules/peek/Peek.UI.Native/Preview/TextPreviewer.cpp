#include "pch.h"
#include "TextPreviewer.h"
#include "TextFile.h"
#include "FileTypeDetector.h"
#include "Localization.h"

#include <unordered_map>

namespace
{
    constexpr unsigned long long kPreviewBytes = 2ull * 1024ull * 1024ull;
    constexpr int kMargin = 24;
    constexpr int kScrollbarGap = 6;
    constexpr int kLinesPerScrollStep = 3;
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
    return preview::IsPlainTextFile(item.path);
}

TextPreviewer::~TextPreviewer() = default;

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

    bool truncated = false;
    m_text = preview::ReadTextFile(item.path, &m_status, kPreviewBytes, &truncated);
    // Visual lines are built during Paint, when an HDC and the actual wrap
    // width are available. Invalidate the wrapping cache here.
    m_lines.clear();
    m_wrap_width = -1;
    m_wrap_font_height = -1;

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

void TextPreviewer::RebuildVisualLines(HDC dc, int width)
{
    m_lines.clear();
    if (m_text.empty() || width <= 0) return;

    SIZE tab_measure{};
    GetTextExtentPoint32W(dc, L"    ", 4, &tab_measure);
    const int tab_width = static_cast<int>(std::max<LONG>(1, tab_measure.cx));

    // Glyph widths are measured once per distinct character. A large file has
    // few distinct characters, so this keeps a 2 MB preview cheap to wrap.
    std::unordered_map<wchar_t, int> glyph_width;
    const auto advance_of = [&](wchar_t c) -> int {
        if (c == L'\t') return tab_width;
        const auto found = glyph_width.find(c);
        if (found != glyph_width.end()) return found->second;
        SIZE measure{};
        GetTextExtentPoint32W(dc, &c, 1, &measure);
        const int w = static_cast<int>(std::max<LONG>(0, measure.cx));
        glyph_width.emplace(c, w);
        return w;
    };

    // A break is allowed after these: word-wrap breaks at word boundaries,
    // CJK breaks between ideographs, and a long token breaks per character.
    const auto is_break_opportunity = [](wchar_t c) -> bool {
        return c == L' ' || c == L'\t' || c == L'-' || c == L'/' || c == L'\\' ||
               c == L'.' || c == L',' || c == L';' || c == L':' || c == L'_';
    };

    const int max_width = width;
    size_t logical_start = 0;
    while (logical_start <= m_text.size())
    {
        const size_t newline = m_text.find(L'\n', logical_start);
        size_t logical_end = newline == std::wstring::npos ? m_text.size() : newline;
        if (logical_end > logical_start && m_text[logical_end - 1] == L'\r') --logical_end;

        // An empty physical line is one empty visual line so it keeps its height.
        if (logical_end == logical_start)
        {
            m_lines.emplace_back(m_text.data() + logical_start, 0);
        }
        else
        {
            size_t segment_start = logical_start;  // start of the current visual line
            size_t last_break = std::wstring::npos; // last breakable position before the overflow
            int segment_width = 0;
            for (size_t i = logical_start; i < logical_end; ++i)
            {
                const wchar_t c = m_text[i];
                const int advance = advance_of(c);
                if (segment_width + advance > max_width && i > segment_start)
                {
                    // Prefer the last word boundary in this visual line;
                    // otherwise break mid-token (CJK or an over-long word).
                    const size_t break_at = last_break != std::wstring::npos && last_break > segment_start
                                                ? last_break
                                                : i;
                    m_lines.emplace_back(m_text.data() + segment_start, break_at - segment_start);

                    // Restart at the break. Skip the break character when it is
                    // a space so wrapped lines do not begin with stray spaces.
                    segment_start = break_at;
                    if (break_at < logical_end && (m_text[break_at] == L' ' || m_text[break_at] == L'\t'))
                    {
                        ++segment_start;
                    }
                    segment_width = 0;
                    last_break = std::wstring::npos;
                    // Re-account characters from the new start up to i inclusive.
                    for (size_t k = segment_start; k <= i && k < logical_end; ++k)
                    {
                        segment_width += advance_of(m_text[k]);
                    }
                    if (is_break_opportunity(c)) last_break = i;
                    continue;
                }
                segment_width += advance;
                if (is_break_opportunity(c)) last_break = i;
            }
            m_lines.emplace_back(m_text.data() + segment_start, logical_end - segment_start);
        }

        if (newline == std::wstring::npos) break;
        logical_start = newline + 1;
    }
}

SIZE TextPreviewer::PreferredSize() const
{
    return { 1040, 680 };
}

void TextPreviewer::SetFont(const std::wstring& family, int size_points)
{
    if (m_font_family == family && m_font_size == size_points)
    {
        return;
    }

    m_font_family = family;
    m_font_size = size_points;
    // Wrapping depends on font metrics; invalidate so Paint rebuilds the
    // visual lines with the new widths.
    m_wrap_width = -1;
    m_wrap_font_height = -1;
}

int TextPreviewer::FontHeight() const
{
    return std::clamp(static_cast<int>(std::lround(m_font_size * m_zoom)), 8, 160);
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
    m_host = window;
}

bool TextPreviewer::ScrollMetrics(int& position, int& page, int& maximum) const
{
    if (!m_has_scrollbar)
    {
        return false;
    }
    position = m_first_line;
    page = std::max(1, m_visible_lines);
    maximum = std::max(page, static_cast<int>(m_lines.size()));
    return true;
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

    // An empty family asks GDI for the GUI font, which has complete CJK glyphs.
    // Naming Consolas explicitly used to fall back to a bitmap CJK font for
    // Chinese text. Pitch is only fixed when the user names a mono font.
    const bool use_default = m_font_family.empty();
    HFONT font = CreateFontW(-FontHeight(),
                             0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY,
                             use_default ? FF_DONTCARE : (FIXED_PITCH | FF_MODERN),
                             use_default ? L"" : m_font_family.c_str());
    HGDIOBJ old_font = SelectObject(dc, font);

    const int notice_height = m_notice.empty() ? 0 : kNoticeHeight;
    RECT text_area{ client.left + kMargin,
                    client.top + kMargin + notice_height,
                    client.right - kMargin,
                    client.bottom - kMargin };

    m_view_height = std::max(0, static_cast<int>(text_area.bottom - text_area.top));
    m_visible_lines = std::max(1, m_view_height / LineHeight());

    // Wrap for the available width. Wrapping (not the physical line count)
    // decides whether a scrollbar is needed. Do a first pass at full width,
    // then, if a scrollbar appears, wrap again in the narrower area.
    const int full_width = std::max<int>(1, static_cast<int>(text_area.right - text_area.left));
    const auto ensure_wrapped = [&](int wrap_width) {
        if (wrap_width != m_wrap_width || FontHeight() != m_wrap_font_height)
        {
            RebuildVisualLines(dc, wrap_width);
            m_wrap_width = wrap_width;
            m_wrap_font_height = FontHeight();
        }
    };
    ensure_wrapped(full_width);
    m_has_scrollbar = m_status.empty() && !m_lines.empty() &&
                      m_lines.size() > static_cast<size_t>(m_visible_lines);

    if (m_has_scrollbar)
    {
        // The host's standard vertical scroll bar is drawn on top of the right
        // edge of the client area; keep the text clear of it.
        const int bar_width = std::max(8, GetSystemMetrics(SM_CXVSCROLL));
        text_area.right -= bar_width + kScrollbarGap;
        ensure_wrapped(std::max<int>(1, static_cast<int>(text_area.right - text_area.left)));
    }

    m_first_line = std::clamp(m_first_line, 0, MaxFirstLine());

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
    return m_first_line != previous;
}

bool TextPreviewer::OnVScroll(UINT code, int position)
{
    if (!m_has_scrollbar) return false;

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
