#include "pch.h"
#include "PagedPreviewer.h"

namespace
{
    // The column with the page thumbnails. The thumbnails are centered in it, so there
    // is a gap on the left and on the right.
    constexpr int kStripWidth = 132;
    constexpr int kThumbnailWidth = 100;

    // The gap above the first and below the last thumbnail.
    constexpr int kStripPadding = 12;

    // The gap between two thumbnails.
    constexpr int kThumbnailMargin = 8;
    constexpr int kPanStep = 48;

    constexpr COLORREF kCanvasColor = RGB(46, 46, 50);
    constexpr COLORREF kStripColor = RGB(30, 30, 34);
    constexpr COLORREF kSelectionColor = RGB(0, 120, 215);
}

bool PagedPreviewer::Load(const FileItem& item)
{
    ReleaseThumbnails();
    ReleasePage();
    ResetAttemptState();

    m_page_count = OpenDocument(item);
    if (m_page_count == 0)
    {
        return false;
    }

    m_current_page = 0;
    m_zoom = 1.0;
    m_pan_x = 0;
    m_pan_y = 0;
    m_thumb_scroll = 0;
    m_thumbnails.resize(m_page_count);
    return true;
}

void PagedPreviewer::ReleaseThumbnails()
{
    for (auto& thumbnail : m_thumbnails)
    {
        if (thumbnail.bitmap)
        {
            DeleteObject(thumbnail.bitmap);
            thumbnail.bitmap = nullptr;
        }
    }

    m_thumbnails.clear();
}

void PagedPreviewer::ReleasePage()
{
    if (m_page_bitmap)
    {
        DeleteObject(m_page_bitmap);
        m_page_bitmap = nullptr;
    }

    m_page_render_page = static_cast<size_t>(-1);
    m_page_render_zoom = -1.0;
    m_page_request_width = 0;
    m_page_request_height = 0;
    m_page_render_width = 0;
    m_page_render_height = 0;
    ResetAttemptState();
}

void PagedPreviewer::ResetAttemptState()
{
    // Another document can have the same page count, page size and zoom level. Unless
    // the attempt state is cleared, EnsurePageBitmap() would think that the current
    // page is already rendered and leave m_page_bitmap null, showing an empty page.
    m_attempt_page = static_cast<size_t>(-1);
    m_attempt_zoom = -1.0;
    m_attempt_width = 0;
    m_attempt_height = 0;
}

int PagedPreviewer::Scale(int value) const
{
    return MulDiv(value, static_cast<int>(m_dpi), 96);
}

SIZE PagedPreviewer::ContentSize() const
{
    if (m_page_count == 0)
    {
        return { 0, 0 };
    }

    const SIZE natural = PageNaturalSize(m_current_page);
    if (natural.cx <= 0 || natural.cy <= 0)
    {
        return { 0, 0 };
    }

    return natural;
}

SIZE PagedPreviewer::ChromeSize() const
{
    if (m_page_count <= 1)
    {
        return { 0, 0 };
    }

    // The strip with the page thumbnails sits next to the page and is not scaled.
    return { Scale(kStripWidth), 0 };
}

RECT PagedPreviewer::StripRect() const
{
    RECT rect = m_view;
    if (m_page_count > 1)
    {
        rect.right = rect.left + Scale(kStripWidth);
    }
    else
    {
        rect.right = rect.left;
    }

    return rect;
}

RECT PagedPreviewer::ViewRect() const
{
    RECT rect = m_view;
    rect.left = StripRect().right;
    return rect;
}

int PagedPreviewer::ThumbnailHeight(size_t index) const
{
    const SIZE natural = PageNaturalSize(index);
    if (natural.cx <= 0)
    {
        return Scale(kThumbnailWidth);
    }

    const int width = Scale(kThumbnailWidth);
    return std::max(1, static_cast<int>(static_cast<double>(width) * natural.cy / natural.cx));
}

