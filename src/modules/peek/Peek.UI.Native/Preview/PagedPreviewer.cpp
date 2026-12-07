#include "pch.h"
#include "PagedPreviewer.h"
#include "PreviewHost.h"
#include "Trace.h"

#include <algorithm>

namespace
{
    // The column with the page thumbnails. The thumbnails are centered in it, so there
    // is a gap on the left and on the right.
    // Render pages at display resolution. Windows.Data.Pdf dominates render time and is
    // roughly linear in pixel count; a fixed 2x supersample made a 20 MB invoice take
    // 300-700 ms per page. Zoom still redraws at the requested size.
    constexpr double kPageRenderScale = 1.0;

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

    // Rotates a 32bpp DIB in 90 degree steps. The work happens on the render worker so
    // that the UI thread never copies a multi-megapixel bitmap.
    HBITMAP RotateBitmap(HBITMAP source, int rotation)
    {
        if (!source || rotation == 0)
        {
            return source;
        }

        BITMAP bitmap{};
        if (GetObject(source, sizeof(bitmap), &bitmap) == 0 || bitmap.bmBitsPixel != 32)
        {
            return source;
        }

        const int source_width = bitmap.bmWidth;
        const int source_height = std::abs(bitmap.bmHeight);
        if (source_width <= 0 || source_height <= 0)
        {
            return source;
        }

        std::vector<uint8_t> input(static_cast<size_t>(source_width) * source_height * 4);
        BITMAPINFO source_info{};
        source_info.bmiHeader.biSize = sizeof(source_info.bmiHeader);
        source_info.bmiHeader.biWidth = source_width;
        source_info.bmiHeader.biHeight = -source_height;
        source_info.bmiHeader.biPlanes = 1;
        source_info.bmiHeader.biBitCount = 32;
        source_info.bmiHeader.biCompression = BI_RGB;

        HDC screen = GetDC(nullptr);
        if (!screen || GetDIBits(screen,
                                 source,
                                 0,
                                 source_height,
                                 input.data(),
                                 &source_info,
                                 DIB_RGB_COLORS) == 0)
        {
            if (screen)
            {
                ReleaseDC(nullptr, screen);
            }

            return source;
        }

        const bool swaps = rotation == 90 || rotation == 270;
        const int target_width = swaps ? source_height : source_width;
        const int target_height = swaps ? source_width : source_height;
        std::vector<uint8_t> output(static_cast<size_t>(target_width) * target_height * 4);

        for (int y = 0; y < source_height; ++y)
        {
            for (int x = 0; x < source_width; ++x)
            {
                int target_x = x;
                int target_y = y;
                switch (rotation)
                {
                case 90:
                    target_x = source_height - 1 - y;
                    target_y = x;
                    break;
                case 180:
                    target_x = source_width - 1 - x;
                    target_y = source_height - 1 - y;
                    break;
                case 270:
                    target_x = y;
                    target_y = source_width - 1 - x;
                    break;
                default:
                    break;
                }

                const size_t from = (static_cast<size_t>(y) * source_width + x) * 4;
                const size_t to = (static_cast<size_t>(target_y) * target_width + target_x) * 4;
                std::copy_n(input.begin() + static_cast<std::ptrdiff_t>(from), 4, output.begin() + static_cast<std::ptrdiff_t>(to));
            }
        }

        BITMAPINFO target_info{};
        target_info.bmiHeader.biSize = sizeof(target_info.bmiHeader);
        target_info.bmiHeader.biWidth = target_width;
        target_info.bmiHeader.biHeight = -target_height;
        target_info.bmiHeader.biPlanes = 1;
        target_info.bmiHeader.biBitCount = 32;
        target_info.bmiHeader.biCompression = BI_RGB;

        void* pixels = nullptr;
        HBITMAP result = CreateDIBSection(nullptr, &target_info, DIB_RGB_COLORS, &pixels, nullptr, 0);
        if (result)
        {
            SetDIBits(screen, result, 0, target_height, output.data(), &target_info, DIB_RGB_COLORS);
        }

        ReleaseDC(nullptr, screen);
        DeleteObject(source);
        return result;
    }

