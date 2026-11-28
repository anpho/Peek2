#include "pch.h"
#include "ImagePreviewer.h"

namespace
{
    constexpr const wchar_t* kImageExtensions[] = {
        L".bmp", L".gif", L".ico", L".jpeg", L".jpg", L".png", L".webp", L".avif"
    };

    // The zoom levels are relative to the size the picture needs to fit into the preview.
    constexpr double kZoomLevels[] = { 0.1, 0.25, 0.5, 0.75, 1.0, 1.5, 2.0, 3.0, 4.0, 6.0, 8.0 };
    constexpr int kPanStep = 48;

    void CheckHr(HRESULT result)
    {
        if (FAILED(result))
        {
            throw result;
        }
    }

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

bool ImagePreviewer::IsSupported(const FileItem& item)
{
    if (item.is_folder)
    {
        return false;
    }

    const auto extension = item.path.extension().wstring();
    for (const auto* candidate : kImageExtensions)
    {
        if (_wcsicmp(extension.c_str(), candidate) == 0)
        {
            return true;
        }
    }

    return false;
}

bool ImagePreviewer::Load(const FileItem& item)
{
    ReleaseBitmap();

    try
    {
        if (!m_factory)
        {
            CheckHr(CoCreateInstance(
                CLSID_WICImagingFactory,
                nullptr,
                CLSCTX_INPROC_SERVER,
                IID_PPV_ARGS(&m_factory)));
        }

        CComPtr<IWICBitmapDecoder> decoder;
        CheckHr(m_factory->CreateDecoderFromFilename(
            item.path.c_str(),
            nullptr,
            GENERIC_READ,
            WICDecodeMetadataCacheOnDemand,
            &decoder));

        CComPtr<IWICBitmapFrameDecode> frame;
        CheckHr(decoder->GetFrame(0, &frame));

        CComPtr<IWICFormatConverter> converter;
        CheckHr(m_factory->CreateFormatConverter(&converter));
        CheckHr(converter->Initialize(
            frame,
            GUID_WICPixelFormat32bppBGR,
            WICBitmapDitherTypeNone,
            nullptr,
            0.0,
            WICBitmapPaletteTypeCustom));

        UINT width = 0;
        UINT height = 0;
        CheckHr(converter->GetSize(&width, &height));
        if (width == 0 || height == 0)
        {
            return false;
        }

        m_stride = static_cast<int>(width) * 4;
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = static_cast<LONG>(width);
        info.bmiHeader.biHeight = -static_cast<LONG>(height);
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;

        void* pixels = nullptr;
        m_dib = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
        if (!m_dib || !pixels)
        {
            return false;
        }

        const UINT buffer_size = static_cast<UINT>(m_stride) * height;
        CheckHr(converter->CopyPixels(nullptr, static_cast<UINT>(m_stride), buffer_size, static_cast<BYTE*>(pixels)));

        m_pixels = pixels;
        m_size = { static_cast<LONG>(width), static_cast<LONG>(height) };
        m_zoom = 1.0;
        m_pan_x = 0;
        m_pan_y = 0;
        m_dragging = false;

        // decoder/frame/converter are scoped to this function: releasing them here closes
        // the file handle immediately instead of keeping the image file locked while Peek
        // shows the preview.
        return true;
    }
    catch (...)
    {
        ReleaseBitmap();
        return false;
    }
}

SIZE ImagePreviewer::PreferredSize() const
{
    return m_size;
}

RECT ImagePreviewer::PictureRect() const
{
    RECT rect{};

    const int client_width = m_view.right - m_view.left;
    const int client_height = m_view.bottom - m_view.top;
    if (client_width <= 0 || client_height <= 0 || m_size.cx <= 0 || m_size.cy <= 0)
    {
        return rect;
    }

    const double fit = std::min(
        static_cast<double>(client_width) / m_size.cx,
        static_cast<double>(client_height) / m_size.cy);
    const double scale = fit * m_zoom;
    int width = std::max(1, static_cast<int>(m_size.cx * scale));
    int height = std::max(1, static_cast<int>(m_size.cy * scale));

    // The window is sized after the picture, so the picture fills the whole area.
    // Rounding may leave a pixel or two, which is taken up here so that no border shows.
    if (width <= client_width && client_width - width <= 2)
    {
        width = client_width;
    }

    if (height <= client_height && client_height - height <= 2)
    {
        height = client_height;
    }

    // A picture that fits is centered, a bigger one is panned.
    rect.left = width <= client_width ? m_view.left + (client_width - width) / 2 : m_view.left - m_pan_x;
    rect.top = height <= client_height ? m_view.top + (client_height - height) / 2 : m_view.top - m_pan_y;
    rect.right = rect.left + width;
    rect.bottom = rect.top + height;
    return rect;
}

void ImagePreviewer::ClampPan()
{
    const RECT rect = PictureRect();
    const int client_width = m_view.right - m_view.left;
    const int client_height = m_view.bottom - m_view.top;
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;

    m_pan_x = width > client_width ? std::clamp(m_pan_x, 0, width - client_width) : 0;
    m_pan_y = height > client_height ? std::clamp(m_pan_y, 0, height - client_height) : 0;
}

void ImagePreviewer::Paint(HDC dc, const RECT& client)
{
    FillRect(dc, &client, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));