RECT PagedPreviewer::PageRect() const
{
    const RECT view = ViewRect();
    const SIZE natural = PageNaturalSize(m_current_page);
    if (natural.cx <= 0 || natural.cy <= 0)
    {
        return {};
    }

    const int view_width = view.right - view.left;
    const int view_height = view.bottom - view.top;
    if (view_width <= 0 || view_height <= 0)
    {
        return {};
    }

    const double fit = std::min(static_cast<double>(view_width) / natural.cx,
                                static_cast<double>(view_height) / natural.cy);
    const double scale = fit * m_zoom;

    int width = std::max(1, static_cast<int>(std::lround(natural.cx * scale)));
    int height = std::max(1, static_cast<int>(std::lround(natural.cy * scale)));

    // The window is sized after the page, so the page fills the whole area. Rounding
    // may leave a pixel or two, which is taken up here so that no border shows.
    if (width <= view_width && view_width - width <= 2)
    {
        width = view_width;
    }

    if (height <= view_height && view_height - height <= 2)
    {
        height = view_height;
    }

    RECT rect{};
    rect.left = width <= view_width ? view.left + (view_width - width) / 2 : view.left - m_pan_x;
    rect.top = height <= view_height ? view.top + (view_height - height) / 2 : view.top - m_pan_y;
    rect.right = rect.left + width;
    rect.bottom = rect.top + height;
    return rect;
}

void PagedPreviewer::ClampPan()
{
    const RECT rect = PageRect();
    const RECT view = ViewRect();
    const int view_width = view.right - view.left;
    const int view_height = view.bottom - view.top;
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;

    m_pan_x = width > view_width ? std::clamp(m_pan_x, 0, width - view_width) : 0;
    m_pan_y = height > view_height ? std::clamp(m_pan_y, 0, height - view_height) : 0;
}

void PagedPreviewer::ClampThumbScroll()
{
    // The content of the strip is the thumbnails with the gap between them and the
    // padding above the first and below the last one.
    const int padding = Scale(kStripPadding);
    const int margin = Scale(kThumbnailMargin);

    int content = padding * 2;
    for (size_t index = 0; index < m_page_count; ++index)
    {
        content += ThumbnailHeight(index);
        if (index + 1 < m_page_count)
        {
            content += margin;
        }
    }

    const int visible = (m_view.bottom - m_view.top);
    m_thumb_scroll = std::clamp(m_thumb_scroll, 0, std::max(0, content - visible));
}

void PagedPreviewer::EnsureThumbnail(size_t index)
{
    if (index >= m_thumbnails.size() || m_thumbnails[index].bitmap)
    {
        return;
    }

    const int width = Scale(kThumbnailWidth);
    const int height = ThumbnailHeight(index);
    HBITMAP bitmap = RenderPage(index, width, height);
    if (!bitmap)
    {
        return;
    }

    BITMAP information{};
    if (GetObject(bitmap, sizeof(information), &information) == 0)
    {
        DeleteObject(bitmap);
        return;
    }

    m_thumbnails[index].bitmap = bitmap;
    m_thumbnails[index].width = information.bmWidth;
    m_thumbnails[index].height = information.bmHeight;
}

