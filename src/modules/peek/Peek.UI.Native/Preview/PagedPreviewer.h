#pragma once

#include "IPreviewer.h"

#include <vector>

// Base class for previews of documents that consist of pages (PDF, multi page TIFF).
//
// The layout shows a strip of page thumbnails on the left and the current page on the
// right. Documents with a single page only show the page itself. The window is sized
// after the page, so that the page fills it completely and no border is left around it.
// Ctrl + wheel zooms the page, the wheel scrolls it and dragging pans it.
class PagedPreviewer : public IPreviewer
{
public:
    bool Load(const FileItem& item) override;
    SIZE PreferredSize() const override { return { 1040, 720 }; }
    SIZE ContentSize() const override;
    SIZE ChromeSize() const override;
    void Paint(HDC dc, const RECT& client) override;
    bool Scroll(int steps, POINT cursor) override;
    bool Zoom(int steps, POINT cursor) override;
    bool ResetZoom() override;
    bool OnPointerDown(POINT point) override;
    void OnPointerMove(POINT point) override;
    void OnPointerUp() override;

protected:
    // Opens the document and returns the number of pages, 0 when it cannot be opened.
    virtual size_t OpenDocument(const FileItem& item) = 0;

    // Renders the page into a 32bpp DIB section of the given size and returns it, the caller
    // owns the bitmap. Returns nullptr when the page cannot be rendered.
    virtual HBITMAP RenderPage(size_t index, int width, int height) = 0;

    // The size of the page in pixels at 100%.
    virtual SIZE PageNaturalSize(size_t index) const = 0;

    // Called when the document is replaced.
    virtual void CloseDocument() {}

private:
    struct Thumbnail
    {
        HBITMAP bitmap = nullptr;
        int width = 0;
        int height = 0;
    };

    void ReleaseThumbnails();
    void ReleasePage();
    void ResetAttemptState();
    void EnsurePageBitmap();
    void EnsureThumbnail(size_t index);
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
    double m_page_render_zoom = -1.0;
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

    double m_zoom = 1.0;
    int m_pan_x = 0;
    int m_pan_y = 0;
    int m_thumb_scroll = 0;

    // The area the pages are shown in (client coordinates).
    RECT m_view{};

    bool m_dragging = false;
    POINT m_drag_origin{};
    int m_drag_pan_x = 0;
    int m_drag_pan_y = 0;
};
