#pragma once

#include "Model/FileItem.h"

#include <string>

// The smallest client area a preview may have. Content that is smaller is enlarged to
// it, so that the preview window stays usable.
constexpr int kMinPreviewWidth = 720;
constexpr int kMinPreviewHeight = 480;

// Posted by a previewer when a page rendered on a worker thread is ready.
constexpr UINT PreviewRenderCompletedMessage() { return WM_APP + 0x2D; }

class IPreviewer
{
public:
    virtual ~IPreviewer() = default;

    virtual bool Load(const FileItem& item) = 0;

    // Applies the user's text font (empty family = system default UI font) and
    // size in device-independent pixels. Previewers that render text override
    // this; others ignore it.
    virtual void SetFont(const std::wstring& /*family*/, int /*size*/) {}

    // The size the preview would like to have. It is used for previews that show no
    // content of a fixed size, for example text or file information.
    virtual SIZE PreferredSize() const = 0;

    // The natural size of the shown content in device pixels at 100 %. A size of zero
    // means that the preview shows no content of a fixed size.
    virtual SIZE ContentSize() const { return { 0, 0 }; }

    // The space the preview needs in addition to the scaled content, for example the
    // column with the page thumbnails. It is not scaled with the content.
    virtual SIZE ChromeSize() const { return { 0, 0 }; }

    // Computes the size of the client area for the given available area. The content is
    // scaled so that it fills the area completely and no empty border is left around it.
    virtual SIZE FitToArea(SIZE available) const
    {
        const SIZE content = ContentSize();
        if (content.cx <= 0 || content.cy <= 0)
        {
            // No content of a fixed size: keep the preferred size, but never grow
            // beyond the screen.
            SIZE size = PreferredSize();
            size.cx = std::min(size.cx, available.cx);
            size.cy = std::min(size.cy, available.cy);
            return size;
        }

        const SIZE chrome = ChromeSize();
        // The chrome has to fit into the available area on its own. A wide thumbnail
        // strip must not push the preview past the edge of the screen even when almost
        // no room is left for the content.
        const SIZE clamped_chrome{ std::min(std::max<LONG>(0, chrome.cx), available.cx),
                                   std::min(std::max<LONG>(0, chrome.cy), available.cy) };
        const LONG room_width = std::max<LONG>(1, available.cx - clamped_chrome.cx);
        const LONG room_height = std::max<LONG>(1, available.cy - clamped_chrome.cy);

        // The scale that fits the content into the available area.
        const double fit = std::min(static_cast<double>(room_width) / content.cx,
                                    static_cast<double>(room_height) / content.cy);

        // The content is enlarged until the preview is at least as big as the smallest
        // usable preview. It is never enlarged beyond the size of the screen.
        const double wanted_width = std::max(
            0.0,
            (static_cast<double>(kMinPreviewWidth) - static_cast<double>(clamped_chrome.cx)) / static_cast<double>(content.cx));
        const double wanted_height = std::max(
            0.0,
            (static_cast<double>(kMinPreviewHeight) - static_cast<double>(clamped_chrome.cy)) / static_cast<double>(content.cy));
        const double wanted = std::max(wanted_width, wanted_height);

        // Content that is larger than the screen is shrunk, content that is smaller is
        // enlarged up to the usable minimum. The scale is the same for the width and the
        // height, so the content keeps its proportions.
        const double scale = std::min(fit, std::max(1.0, wanted));

        SIZE result{};
        result.cx = clamped_chrome.cx + static_cast<int>(std::lround(content.cx * scale));
        result.cy = clamped_chrome.cy + static_cast<int>(std::lround(content.cy * scale));
        // Rounding, or a chrome that fills the area on its own, can add a pixel beyond
        // the work area. The content itself is scaled uniformly, so it stays proportional.
        result.cx = std::min(result.cx, available.cx);
        result.cy = std::min(result.cy, available.cy);
        return result;
    }