void PagedPreviewer::EnsurePageBitmap()
{
    if (m_page_count == 0)
    {
        return;
    }

    const RECT view = ViewRect();
    const int view_width = view.right - view.left;
    const int view_height = view.bottom - view.top;
    if (view_width <= 0 || view_height <= 0)
    {
        return;
    }

    const SIZE natural = PageNaturalSize(m_current_page);
    if (natural.cx <= 0 || natural.cy <= 0)
    {
        return;
    }

    const double fit = std::min(static_cast<double>(view_width) / natural.cx,
                                static_cast<double>(view_height) / natural.cy);
    const double scale = fit * m_zoom;

    // The page is rendered twice as large as it is shown, so that it stays sharp.
    int render_width = static_cast<int>(std::lround(natural.cx * scale * 2.0));
    int render_height = static_cast<int>(std::lround(natural.cy * scale * 2.0));
    render_width = std::clamp(render_width, 16, 4096);
    render_height = std::clamp(render_height, 16, 4096);

    if (m_attempt_page == m_current_page && std::abs(m_attempt_zoom - m_zoom) < 0.001 &&
        m_attempt_width == render_width && m_attempt_height == render_height)
    {
        return;
    }

    m_attempt_page = m_current_page;
    m_attempt_zoom = m_zoom;
    m_attempt_width = render_width;
    m_attempt_height = render_height;

    // The new page is rendered into a separate bitmap first. The old one stays in place
    // until the new one is ready, so the preview never shows an empty page while the
    // document is being rendered.
    HBITMAP bitmap = RenderPage(m_current_page, render_width, render_height);
    if (!bitmap)
    {
        return;
    }

    BITMAP information{};
    if (GetObject(bitmap, sizeof(information), &information) == 0)
    {
        DeleteObject(bitmap);
        return;
    }

    if (m_page_bitmap)
    {
        DeleteObject(m_page_bitmap);
    }

    m_page_bitmap = bitmap;
    m_page_render_page = m_current_page;
    m_page_render_zoom = m_zoom;
    m_page_request_width = render_width;
    m_page_request_height = render_height;
    m_page_render_width = information.bmWidth;
    m_page_render_height = information.bmHeight;
}

void PagedPreviewer::Paint(HDC dc, const RECT& client)
{
    FillRect(dc, &client, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));

    if (m_page_count == 0)
    {
        return;
    }

    m_view = client;

    const RECT strip = StripRect();
    const RECT view = ViewRect();

    // The canvas of the page area.
    HBRUSH canvas = CreateSolidBrush(kCanvasColor);
    FillRect(dc, &view, canvas);
    DeleteObject(canvas);

    // The thumbnail strip.
    if (m_page_count > 1)
    {
        HBRUSH strip_brush = CreateSolidBrush(kStripColor);
        FillRect(dc, &strip, strip_brush);
        DeleteObject(strip_brush);

        ClampThumbScroll();

        const int thumbnail_width = Scale(kThumbnailWidth);
        const int margin = Scale(kThumbnailMargin);
        const int padding = Scale(kStripPadding);
        int y = strip.top + padding - m_thumb_scroll;
        for (size_t index = 0; index < m_page_count; ++index)
        {
            const int height = ThumbnailHeight(index);
            const RECT slot{ strip.left + (strip.right - strip.left - thumbnail_width) / 2, y,
                             strip.left + (strip.right - strip.left + thumbnail_width) / 2, y + height };

            if (slot.bottom >= strip.top && slot.top <= strip.bottom)
            {
                EnsureThumbnail(index);

                if (index == m_current_page)
                {
                    HPEN pen = CreatePen(PS_SOLID, 2, kSelectionColor);
                    HGDIOBJ previous_pen = SelectObject(dc, pen);
                    HGDIOBJ previous_brush = SelectObject(dc, GetStockObject(NULL_BRUSH));
                    Rectangle(dc, slot.left - 2, slot.top - 2, slot.right + 2, slot.bottom + 2);
                    SelectObject(dc, previous_brush);
                    SelectObject(dc, previous_pen);
                    DeleteObject(pen);
                }

                if (m_thumbnails[index].bitmap)
                {
                    HDC memory = CreateCompatibleDC(dc);
                    if (memory)
                    {
                        HGDIOBJ old = SelectObject(memory, m_thumbnails[index].bitmap);
                        StretchBlt(dc, slot.left, slot.top, slot.right - slot.left, slot.bottom - slot.top,
                                   memory, 0, 0, m_thumbnails[index].width, m_thumbnails[index].height,
                                   SRCCOPY);
                        SelectObject(memory, old);
                        DeleteDC(memory);
                    }
                }
            }

            y += height;
            if (index + 1 < m_page_count)
            {
                y += margin;
            }
        }
    }

    // The current page.
    EnsurePageBitmap();
    const RECT page = PageRect();
    if (m_page_bitmap && page.right > page.left && page.bottom > page.top)
    {
        HDC memory = CreateCompatibleDC(dc);
        if (memory)
        {
            HGDIOBJ old = SelectObject(memory, m_page_bitmap);
            // PreviewHost reuses its DC, so restore the stretch mode and brush origin
            // before handing it back.
            const int saved = SaveDC(dc);
            SetStretchBltMode(dc, HALFTONE);
            SetBrushOrgEx(dc, 0, 0, nullptr);
            StretchBlt(dc, page.left, page.top, page.right - page.left, page.bottom - page.top,
                       memory, 0, 0, m_page_render_width, m_page_render_height, SRCCOPY);
            RestoreDC(dc, saved);
            SelectObject(memory, old);
            DeleteDC(memory);
        }
    }
}

