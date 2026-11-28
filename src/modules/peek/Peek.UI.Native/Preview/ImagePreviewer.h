#pragma once

#include "IPreviewer.h"

#include <wincodec.h>

class ImagePreviewer final : public IPreviewer
{
public:
    static bool IsSupported(const FileItem& item);

    bool Load(const FileItem& item) override;
    SIZE PreferredSize() const override;
    SIZE ContentSize() const override { return m_size; }
    void Paint(HDC dc, const RECT& client) override;
    bool Scroll(int steps, POINT cursor) override;
    bool Zoom(int steps, POINT cursor) override;
    bool ResetZoom() override;
    bool OnPointerDown(POINT point) override;
    void OnPointerMove(POINT point) override;
    void OnPointerUp() override;

private:
    // The WIC decoder and its file stream are released as soon as the pixels have been
    // copied into the DIB; only the factory and the bitmap survive.
    CComPtr<IWICImagingFactory> m_factory;
    HBITMAP m_dib = nullptr;
    void* m_pixels = nullptr;
    SIZE m_size{};
    int m_stride = 0;

    // Zooming is relative to the size the picture needs to fit into the preview area.
    double m_zoom = 1.0;
    int m_pan_x = 0;
    int m_pan_y = 0;

    // The client area of the last paint, needed to map the pointer onto the picture.
    RECT m_view{};

    bool m_dragging = false;
    POINT m_drag_origin{};
    int m_drag_pan_x = 0;
    int m_drag_pan_y = 0;

    void ReleaseBitmap();
    RECT PictureRect() const;
    void ClampPan();
};
