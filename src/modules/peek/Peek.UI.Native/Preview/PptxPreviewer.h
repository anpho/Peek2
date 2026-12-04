#pragma once

#include "PagedPreviewer.h"

#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <thread>
#include <vector>

#include <wincodec.h>

// Shows a PowerPoint presentation page by page.
//
// The first version exported the whole deck to a temporary PDF before the preview
// window could be sized, which made large presentations slow to appear. This previewer
// instead exports slides one at a time through late-bound PowerPoint automation. It
// waits only for the slide count/size and the first slide, then lets the rest of the
// deck catch up in the background. PagedPreviewer renders every exported slide on its
// worker thread, so the UI still gets immediate zoom/pan feedback.
class PptxPreviewer : public PagedPreviewer
{
public:
    ~PptxPreviewer() override;

    static bool IsSupported(const FileItem& item);

    bool Load(const FileItem& item) override;

protected:
    size_t OpenDocument(const FileItem& item) override;
    HBITMAP RenderPage(size_t index, int width, int height) override;
    SIZE DocumentPageNaturalSize(size_t index) const override;
    bool SupportsAsyncRendering() const override { return true; }

private:
    void ExportThread(FileItem item);
    bool WaitForSlideCount();
    void StopExport();
    void DeleteTempDirectory();
    std::wstring SlidePath(size_t index) const;
    HBITMAP DecodeSlide(const std::wstring& path, int width, int height);

    mutable std::mutex m_metadata_mutex;
    std::condition_variable m_metadata_cv;
    std::vector<SIZE> m_slide_sizes;
    bool m_metadata_ready = false;

    std::atomic<bool> m_stop_export{ false };
    std::atomic<size_t> m_requested_slide{ 0 };
    std::thread m_export_thread;
    std::wstring m_temp_directory;

    // Created on the render worker, so it is used by one thread at a time.
    CComPtr<IWICImagingFactory> m_factory;
};
