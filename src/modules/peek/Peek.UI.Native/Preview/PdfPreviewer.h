#pragma once

#include "PagedPreviewer.h"

#include <wincodec.h>

#include <winrt/Windows.Data.Pdf.h>

// Shows a PDF file with the Windows PDF renderer (Windows.Data.Pdf). The pages are rendered
// by the system, so documents with any content work, and the pages can be zoomed.
class PdfPreviewer : public PagedPreviewer
{
public:
    static bool IsSupported(const FileItem& item);

    bool Load(const FileItem& item) override;

protected:
    size_t OpenDocument(const FileItem& item) override;
    HBITMAP RenderPage(size_t index, int width, int height) override;
    SIZE DocumentPageNaturalSize(size_t index) const override;
    void CloseDocument() override;
    bool SupportsAsyncRendering() const override { return true; }

private:
    HBITMAP DecodeImage(const std::vector<uint8_t>& bytes);

    winrt::Windows::Data::Pdf::PdfDocument m_document{ nullptr };

    // The size of every page in device independent pixels (1/96 inch), the unit the PDF
    // runtime reports.
    std::vector<SIZE> m_page_sizes;
    CComPtr<IWICImagingFactory> m_factory;
};