bool PagedPreviewer::Scroll(int steps, POINT cursor)
{
    if (m_page_count == 0 || steps == 0)
    {
        return false;
    }

    // Scrolling over the thumbnail strip moves the strip, everywhere else the page.
    const RECT strip = StripRect();
    if (strip.right > strip.left && cursor.x >= strip.left && cursor.x < strip.right)
    {
        const int previous = m_thumb_scroll;
        m_thumb_scroll -= steps * Scale(kPanStep);
        ClampThumbScroll();
        return m_thumb_scroll != previous;
    }

    // The page is moved first. When it cannot be moved any further, the wheel turns to
    // the next or to the previous page.
    const int previous_pan = m_pan_y;
    m_pan_y += steps * Scale(kPanStep);
    ClampPan();
    if (m_pan_y != previous_pan)
    {
        return true;
    }

    if (m_page_count <= 1)
    {
        return false;
    }

    size_t wanted = m_current_page;
    if (steps > 0)
    {
        if (m_current_page + 1 >= m_page_count)
        {
            return false;
        }

        wanted = m_current_page + 1;
    }
    else
    {
        if (m_current_page == 0)
        {
            return false;
        }

        wanted = m_current_page - 1;
    }

    m_current_page = wanted;
    m_pan_x = 0;
    m_pan_y = 0;
    m_zoom = 1.0;
    EnsureThumbnailVisible(m_current_page);
    return true;
}

void PagedPreviewer::EnsureThumbnailVisible(size_t index)
{
    if (index >= m_page_count)
    {
        return;
    }

    // The place of the thumbnail in the strip, without the scroll.
    int top = Scale(kStripPadding);
    for (size_t i = 0; i < index; ++i)
    {
        top += ThumbnailHeight(i) + Scale(kThumbnailMargin);
    }

    const int height = ThumbnailHeight(index);
    const int visible = m_view.bottom - m_view.top;
    if (top < m_thumb_scroll)
    {
        m_thumb_scroll = top;
    }
    else if (top + height > m_thumb_scroll + visible)
    {
        m_thumb_scroll = top + height - visible;
    }

    ClampThumbScroll();
}

