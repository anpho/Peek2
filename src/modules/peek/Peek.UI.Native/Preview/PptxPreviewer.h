#pragma once

#include "PagedPreviewer.h"
#include "PptxDocument.h"

#include <wincodec.h>

#include <map>
#include <mutex>

// Shows a PowerPoint presentation by drawing the parts of every slide itself.
//
// A presentation is a zip archive of xml parts, so a page can be produced on its own
// without PowerPoint being installed and without converting the file first. What comes
// out is an approximation: shapes with their fill and outline, text with its size,
// colour and alignment, pictures and tables. Charts, diagrams, animations and the
// automatic shrinking of text are left out, and a rotated shape is drawn upright.
class PptxPreviewer : public PagedPreviewer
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
    // Decodes a picture out of the archive. The result is owned by the cache and stays
    // valid until the document is closed.
    HBITMAP DecodeImage(const std::wstring& part);

    pptx::Document m_document;
    long long m_slide_cx = 0;
    long long m_slide_cy = 0;

    std::mutex m_image_mutex;
    std::map<std::wstring, HBITMAP> m_images;
    CComPtr<IWICImagingFactory> m_factory;
};
