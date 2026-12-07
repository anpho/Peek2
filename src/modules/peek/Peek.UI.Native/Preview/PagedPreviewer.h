#pragma once

#include "IPreviewer.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

// Base class for previews of documents that consist of pages (PDF, multi page TIFF).
//
// The layout shows a strip of page thumbnails on the left and the current page on the
// right. Documents with a single page only show the page itself. The window is sized
// after the page, so that the page fills it completely and no border is left around it.
// Ctrl + wheel zooms the page, the wheel scrolls it and dragging pans it.
//
// Rendering a page can be expensive. Previewers that can render off the UI thread
// (SupportsAsyncRendering) hand the work to a single worker: the UI keeps the last
// bitmap on screen, stretches it to the new zoom level immediately and replaces it
// when the worker finishes. Stale results are discarded by a generation token.
class PagedPreviewer : public IPreviewer
{
public:
    ~PagedPreviewer() override;

    bool Load(const FileItem& item) override;
    SIZE PreferredSize() const override { return { 1040, 720 }; }
    void SetDpi(UINT dpi) override;
    SIZE ContentSize() const override;
    SIZE ChromeSize() const override;
    void Paint(HDC dc, const RECT& client) override;
    bool Scroll(int steps, POINT cursor) override;
    bool Zoom(int steps, POINT cursor) override;
    bool ResetZoom() override;
    bool CanRotate() const override;
    int Rotation() const override { return m_rotation; }
    bool Rotate(int steps) override;
    bool OnPointerDown(POINT point) override;
    void OnPointerMove(POINT point) override;
    void OnPointerUp() override;
    void SetHostWindow(HWND window) override;
    void OnRenderCompleted() override;

    // The unrotated size of a page in pixels at 100 %. PageNaturalSize() applies the
    // user rotation on top of it.
    SIZE PageNaturalSize(size_t index) const;

protected:
    // Opens the document and returns the number of pages, 0 when it cannot be opened.
    virtual size_t OpenDocument(const FileItem& item) = 0;

    // Renders the page into a 32bpp DIB section of the given size and returns it, the caller
    // owns the bitmap. Returns nullptr when the page cannot be rendered. May run on the
    // render worker thread.
    virtual HBITMAP RenderPage(size_t index, int width, int height) = 0;

    // The size of the page in pixels at 100 %, before rotation.
    virtual SIZE DocumentPageNaturalSize(size_t index) const = 0;

    // Called when the document is replaced.
    virtual void CloseDocument() {}

    // Renderers that are safe to call from a worker thread opt in here. WIC COM objects
    // created on the UI thread are not, so TIFF keeps its synchronous path.
    virtual bool SupportsAsyncRendering() const { return false; }

    void StopWorker();

private:
    struct Thumbnail
    {
        HBITMAP bitmap = nullptr;
        int width = 0;
        int height = 0;
    };

    enum class RenderKind : uint8_t
    {
        Page,
        Thumbnail,
        Prefetch,
    };

    struct RenderJob
    {
        RenderKind kind = RenderKind::Page;
        size_t index = 0;
        int width = 0;
        int height = 0;
        int rotation = 0;
        uint64_t token = 0;
        bool priority = false;
    };

    struct RenderResult
    {
        RenderJob job;
        HBITMAP bitmap = nullptr;
    };

    struct CachedPage
    {
        size_t index = 0;
        int width = 0;
        int height = 0;
        int rotation = 0;
        uint64_t token = 0;
        HBITMAP bitmap = nullptr;
    };

    void ReleaseThumbnails();
    void ReleasePage();
    void ReleasePageCache();
    void ResetAttemptState();
    bool SelectPage(size_t index);
    void EnsurePageBitmap();
    void InstallPageBitmap(HBITMAP bitmap, size_t index, int width, int height);
    void QueuePrefetch(size_t index, int current_width, int current_height);
    void TrimPageCache();
    void EnsureThumbnail(size_t index, bool priority = false);
    void StartWorker();
    void WorkerLoop();
    void QueueRender(const RenderJob& job);
    bool IsCurrentJob(const RenderJob& job) const;
    RECT PageRect() const;
    RECT StripRect() const;
    RECT ViewRect() const;
    int ThumbnailHeight(size_t index) const;
    void EnsureThumbnailVisible(size_t index);
    void ClampPan();
    void ClampThumbScroll();

    // Turns a length that was measured at 96dpi into a length at the resolution of the
    // screen the preview is shown on.
    int Scale(int value) const;

    size_t m_page_count = 0;
    size_t m_current_page = 0;
    std::vector<Thumbnail> m_thumbnails;

    // The rendered page and the state it was rendered for.
    HBITMAP m_page_bitmap = nullptr;
    size_t m_page_render_page = static_cast<size_t>(-1);
    int m_page_request_width = 0;
    int m_page_request_height = 0;
    int m_page_render_width = 0;
    int m_page_render_height = 0;

    // The state the page was last rendered for. A failed render is not repeated until
    // the zoom level changes again.
    size_t m_attempt_page = static_cast<size_t>(-1);
    double m_attempt_zoom = -1.0;
    int m_attempt_width = 0;
    int m_attempt_height = 0;
    int m_attempt_rotation = 0;

    // Up to two neighbouring pages are kept rendered so stepping through a document
    // can show the sharp page immediately. Everything here is invalidated when the
    // zoom, rotation, DPI or document changes.
    std::vector<CachedPage> m_page_cache;

    double m_zoom = 1.0;
    int m_pan_x = 0;
    int m_pan_y = 0;
    int m_thumb_scroll = 0;
    int m_rotation = 0;

    // The area the pages are shown in (client coordinates).
    RECT m_view{};

    bool m_dragging = false;
    POINT m_drag_origin{};
    int m_drag_pan_x = 0;
    int m_drag_pan_y = 0;

    // One worker serves page and thumbnail renders. Jobs are serialized so that the
    // renderer's COM objects are never used concurrently.
    std::thread m_render_thread;
    std::mutex m_render_mutex;
    std::condition_variable m_render_cv;
    std::deque<RenderJob> m_render_queue;
    std::vector<RenderResult> m_render_results;
    std::atomic<bool> m_render_stop{ true };
    std::atomic<HWND> m_notify_hwnd{ nullptr };
    uint64_t m_next_token = 0;
    uint64_t m_page_token = 0;
    std::vector<uint64_t> m_thumbnail_tokens;
};
