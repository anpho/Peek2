#include "pch.h"
#include "ImagePreviewer.h"

namespace
{
    constexpr const wchar_t* kImageExtensions[] = {
        L".bmp", L".gif", L".ico", L".jpeg", L".jpg", L".png", L".tif", L".tiff", L".webp", L".avif"
    };

    void CheckHr(HRESULT result)
    {
        if (FAILED(result))
        {
            throw result;
        }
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

void ImagePreviewer::Paint(HDC dc, const RECT& client)
{
    FillRect(dc, &client, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));

    if (!m_dib || m_size.cx <= 0 || m_size.cy <= 0)
    {
        return;
    }

    const int client_width = client.right - client.left;
    const int client_height = client.bottom - client.top;
    if (client_width <= 0 || client_height <= 0)
    {
        return;
    }

    const double scale = std::min(
        static_cast<double>(client_width) / m_size.cx,
        static_cast<double>(client_height) / m_size.cy);
    const int width = std::max(1, static_cast<int>(m_size.cx * scale));
    const int height = std::max(1, static_cast<int>(m_size.cy * scale));
    const int x = client.left + (client_width - width) / 2;
    const int y = client.top + (client_height - height) / 2;

    HDC memory = CreateCompatibleDC(dc);
    if (!memory)
    {
        return;
    }

    HGDIOBJ old = SelectObject(memory, m_dib);
    SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, 0, 0, nullptr);
    StretchBlt(dc, x, y, width, height, memory, 0, 0, m_size.cx, m_size.cy, SRCCOPY);
    SelectObject(memory, old);
    DeleteDC(memory);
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
}