    // The resolution the preview is rendered at. Documents use it to turn their
    // physical size into pixels.
    virtual void SetDpi(UINT dpi) { m_dpi = dpi == 0 ? 96 : dpi; }

    // The window the preview is drawn in. Previewers that render on a worker thread
    // post a message to it when a new bitmap is ready.
    virtual void SetHostWindow(HWND) {}
    virtual void OnRenderCompleted() {}

    virtual void Paint(HDC, const RECT&) {}

    // The color used to clear the parent surface while a hosted preview does not cover
    // it completely. Previewers that draw their own content do not need it.
    virtual COLORREF BackgroundColor() const { return RGB(255, 255, 255); }

    // Previewers that host a foreign window (shell preview handlers, web views) create
    // their child window inside the preview host and report it back here.
    virtual bool RequiresHost() const { return false; }
    virtual HWND CreateHost(HWND, const RECT&) { return nullptr; }
    virtual void ResizeHost(const RECT&) {}
    virtual void DestroyHost() {}
    virtual void SetFocusToPreview() {}

    // Animated previews (video) ask the host to call OnAnimationTick on a timer instead
    // of owning a window of their own. They draw straight into the preview surface, so
    // the picture always matches the client area it is given.
    // Only the plain information preview is a fixed-size window. Rich previews
    // (documents, images, media) let the user resize the preview.
    virtual bool WantsFixedSizeWindow() const { return false; }

    virtual bool WantsAnimation() const { return false; }
    virtual void OnAnimationTick() {}

    // Vertical-only scrolling. The client area keeps the size it was given, so the
    // window never grows a horizontal scrollbar. The cursor is given in client
    // coordinates.
    virtual bool Scroll(int /*steps*/, POINT /*cursor*/) { return false; }

    // Sent by the preview's vertical scroll bar.
    virtual bool OnVScroll(UINT /*code*/, int /*position*/) { return false; }

    // Vertical scroll state of the content. Returns false when it fits. The
    // host applies these values to its own standard scroll bar so the system
    // draws it with the current Windows style and visibility setting.
    virtual bool ScrollMetrics(int& /*position*/, int& /*page*/, int& /*maximum*/) const
    {
        return false;
    }

    // Right click on the preview. The point is in client coordinates. Return
    // true when the previewer showed its own menu.
    virtual bool OnContextMenu(POINT /*point*/) { return false; }

    // Fired when the preview surface is clicked (used to toggle media playback).
    virtual void OnSurfaceClick() {}

    // Same click, with the point in client coordinates. Previewers that draw
    // clickable areas (e.g. a codec-download link in an error placeholder)
    // override this; the default does nothing.
    virtual void OnSurfaceClickAt(POINT /*point*/) {}

    // Fired when the pointer enters or leaves the preview surface. Previewers that draw
    // floating overlays (the media playback controls) use it to show and hide them.
    virtual void OnPointerHover(bool /*hovered*/) {}

    // Called when the user turns the mouse wheel while holding a modifier key. A positive step
    // zooms in. The cursor is passed in client coordinates so that the preview can keep the
    // content under the pointer in place while zooming.
    virtual bool Zoom(int /*steps*/, POINT /*cursor*/) { return false; }

    // Restores the default zoom level.
    virtual bool ResetZoom() { return false; }

    // Copies the current text selection, or all text when nothing is selected.
    virtual bool CopySelection() { return false; }

    // Documents made of pages can be rotated in 90 degree steps.
    virtual bool CanRotate() const { return false; }
    virtual int Rotation() const { return 0; }
    virtual bool Rotate(int /*steps*/) { return false; }

    // Pointer dragging, used to pan a zoomed preview. OnPointerDown returns true when the
    // preview took over the drag.
    virtual bool OnPointerDown(POINT /*point*/) { return false; }
    virtual void OnPointerMove(POINT /*point*/) {}
    virtual void OnPointerUp() {}

protected:
    UINT m_dpi = 96;
};
