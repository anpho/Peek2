#pragma once

#include "PagedPreviewer.h"

#include <wincodec.h>

// Shows a TIFF file. Multi page TIFFs are shown like a document: a strip of page thumbnails
// on the left and the current page on the right.
class TiffPreviewer : public PagedPreviewer
{
public:
    static bool IsSupported(const FileItem& item);

    bool Load(const FileItem& item) override;

protected:
    size_t OpenDocument(const FileItem& item) override;
    HBITMAP RenderPage(size_t index, int width, int height) override;
    SIZE DocumentPageNaturalSize(size_t index) const override;
    void CloseDocument() override;

private:
    CComPtr<IWICImagingFactory> m_factory;
    CComPtr<IWICBitmapDecoder> m_decoder;
    std::vector<SIZE> m_page_sizes;
};