    int BitmapWidth(HBITMAP bitmap)
    {
        BITMAP information{};
        if (!bitmap || GetObject(bitmap, sizeof(information), &information) == 0)
        {
            return 0;
        }

        return information.bmWidth;
    }

    int BitmapHeight(HBITMAP bitmap)
    {
        BITMAP information{};
        if (!bitmap || GetObject(bitmap, sizeof(information), &information) == 0)
        {
            return 0;
        }

        return std::abs(information.bmHeight);
    }
}

PagedPreviewer::~PagedPreviewer()
{
    StopWorker();
    ReleaseThumbnails();
    ReleasePage();
    ReleasePageCache();
}

bool PagedPreviewer::Load(const FileItem& item)
{
    StopWorker();
    ReleaseThumbnails();
    ReleasePage();
    ReleasePageCache();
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
    m_rotation = 0;
    m_thumbnails.resize(m_page_count);
    m_thumbnail_tokens.assign(m_page_count, 0);
    m_page_token = 0;
    return true;
}

void PagedPreviewer::StopWorker()
{
    {
        std::lock_guard lock(m_render_mutex);
        if (!m_render_thread.joinable())
        {
            return;
        }

        m_render_stop = true;
        m_render_queue.clear();
        m_render_cv.notify_all();
    }

    m_render_thread.join();

    // Results from a cancelled document must not be adopted by the next one.
    std::lock_guard lock(m_render_mutex);
    for (auto& result : m_render_results)
    {
        if (result.bitmap)
        {
            DeleteObject(result.bitmap);
        }
    }
    m_render_results.clear();
}

void PagedPreviewer::StartWorker()
{
    if (m_render_thread.joinable())
    {
        return;
    }

    m_render_stop = false;
    m_render_thread = std::thread(&PagedPreviewer::WorkerLoop, this);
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
    m_thumbnail_tokens.clear();
}

void PagedPreviewer::ReleasePage()
{
    if (m_page_bitmap)
    {
        DeleteObject(m_page_bitmap);
        m_page_bitmap = nullptr;
    }

    m_page_render_page = static_cast<size_t>(-1);
    m_page_request_width = 0;
    m_page_request_height = 0;
    m_page_render_width = 0;
    m_page_render_height = 0;
    m_page_token = 0;
    ResetAttemptState();
}

void PagedPreviewer::ReleasePageCache()
{
    for (auto& page : m_page_cache)
    {
        if (page.bitmap)
        {
            DeleteObject(page.bitmap);
            page.bitmap = nullptr;
        }
    }

    m_page_cache.clear();
}

bool PagedPreviewer::SelectPage(size_t index)
{
    if (index >= m_page_count || index == m_current_page)
    {
        return false;
    }

    const SIZE before = PageNaturalSize(m_current_page);
    const SIZE after = PageNaturalSize(index);

    // The old page bitmap must not be stretched into the new page's rectangle while the
    // worker renders. Drop it and its generation token; Paint shows the page-sized canvas
    // until the new bitmap arrives.
    ReleasePage();

    m_current_page = index;
    m_pan_x = 0;
    m_pan_y = 0;
    m_zoom = 1.0;
    EnsureThumbnailVisible(index);

    // A thumbnail is much cheaper than a full page. If the target page does not have one
    // yet, put it ahead of the page render so the first frame can show that page's content
    // instead of an empty canvas.
    if (SupportsAsyncRendering())
    {
        EnsureThumbnail(index, true);
    }

    if (before.cx != after.cx || before.cy != after.cy)
    {
        const HWND host = m_notify_hwnd.load();
        if (host && ::IsWindow(host))
        {
            ::PostMessageW(host, PreviewHost::SizeChangedMessage(), 0, 0);
        }
    }

    return true;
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
    m_attempt_rotation = 0;
}

