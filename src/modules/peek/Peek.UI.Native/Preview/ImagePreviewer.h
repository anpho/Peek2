#pragma once

#include "IPreviewer.h"

#include <wincodec.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

class ImagePreviewer final : public IPreviewer
{
public:
    ~ImagePreviewer() override;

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
    void SetHostWindow(HWND window) override;
    void OnRenderCompleted() override;

private:
    struct ImageResult
    {
        uint64_t generation = 0;
        bool quick = false;      // low-quality preview vs full-resolution image
        HBITMAP bitmap = nullptr;
        void* pixels = nullptr;
        SIZE size{};
        int stride = 0;
    };

    // Shared between the previewer (UI thread) and the decode worker. The worker
    // never touches the previewer itself, so cancelling a preview (destroying the
    // previewer) never blocks: we just mark the state cancelled and detach.
    struct WorkerState
    {
        std::wstring path;
        uint64_t generation = 0;
        std::atomic<bool> cancelled{ false };
        std::atomic<HWND> notify_hwnd{ nullptr };
        std::mutex result_mutex;
        std::vector<ImageResult> results;
    };

    // The WIC decoder and its file stream are released as soon as the pixels have been
    // copied into the DIB; only the factory and the bitmap survive.
    CComPtr<IWICImagingFactory> m_factory;
    HBITMAP m_dib = nullptr;
    void* m_pixels = nullptr;
    SIZE m_size{};          // logical image size (layout + zoom use this)
    SIZE m_dib_size{};      // actual pixel size of m_dib (may be a quick preview)
    int m_stride = 0;

    // True while the displayed DIB is a low-quality preview. A full-resolution
    // decode is running in the background to replace it.
    bool m_low_quality = false;

    std::shared_ptr<WorkerState> m_worker_state;
    std::thread m_worker;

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
    void StopWorker();
    static void WorkerDecode(std::shared_ptr<WorkerState> state, UINT width, UINT height);
    RECT PictureRect() const;
    void ClampPan();
};
