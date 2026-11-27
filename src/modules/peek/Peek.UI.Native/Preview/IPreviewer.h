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
    // window never grows a horizontal scrollbar.
    virtual bool Scroll(int /*steps*/) { return false; }

    // Fired when the preview surface is clicked (used to toggle media playback).
    virtual void OnSurfaceClick() {}

    // Fired when the pointer enters or leaves the preview surface. Previewers that draw
    // floating overlays (the media playback controls) use it to show and hide them.
    virtual void OnPointerHover(bool /*hovered*/) {}
};