bool PagedPreviewer::Zoom(int steps, POINT cursor)
{
    if (m_page_count == 0 || steps == 0)
    {
        return false;
    }

    // The zoom levels are relative to the size the page needs to fit into the preview.
    static constexpr double kLevels[] = { 0.25, 0.5, 0.75, 1.0, 1.5, 2.0, 3.0, 4.0, 6.0, 8.0 };

    int index = 0;
    for (int i = 0; i < static_cast<int>(std::size(kLevels)); ++i)
    {
        if (std::abs(kLevels[i] - m_zoom) < 0.001)
        {
            index = i;
            break;
        }
    }

    const double previous = m_zoom;
    index = std::clamp(index + steps, 0, static_cast<int>(std::size(kLevels)) - 1);
    m_zoom = kLevels[index];
    if (std::abs(m_zoom - previous) < 0.001)
    {
        return false;
    }

    // Keep the point under the pointer at the same place inside the page.
    const RECT before = PageRect();
    const double width = static_cast<double>(before.right) - before.left;
    const double height = static_cast<double>(before.bottom) - before.top;
    if (width > 0 && height > 0)
    {
        const double relative_x = (static_cast<double>(cursor.x) - before.left) / width;
        const double relative_y = (static_cast<double>(cursor.y) - before.top) / height;

        const RECT view = ViewRect();
        const int view_width = view.right - view.left;
        const int view_height = view.bottom - view.top;
        const SIZE natural = PageNaturalSize(m_current_page);
        const double fit = std::min(static_cast<double>(view_width) / natural.cx,
                                    static_cast<double>(view_height) / natural.cy);
        const double scale = fit * m_zoom;
        const double new_width = natural.cx * scale;
        const double new_height = natural.cy * scale;

        if (new_width > view_width)
        {
            const double left = static_cast<double>(cursor.x) - relative_x * new_width;
            m_pan_x = static_cast<int>(std::clamp(static_cast<double>(view.left) - left,
                                                  0.0,
                                                  new_width - view_width));
        }
        else
        {
            m_pan_x = 0;
        }

        if (new_height > view_height)
        {
            const double top = static_cast<double>(cursor.y) - relative_y * new_height;
            m_pan_y = static_cast<int>(std::clamp(static_cast<double>(view.top) - top,
                                                  0.0,
                                                  new_height - view_height));
        }
        else
        {
            m_pan_y = 0;
        }
    }

    ClampPan();
    return true;
}

bool PagedPreviewer::ResetZoom()
{
    if (m_page_count == 0 || (m_zoom == 1.0 && m_pan_x == 0 && m_pan_y == 0))
    {
        return false;
    }

    m_zoom = 1.0;
    m_pan_x = 0;
    m_pan_y = 0;
    return true;
}

bool PagedPreviewer::OnPointerDown(POINT point)
{
    if (m_page_count == 0)
    {
        return false;
    }

    // A click on a thumbnail selects that page.
    const RECT strip = StripRect();
    if (strip.right > strip.left && point.x >= strip.left && point.x < strip.right)
    {
        const int margin = Scale(kThumbnailMargin);
        const int padding = Scale(kStripPadding);
        int y = strip.top + padding - m_thumb_scroll;
        for (size_t index = 0; index < m_page_count; ++index)
        {
            const int height = ThumbnailHeight(index);
            const RECT slot{ strip.left, y, strip.right, y + height };
            if (point.y >= slot.top && point.y < slot.bottom)
            {
                if (index != m_current_page)
                {
                    m_current_page = index;
                    m_pan_x = 0;
                    m_pan_y = 0;
                    m_zoom = 1.0;
                }

                return true;
            }

            y += height;
            if (index + 1 < m_page_count)
            {
                y += margin;
            }
        }

        return true;
    }

    // Dragging pans the page when it does not fit.
    const RECT page = PageRect();
    const RECT view = ViewRect();
    if ((page.right - page.left) > (view.right - view.left) ||
        (page.bottom - page.top) > (view.bottom - view.top))
    {
        m_dragging = true;
        m_drag_origin = point;
        m_drag_pan_x = m_pan_x;
        m_drag_pan_y = m_pan_y;
        return true;
    }

    return false;
}

void PagedPreviewer::OnPointerMove(POINT point)
{
    if (!m_dragging)
    {
        return;
    }

    m_pan_x = m_drag_pan_x - (point.x - m_drag_origin.x);
    m_pan_y = m_drag_pan_y - (point.y - m_drag_origin.y);
    ClampPan();
}

void PagedPreviewer::OnPointerUp()
{
    m_dragging = false;
}
