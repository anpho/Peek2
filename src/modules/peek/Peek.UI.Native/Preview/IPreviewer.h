#pragma once

#include "Model/FileItem.h"

class IPreviewer
{
public:
    virtual ~IPreviewer() = default;

    virtual bool Load(const FileItem& item) = 0;
    virtual SIZE PreferredSize() const = 0;
    virtual void Paint(HDC, const RECT&) {}

    // Previewers that host a foreign window (shell preview handlers, media, web views)
    // create their child window inside the preview host and report it back here.
    virtual bool RequiresHost() const { return false; }
    virtual HWND CreateHost(HWND, const RECT&) { return nullptr; }
    virtual void ResizeHost(const RECT&) {}
    virtual void DestroyHost() {}
    virtual void SetFocusToPreview() {}

    // Vertical-only scrolling. PreferredSize() keeps returning the natural size, so the
    // window never grows a horizontal scrollbar. The cursor is given in client coordinates.
    virtual bool Scroll(int /*steps*/, POINT /*cursor*/) { return false; }

    // Fired when the preview surface is clicked (used to toggle media playback).
    virtual void OnSurfaceClick() {}

    // Fired when the pointer enters or leaves the preview surface. Previewers that draw
    // floating overlays (the media playback controls) use it to show and hide them.
    virtual void OnPointerHover(bool /*hovered*/) {}

    // Called when the user turns the mouse wheel while holding a modifier key. A positive step
    // zooms in. The cursor is passed in client coordinates so that the preview can keep the
    // content under the pointer in place while zooming.
    virtual bool Zoom(int /*steps*/, POINT /*cursor*/) { return false; }

    // Restores the default zoom level.
    virtual bool ResetZoom() { return false; }

    // Pointer dragging, used to pan a zoomed preview. OnPointerDown returns true when the
    // preview took over the drag.
    virtual bool OnPointerDown(POINT /*point*/) { return false; }
    virtual void OnPointerMove(POINT /*point*/) {}
    virtual void OnPointerUp() {}
};