void PagedPreviewer::SetDpi(UINT dpi)
{
    if (m_dpi == dpi)
    {
        return;
    }

    IPreviewer::SetDpi(dpi);
    ReleasePageCache();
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

SIZE PagedPreviewer::PageNaturalSize(size_t index) const
{
    SIZE size = index < m_page_count ? DocumentPageNaturalSize(index) : SIZE{ 1, 1 };
    if (m_rotation == 90 || m_rotation == 270)
    {
        std::swap(size.cx, size.cy);
    }

    return size;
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

bool PagedPreviewer::IsCurrentJob(const RenderJob& job) const
{
    if (job.rotation != m_rotation)
    {
        return false;
    }

    if (job.kind == RenderKind::Page)
    {
        return job.token == m_page_token;
    }

    if (job.kind == RenderKind::Prefetch)
    {
        if (job.token == m_page_token)
        {
            return true;
        }

        return std::any_of(m_page_cache.begin(), m_page_cache.end(), [&](const CachedPage& page) {
            return page.token == job.token;
        });
    }

    return job.index < m_thumbnail_tokens.size() && job.token == m_thumbnail_tokens[job.index];
}

void PagedPreviewer::QueueRender(const RenderJob& job)
{
    std::lock_guard lock(m_render_mutex);

    // A wheel burst produces many zoom levels in a few milliseconds. Only the newest
    // request for a given page is worth rendering.
    std::erase_if(m_render_queue, [&](const RenderJob& pending) {
        if (pending.kind == RenderKind::Prefetch)
        {
            const auto cached = std::find_if(m_page_cache.begin(), m_page_cache.end(), [&](const CachedPage& page) {
                return page.token == pending.token;
            });
            if (cached != m_page_cache.end())
            {
                cached->token = 0;
            }
        }

        return pending.kind == job.kind && pending.index == job.index;
    });

    // The current page normally goes first, but a page-switch thumbnail is rendered
    // before it: that small bitmap is needed for the first visible frame.
    if (job.priority)
    {
        m_render_queue.push_front(job);
    }
    else if (job.kind == RenderKind::Page)
    {
        // Keep priority thumbnails ahead even when the page render is queued afterwards.
        const auto first_normal = std::find_if(m_render_queue.begin(),
                                               m_render_queue.end(),
                                               [](const RenderJob& pending) { return !pending.priority; });
        m_render_queue.insert(first_normal, job);
    }
    else
    {
        m_render_queue.push_back(job);
    }

    m_render_cv.notify_one();
}

void PagedPreviewer::WorkerLoop()
{
    for (;;)
    {
        RenderJob job;
        {
            std::unique_lock lock(m_render_mutex);
            m_render_cv.wait(lock, [this] { return m_render_stop || !m_render_queue.empty(); });
            if (m_render_stop && m_render_queue.empty())
            {
                return;
            }

            auto next = std::find_if(m_render_queue.begin(), m_render_queue.end(), [&](const RenderJob& pending) {
                return IsCurrentJob(pending);
            });
            if (next == m_render_queue.end())
            {
                m_render_queue.clear();
                continue;
            }

            job = *next;
            m_render_queue.erase(next);
        }

        const ULONGLONG started = GetTickCount64();
        HBITMAP bitmap = nullptr;
        try
        {
            bitmap = RenderPage(job.index, job.width, job.height);
            if (bitmap && job.rotation != 0)
            {
                bitmap = RotateBitmap(bitmap, job.rotation);
            }
        }
        catch (...)
        {
            bitmap = nullptr;
        }

        PEEK_TRACE("paged render kind=%d page=%zu %dx%d rot=%d elapsed=%llums",
                          static_cast<int>(job.kind),
                          job.index,
                          job.width,
                          job.height,
                          job.rotation,
                          GetTickCount64() - started);

        {
            std::lock_guard lock(m_render_mutex);
            m_render_results.push_back({ job, bitmap });
        }

        const HWND window = m_notify_hwnd.load();
        if (window && ::IsWindow(window))
        {
            ::PostMessageW(window, PreviewRenderCompletedMessage(), 0, 0);
        }
    }
}

void PagedPreviewer::OnRenderCompleted()
{
    std::vector<RenderResult> results;
    {
        std::lock_guard lock(m_render_mutex);
        results.swap(m_render_results);
    }

    for (auto& result : results)
    {
        if (!IsCurrentJob(result.job))
        {
            if (result.bitmap)
            {
                DeleteObject(result.bitmap);
            }
            continue;
        }

        if (result.job.kind == RenderKind::Page || result.job.kind == RenderKind::Prefetch)
        {
            if (!result.bitmap)
            {
                continue;
            }

            bool promoted = result.job.kind == RenderKind::Prefetch &&
                            result.job.token == m_page_token;

            if (result.job.kind == RenderKind::Prefetch && !promoted)
            {
                const auto cached = std::find_if(m_page_cache.begin(),
                                                 m_page_cache.end(),
                                                 [&](const CachedPage& page) { return page.token == result.job.token; });
                if (cached == m_page_cache.end())
                {
                    DeleteObject(result.bitmap);
                    continue;
                }

                cached->bitmap = result.bitmap;
                cached->token = 0;
                TrimPageCache();
                continue;
            }

            InstallPageBitmap(result.bitmap, result.job.index, result.job.width, result.job.height);

            TrimPageCache();
            QueuePrefetch(m_current_page - 1, result.job.width, result.job.height);
            QueuePrefetch(m_current_page + 1, result.job.width, result.job.height);
        }
        else if (result.job.index < m_thumbnails.size())
        {
            auto& thumbnail = m_thumbnails[result.job.index];
            if (thumbnail.bitmap)
            {
                DeleteObject(thumbnail.bitmap);
            }

            thumbnail.bitmap = result.bitmap;
            thumbnail.width = BitmapWidth(result.bitmap);
            thumbnail.height = BitmapHeight(result.bitmap);
            if (!result.bitmap)
            {
                m_thumbnail_tokens[result.job.index] = 0;
            }
        }
        else if (result.bitmap)
        {
            DeleteObject(result.bitmap);
        }
    }
}

void PagedPreviewer::SetHostWindow(HWND window)
{
    m_notify_hwnd = window;
}

void PagedPreviewer::EnsureThumbnail(size_t index, bool priority)
{
    if (index >= m_thumbnails.size() || m_thumbnails[index].bitmap ||
        (m_thumbnail_tokens[index] != 0))
    {
        return;
    }

    // Render the unrotated page, then rotate the bitmap. The renderer expects the
    // document's own aspect ratio, not the rotated one.
    const SIZE natural = DocumentPageNaturalSize(index);
    const int width = Scale(kThumbnailWidth);
    const int height = natural.cx > 0
                           ? std::max(1, static_cast<int>(static_cast<double>(width) * natural.cy / natural.cx))
                           : width;

    if (SupportsAsyncRendering())
    {
        StartWorker();
        RenderJob job;
        job.kind = RenderKind::Thumbnail;
        job.index = index;
        job.width = width;
        job.height = height;
        job.rotation = m_rotation;
        job.token = ++m_next_token;
        job.priority = priority;
        m_thumbnail_tokens[index] = job.token;
        QueueRender(job);
        return;
    }

    HBITMAP bitmap = RenderPage(index, width, height);
    if (bitmap && m_rotation != 0)
    {
        bitmap = RotateBitmap(bitmap, m_rotation);
    }

    if (!bitmap)
    {
        return;
    }

    m_thumbnails[index].bitmap = bitmap;
    m_thumbnails[index].width = BitmapWidth(bitmap);
    m_thumbnails[index].height = BitmapHeight(bitmap);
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
    const SIZE document = DocumentPageNaturalSize(m_current_page);
    if (natural.cx <= 0 || natural.cy <= 0 || document.cx <= 0 || document.cy <= 0)
    {
        return;
    }

    const double fit = std::min(static_cast<double>(view_width) / natural.cx,
                                static_cast<double>(view_height) / natural.cy);
    const double scale = fit * m_zoom;

    int render_width = static_cast<int>(std::lround(document.cx * scale * kPageRenderScale));
    int render_height = static_cast<int>(std::lround(document.cy * scale * kPageRenderScale));
    render_width = std::clamp(render_width, 16, 4096);
    render_height = std::clamp(render_height, 16, 4096);

    const auto cached = std::find_if(m_page_cache.begin(), m_page_cache.end(), [&](const CachedPage& page) {
        return page.bitmap && page.index == m_current_page && page.rotation == m_rotation;
    });
    if (cached != m_page_cache.end())
    {
        HBITMAP bitmap = cached->bitmap;
        cached->bitmap = nullptr;
        m_page_cache.erase(cached);

        InstallPageBitmap(bitmap, m_current_page, render_width, render_height);

        m_attempt_page = m_current_page;
        m_attempt_zoom = m_zoom;
        m_attempt_width = render_width;
        m_attempt_height = render_height;
        m_attempt_rotation = m_rotation;

        QueuePrefetch(m_current_page - 1, render_width, render_height);
        QueuePrefetch(m_current_page + 1, render_width, render_height);
        return;
    }

    // If a prefetch for this page is still running, promote it instead of starting a
    // duplicate render. Its result will be installed as the current page.
    const auto pending = std::find_if(m_page_cache.begin(), m_page_cache.end(), [&](const CachedPage& page) {
        return page.token != 0 && page.index == m_current_page && page.rotation == m_rotation;
    });
    if (pending != m_page_cache.end())
    {
        m_page_token = pending->token;
        m_page_cache.erase(pending);

        m_attempt_page = m_current_page;
        m_attempt_zoom = m_zoom;
        m_attempt_width = render_width;
        m_attempt_height = render_height;
        m_attempt_rotation = m_rotation;
        return;
    }

    if (m_attempt_page == m_current_page && std::abs(m_attempt_zoom - m_zoom) < 0.001 &&
        m_attempt_width == render_width && m_attempt_height == render_height &&
        m_attempt_rotation == m_rotation)
    {
        return;
    }

    m_attempt_page = m_current_page;
    m_attempt_zoom = m_zoom;
    m_attempt_width = render_width;
    m_attempt_height = render_height;
    m_attempt_rotation = m_rotation;

    if (SupportsAsyncRendering())
    {
        StartWorker();
        RenderJob job;
        job.kind = RenderKind::Page;
        job.index = m_current_page;
        job.width = render_width;
        job.height = render_height;
        job.rotation = m_rotation;
        job.token = ++m_next_token;
        m_page_token = job.token;
        QueueRender(job);
        return;
    }

    // The new page is rendered into a separate bitmap first. The old one stays in place
    // until the new one is ready, so the preview never shows an empty page.
    HBITMAP bitmap = RenderPage(m_current_page, render_width, render_height);
    if (bitmap && m_rotation != 0)
    {
        bitmap = RotateBitmap(bitmap, m_rotation);
    }

    if (bitmap)
    {
        InstallPageBitmap(bitmap, m_current_page, render_width, render_height);
    }
}

void PagedPreviewer::InstallPageBitmap(HBITMAP bitmap, size_t index, int width, int height)
{
    if (m_page_bitmap)
    {
        DeleteObject(m_page_bitmap);
    }

    m_page_bitmap = bitmap;
    m_page_render_page = index;
    m_page_request_width = width;
    m_page_request_height = height;
    m_page_render_width = BitmapWidth(bitmap);
    m_page_render_height = BitmapHeight(bitmap);
}

void PagedPreviewer::QueuePrefetch(size_t index, int current_width, int current_height)
{
    if (!SupportsAsyncRendering() || index >= m_page_count || index == m_current_page ||
        std::abs(m_zoom - 1.0) > 0.001)
    {
        return;
    }

    // Derive the neighbour's size from the size the current page was actually rendered
    // at. ViewRect() is only updated during Paint(), so reading it here could use a stale
    // view and produce a one-pixel mismatch that makes the cache entry unusable.
    const SIZE current = DocumentPageNaturalSize(m_current_page);
    const SIZE target = DocumentPageNaturalSize(index);
    if (current.cx <= 0 || current.cy <= 0 || target.cx <= 0 || target.cy <= 0)
    {
        return;
    }

    const int width = std::clamp(static_cast<int>(std::lround(
                                     static_cast<double>(current_width) * target.cx / current.cx)),
                                 16,
                                 4096);
    const int height = std::clamp(static_cast<int>(std::lround(
                                      static_cast<double>(current_height) * target.cy / current.cy)),
                                  16,
                                  4096);
    const int rotation = m_rotation;

    for (auto it = m_page_cache.begin(); it != m_page_cache.end();)
    {
        const bool same = it->index == index && it->rotation == rotation;
        if (same && (it->bitmap || it->token != 0))
        {
            return;
        }

        // Drop a stale entry whose job was cancelled before it started.
        if (same)
        {
            it = m_page_cache.erase(it);
        }
        else
        {
            ++it;
        }
    }

    StartWorker();
    CachedPage page;
    page.index = index;
    page.width = width;
    page.height = height;
    page.rotation = rotation;
    page.token = ++m_next_token;
    m_page_cache.push_back(page);

    RenderJob job;
    job.kind = RenderKind::Prefetch;
    job.index = index;
    job.width = width;
    job.height = height;
    job.rotation = rotation;
    job.token = page.token;
    QueueRender(job);
}

void PagedPreviewer::TrimPageCache()
{
    for (auto it = m_page_cache.begin(); it != m_page_cache.end();)
    {
        if (it->index + 1 < m_current_page || it->index > m_current_page + 1)
        {
            if (it->bitmap)
            {
                DeleteObject(it->bitmap);
            }
            it = m_page_cache.erase(it);
        }
        else
        {
            ++it;
        }
    }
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

    // Queue the visible page before any thumbnail. The sharp render is produced on the
    // worker thread while a cached bitmap is stretched immediately below, so the first
    // page appears before the strip starts loading.
    EnsurePageBitmap();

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

    // The current page. While the sharp render is running, show this page's thumbnail
    // instead of an empty canvas. The thumbnail has the same aspect ratio as the page,
    // so stretching it to the page rectangle does not distort the content.
    const RECT page = PageRect();
    HBITMAP shown = nullptr;
    int shown_width = 0;
    int shown_height = 0;

    if (m_page_bitmap && m_page_render_page == m_current_page &&
        m_page_render_width > 0 && m_page_render_height > 0)
    {
        shown = m_page_bitmap;
        shown_width = m_page_render_width;
        shown_height = m_page_render_height;
    }
    else if (m_current_page < m_thumbnails.size())
    {
        const auto& thumbnail = m_thumbnails[m_current_page];
        if (thumbnail.bitmap && thumbnail.width > 0 && thumbnail.height > 0)
        {
            shown = thumbnail.bitmap;
            shown_width = thumbnail.width;
            shown_height = thumbnail.height;
        }
    }

    if (shown && page.right > page.left && page.bottom > page.top)
    {
        HDC memory = CreateCompatibleDC(dc);
        if (memory)
        {
            HGDIOBJ old = SelectObject(memory, shown);
            // PreviewHost reuses its DC, so restore the stretch mode and brush origin
            // before handing it back.
            const int saved = SaveDC(dc);
            SetStretchBltMode(dc, HALFTONE);
            SetBrushOrgEx(dc, 0, 0, nullptr);
            StretchBlt(dc, page.left, page.top, page.right - page.left, page.bottom - page.top,
                       memory, 0, 0, shown_width, shown_height, SRCCOPY);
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
        m_thumb_scroll += steps * Scale(kPanStep);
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

    return SelectPage(wanted);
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
    const double next_zoom = kLevels[index];
    if (std::abs(next_zoom - previous) < 0.001)
    {
        return false;
    }

    ReleasePageCache();

    // Capture the page rectangle BEFORE changing the zoom level. PageRect() uses m_zoom,
    // so taking it after the assignment would anchor against the new (wrong) rectangle.
    const RECT before = PageRect();
    m_zoom = next_zoom;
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
    ReleasePageCache();
    return true;
}

bool PagedPreviewer::CanRotate() const
{
    return m_page_count > 0;
}

bool PagedPreviewer::Rotate(int steps)
{
    if (m_page_count == 0 || steps == 0)
    {
        return false;
    }

    const int next = (m_rotation + steps * 90 % 360 + 360) % 360;
    if (next == m_rotation)
    {
        return false;
    }

    m_rotation = next;
    m_zoom = 1.0;
    m_pan_x = 0;
    m_pan_y = 0;
    m_thumb_scroll = 0;
    ResetAttemptState();
    ReleasePage();
    ReleasePageCache();
    ReleaseThumbnails();
    m_thumbnails.resize(m_page_count);
    m_thumbnail_tokens.assign(m_page_count, 0);
    m_page_token = 0;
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
                SelectPage(index);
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