    if (!m_dib || m_size.cx <= 0 || m_size.cy <= 0)
    {
        return;
    }

    m_view = client;

    const RECT rect = PictureRect();
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    if (width <= 0 || height <= 0)
    {
        return;
    }

    HDC memory = CreateCompatibleDC(dc);
    if (!memory)
    {
        return;
    }

    HGDIOBJ old = SelectObject(memory, m_dib);
    SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, 0, 0, nullptr);
    StretchBlt(dc, rect.left, rect.top, width, height, memory, 0, 0, m_size.cx, m_size.cy, SRCCOPY);
    SelectObject(memory, old);
    DeleteDC(memory);
}

bool ImagePreviewer::Scroll(int steps, POINT)
{
    if (!m_dib || steps == 0)
    {
        return false;
    }

    const RECT rect = PictureRect();
    const int client_height = m_view.bottom - m_view.top;
    if ((rect.bottom - rect.top) <= client_height)
    {
        return false;
    }

    const int previous = m_pan_y;
    m_pan_y += steps * kPanStep;
    ClampPan();
    return m_pan_y != previous;
}

bool ImagePreviewer::Zoom(int steps, POINT cursor)
{
    if (!m_dib || m_size.cx <= 0 || steps == 0)
    {
        return false;
    }

    const double previous_zoom = m_zoom;
    const double next_zoom = NextZoomLevel(m_zoom, steps);
    if (std::abs(next_zoom - previous_zoom) < 0.001)
    {
        return false;
    }

    const int client_width = m_view.right - m_view.left;
    const int client_height = m_view.bottom - m_view.top;
    if (client_width <= 0 || client_height <= 0)
    {
        m_zoom = next_zoom;
        return true;
    }

    const double fit = std::min(
        static_cast<double>(client_width) / m_size.cx,
        static_cast<double>(client_height) / m_size.cy);
    const double old_width = m_size.cx * fit * previous_zoom;
    const double old_height = m_size.cy * fit * previous_zoom;
    const double new_width = m_size.cx * fit * next_zoom;
    const double new_height = m_size.cy * fit * next_zoom;

    // Keep the point under the pointer at the same place inside the picture.
    const RECT before = PictureRect();
    const double relative_x = old_width > 0 ? (static_cast<double>(cursor.x) - before.left) / old_width : 0.5;
    const double relative_y = old_height > 0 ? (static_cast<double>(cursor.y) - before.top) / old_height : 0.5;

    m_zoom = next_zoom;

    if (new_width > client_width)
    {
        const double left = static_cast<double>(cursor.x) - relative_x * new_width;
        m_pan_x = static_cast<int>(std::clamp(static_cast<double>(m_view.left) - left, 0.0, new_width - client_width));
    }
    else
    {
        m_pan_x = 0;
    }

    if (new_height > client_height)
    {
        const double top = static_cast<double>(cursor.y) - relative_y * new_height;
        m_pan_y = static_cast<int>(std::clamp(static_cast<double>(m_view.top) - top, 0.0, new_height - client_height));
    }
    else
    {
        m_pan_y = 0;
    }

    return true;
}

bool ImagePreviewer::ResetZoom()
{
    if (!m_dib || (m_zoom == 1.0 && m_pan_x == 0 && m_pan_y == 0))
    {
        return false;
    }

    m_zoom = 1.0;
    m_pan_x = 0;
    m_pan_y = 0;
    return true;
}

bool ImagePreviewer::OnPointerDown(POINT point)
{
    if (!m_dib)
    {
        return false;
    }

    const RECT rect = PictureRect();
    const int client_width = m_view.right - m_view.left;
    const int client_height = m_view.bottom - m_view.top;
    if ((rect.right - rect.left) <= client_width && (rect.bottom - rect.top) <= client_height)
    {
        // The picture fits completely, there is nothing to pan.
        return false;
    }

    m_dragging = true;
    m_drag_origin = point;
    m_drag_pan_x = m_pan_x;
    m_drag_pan_y = m_pan_y;
    return true;
}

void ImagePreviewer::OnPointerMove(POINT point)
{
    if (!m_dragging)
    {
        return;
    }

    m_pan_x = m_drag_pan_x - (point.x - m_drag_origin.x);
    m_pan_y = m_drag_pan_y - (point.y - m_drag_origin.y);
    ClampPan();
}

void ImagePreviewer::OnPointerUp()
{
    m_dragging = false;
}

void ImagePreviewer::ReleaseBitmap()
{
    if (m_dib)
    {
        DeleteObject(m_dib);
        m_dib = nullptr;
    }

    m_pixels = nullptr;
    m_size = {};
    m_stride = 0;
    m_zoom = 1.0;
    m_pan_x = 0;
    m_pan_y = 0;
    m_dragging = false;
}
