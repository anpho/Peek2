#include "pch.h"
#include "TiffPreviewer.h"

namespace
{
    constexpr const wchar_t* kTiffExtensions[] = { L".tif", L".tiff" };
}

bool TiffPreviewer::IsSupported(const FileItem& item)
{
    if (item.is_folder)
    {
        return false;
    }

    const auto extension = item.path.extension().wstring();
    for (const auto* candidate : kTiffExtensions)
    {
        if (_wcsicmp(extension.c_str(), candidate) == 0)
        {
            return true;
        }
    }

    return false;
}

bool TiffPreviewer::Load(const FileItem& item)
{
    CloseDocument();
    return PagedPreviewer::Load(item);
}

void TiffPreviewer::CloseDocument()
{
    m_decoder.Release();
    m_page_sizes.clear();
}

size_t TiffPreviewer::OpenDocument(const FileItem& item)
{
    CloseDocument();

    try
    {
        if (!m_factory)
        {
            const HRESULT factory_result = CoCreateInstance(CLSID_WICImagingFactory,
                                                            nullptr,
                                                            CLSCTX_INPROC_SERVER,
                                                            IID_PPV_ARGS(&m_factory));
            if (FAILED(factory_result))
            {
                return 0;
            }
        }

        const HRESULT decoder_result = m_factory->CreateDecoderFromFilename(item.path.c_str(),
                                                                             nullptr,
                                                                             GENERIC_READ,
                                                                             WICDecodeMetadataCacheOnDemand,
                                                                             &m_decoder);
        if (FAILED(decoder_result) || !m_decoder)
        {
            return 0;
        }

        UINT count = 0;
        if (FAILED(m_decoder->GetFrameCount(&count)) || count == 0)
        {
            return 0;
        }

        m_page_sizes.resize(count);
        for (UINT index = 0; index < count; ++index)
        {
            CComPtr<IWICBitmapFrameDecode> frame;
            if (FAILED(m_decoder->GetFrame(index, &frame)) || !frame)
            {
                m_page_sizes[index] = { 1, 1 };
                continue;
            }

            UINT width = 0;
            UINT height = 0;
            if (FAILED(frame->GetSize(&width, &height)) || width == 0 || height == 0)
            {
                m_page_sizes[index] = { 1, 1 };
                continue;
            }

            m_page_sizes[index] = { static_cast<LONG>(width), static_cast<LONG>(height) };
        }

        return count;
    }
    catch (...)
    {
        CloseDocument();
        return 0;
    }
}

HBITMAP TiffPreviewer::RenderPage(size_t index, int width, int height)
{
    if (!m_decoder || width <= 0 || height <= 0)
    {
        return nullptr;
    }

    CComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(m_decoder->GetFrame(static_cast<UINT>(index), &frame)) || !frame)
    {
        return nullptr;
    }

    CComPtr<IWICBitmapScaler> scaler;
    if (FAILED(m_factory->CreateBitmapScaler(&scaler)) || !scaler)
    {
        return nullptr;
    }

    if (FAILED(scaler->Initialize(static_cast<IWICBitmapSource*>(frame.p),
                                  static_cast<UINT>(width),
                                  static_cast<UINT>(height),
                                  WICBitmapInterpolationModeFant)))
    {
        return nullptr;
    }

    CComPtr<IWICFormatConverter> converter;
    if (FAILED(m_factory->CreateFormatConverter(&converter)) || !converter)
    {
        return nullptr;
    }

    if (FAILED(converter->Initialize(scaler,
                                     GUID_WICPixelFormat32bppBGR,
                                     WICBitmapDitherTypeNone,
                                     nullptr,
                                     0.0,
                                     WICBitmapPaletteTypeCustom)))
    {
        return nullptr;
    }

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;

    void* pixels = nullptr;
    HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (!bitmap || !pixels)
    {
        if (bitmap)
        {
            DeleteObject(bitmap);
        }

        return nullptr;
    }

    const UINT stride = static_cast<UINT>(width) * 4;
    const UINT buffer_size = stride * static_cast<UINT>(height);
    if (FAILED(converter->CopyPixels(nullptr, stride, buffer_size, static_cast<BYTE*>(pixels))))
    {
        DeleteObject(bitmap);
        return nullptr;
    }

    return bitmap;
}

SIZE TiffPreviewer::DocumentPageNaturalSize(size_t index) const
{
    if (index >= m_page_sizes.size())
    {
        return { 1, 1 };
    }

    return m_page_sizes[index];
}
