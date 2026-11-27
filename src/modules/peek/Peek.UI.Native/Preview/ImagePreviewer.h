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
    // The WIC decoder and its file stream are released as soon as the pixels have been
    // copied into the DIB; only the factory and the bitmap survive.
    CComPtr<IWICImagingFactory> m_factory;
    HBITMAP m_dib = nullptr;
    void* m_pixels = nullptr;
    SIZE m_size{};
    int m_stride = 0;

    void ReleaseBitmap();
};
