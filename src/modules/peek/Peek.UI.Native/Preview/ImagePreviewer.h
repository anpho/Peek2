#pragma once

#include "IPreviewer.h"

#include <wincodec.h>

class ImagePreviewer final : public IPreviewer
{
public:
    static bool IsSupported(const FileItem& item);

    bool Load(const FileItem& item) override;
    SIZE PreferredSize() const override;
    void Paint(HDC dc, const RECT& client) override;

private:
    CComPtr<IWICImagingFactory> m_factory;
    CComPtr<IWICBitmapSource> m_bitmap;
    HBITMAP m_dib = nullptr;
    void* m_pixels = nullptr;
    SIZE m_size{};
    int m_stride = 0;

    void ReleaseBitmap();
};
