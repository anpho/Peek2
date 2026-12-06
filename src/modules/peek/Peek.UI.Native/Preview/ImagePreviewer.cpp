#include "pch.h"
#include "ImagePreviewer.h"
#include "Trace.h"

#include <fstream>

namespace
{
    constexpr const wchar_t* kImageExtensions[] = {
        L".bmp", L".gif", L".ico", L".jpeg", L".jpg", L".png", L".webp", L".avif"
    };

    // The zoom levels are relative to the size the picture needs to fit into the preview.
    constexpr double kZoomLevels[] = { 0.1, 0.25, 0.5, 0.75, 1.0, 1.5, 2.0, 3.0, 4.0, 6.0, 8.0 };
    constexpr int kPanStep = 48;

    // Images above either threshold are shown first as a low-quality preview and
    // then refreshed with a full decode on a worker thread.
    constexpr uintmax_t kLargeFileThreshold = 1024 * 1024; // 1 MiB
    constexpr UINT kQuickPreviewMaxEdge = 1280;             // short decode, fits most screens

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

    uintmax_t FileSizeBytes(const std::wstring& path)
    {
        std::error_code ec;
        const auto size = std::filesystem::file_size(path, ec);
        return ec ? 0 : size;
    }

    // The Shell thumbnail cache is the fastest source for a low-quality preview:
    // Explorer has usually already produced it, so getting it costs well under
    // 100 ms even for a huge image that WIC would need to fully decode.
    HBITMAP GetShellThumbnail(const std::wstring& path)
    {
        CComPtr<IShellItem> shell_item;
        if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr,
                                               IID_PPV_ARGS(&shell_item))) || !shell_item)
        {
            return nullptr;
        }

        CComQIPtr<IShellItemImageFactory> factory(shell_item);
        if (!factory)
        {
            return nullptr;
        }

        HBITMAP bitmap = nullptr;
        const SIZE requested{ kQuickPreviewMaxEdge, kQuickPreviewMaxEdge };
        if (FAILED(factory->GetImage(requested,
                                     SIIGBF_BIGGERSIZEOK | SIIGBF_THUMBNAILONLY,
                                     &bitmap)))
        {
            return nullptr;
        }
        return bitmap;
    }

    // EXIF orientation (1..8) -> WIC transform. Rotating by 90/270 swaps width
    // and height, which is why the decoded size must be taken from the
    // transformed source rather than the raw frame.
    // Reads the EXIF Orientation tag directly from the JPEG APP1 segment.
    // WIC's metadata query reader fails for some cameras; the raw bytes are
    // unambiguous and the tag layout is fixed by the EXIF spec.
    USHORT ReadJpegExifOrientation(const std::wstring& path)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file.is_open())
        {
            return 0;
        }

        std::vector<unsigned char> data(65536);
        file.read(reinterpret_cast<char*>(data.data()), data.size());
        const size_t length = static_cast<size_t>(file.gcount());
        if (length < 20 || data[0] != 0xFF || data[1] != 0xD8)
        {
            return 0;
        }

        // Locate the APP1 "Exif\0\0" segment.
        size_t pos = 2;
        while (pos + 4 < length)
        {
            if (data[pos] != 0xFF)
            {
                ++pos;
                continue;
            }
            const unsigned char marker = data[pos + 1];
            if (marker == 0xD8 || marker == 0x01)
            {
                pos += 2;
                continue;
            }
            if (marker == 0xD9 || marker == 0xDA)
            {
                break;
            }

            const size_t segment_length = (static_cast<size_t>(data[pos + 2]) << 8) | data[pos + 3];
            if (segment_length < 2 || pos + 2 + segment_length > length)
            {
                break;
            }

            if (marker == 0xE1 && pos + 10 < length &&
                memcmp(&data[pos + 4], "Exif\0\0", 6) == 0)
            {
                const size_t tiff = pos + 10;
                const bool little_endian = data[tiff] == 'I' && data[tiff + 1] == 'I';
                if (!little_endian && !(data[tiff] == 'M' && data[tiff + 1] == 'M'))
                {
                    return 0;
                }

                auto read16 = [&](size_t at) -> USHORT {
                    return little_endian
                        ? static_cast<USHORT>(data[at] | (data[at + 1] << 8))
                        : static_cast<USHORT>((data[at] << 8) | data[at + 1]);
                };
                auto read32 = [&](size_t at) -> uint32_t {
                    return little_endian
                        ? static_cast<uint32_t>(data[at]) | (static_cast<uint32_t>(data[at + 1]) << 8) |
                          (static_cast<uint32_t>(data[at + 2]) << 16) | (static_cast<uint32_t>(data[at + 3]) << 24)
                        : (static_cast<uint32_t>(data[at]) << 24) | (static_cast<uint32_t>(data[at + 1]) << 16) |
                          (static_cast<uint32_t>(data[at + 2]) << 8) | static_cast<uint32_t>(data[at + 3]);
                };

                const size_t ifd0 = tiff + read32(tiff + 4);
                if (ifd0 + 2 > length)
                {
                    return 0;
                }
                const USHORT entries = read16(ifd0);
                for (USHORT i = 0; i < entries; ++i)
                {
                    const size_t entry = ifd0 + 2 + static_cast<size_t>(i) * 12;
                    if (entry + 12 > length)
                    {
                        break;
                    }
                    if (read16(entry) == 0x0112 && read16(entry + 2) == 3)
                    {
                        const USHORT orientation = read16(entry + 8);
                        PEEK_TRACE("ImagePreviewer: EXIF orientation=%u", static_cast<unsigned>(orientation));
                        return orientation >= 1 && orientation <= 8 ? orientation : 0;
                    }
                }
                return 0;
            }

            pos += 2 + segment_length;
        }
        return 0;
    }

    WICBitmapTransformOptions ExifTransform(const std::wstring& path)
    {
        const USHORT orientation = ReadJpegExifOrientation(path);
        switch (orientation)
        {
        case 2: return WICBitmapTransformFlipHorizontal;
        case 3: return WICBitmapTransformRotate180;
        case 4: return WICBitmapTransformFlipVertical;
        case 5: return static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal);
        case 6: return WICBitmapTransformRotate90;
        case 7: return static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal);
        case 8: return WICBitmapTransformRotate270;
        default: return WICBitmapTransformRotate0;
        }
    }

    // Wraps a frame in a flip/rotator when EXIF requires it, and reports the
    // effective (post-transform) size.
    CComPtr<IWICBitmapSource> ApplyExifOrientation(IWICImagingFactory* factory,
                                                   IWICBitmapFrameDecode* frame,
                                                   const std::wstring& path,
                                                   SIZE* out_size)
    {
        CComPtr<IWICBitmapSource> source = frame;
        const WICBitmapTransformOptions transform = ExifTransform(path);
        if (transform != WICBitmapTransformRotate0)
        {
            CComPtr<IWICBitmapFlipRotator> rotator;
            if (SUCCEEDED(factory->CreateBitmapFlipRotator(&rotator)) &&
                SUCCEEDED(rotator->Initialize(frame, transform)))
            {
                source = rotator;
            }
        }

        UINT width = 0;
        UINT height = 0;
        if (SUCCEEDED(source->GetSize(&width, &height)) && width > 0 && height > 0)
        {
            out_size->cx = static_cast<LONG>(width);
            out_size->cy = static_cast<LONG>(height);
        }
        return source;
    }

    // Copies the pixels of a WIC source into a fresh 32bpp DIB section. The caller
    // owns the returned bitmap and must delete it. The original image dimensions
    // are reported separately so the window layout stays at full resolution.
    HBITMAP CopyToDib(IWICImagingFactory* factory, IWICBitmapSource* source,
                      UINT width, UINT height, void** out_pixels, int* out_stride)
    {
        CComPtr<IWICFormatConverter> converter;
        CheckHr(factory->CreateFormatConverter(&converter));
        CheckHr(converter->Initialize(source, GUID_WICPixelFormat32bppBGR,
                                      WICBitmapDitherTypeNone, nullptr, 0.0,
                                      WICBitmapPaletteTypeCustom));

        const int stride = static_cast<int>(width) * 4;
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = static_cast<LONG>(width);
        info.bmiHeader.biHeight = -static_cast<LONG>(height);
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;

        void* pixels = nullptr;
        HBITMAP dib = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
        if (!dib || !pixels)
        {
            if (dib)
            {
                DeleteObject(dib);
            }
            throw E_OUTOFMEMORY;
        }

        CheckHr(converter->CopyPixels(nullptr, static_cast<UINT>(stride),
                                      static_cast<UINT>(stride) * height,
                                      static_cast<BYTE*>(pixels)));
        *out_pixels = pixels;
        *out_stride = stride;
        return dib;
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

void ImagePreviewer::SetHostWindow(HWND window)
{
    if (m_worker_state)
    {
        m_worker_state->notify_hwnd.store(window);
    }
}

ImagePreviewer::~ImagePreviewer()
{
    StopWorker();
    ReleaseBitmap();
}

bool ImagePreviewer::Load(const FileItem& item)
{
    const ULONGLONG load_started = GetTickCount64();
    ReleaseBitmap();
    StopWorker();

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

        SIZE effective{};
        CComPtr<IWICBitmapSource> source = ApplyExifOrientation(m_factory, frame, item.path.wstring(), &effective);
        if (effective.cx <= 0 || effective.cy <= 0)
        {
            return false;
        }
        const UINT width = static_cast<UINT>(effective.cx);
        const UINT height = static_cast<UINT>(effective.cy);

        const bool large = FileSizeBytes(item.path.wstring()) > kLargeFileThreshold ||
                           width > kQuickPreviewMaxEdge || height > kQuickPreviewMaxEdge;
        PEEK_TRACE("ImagePreviewer: decode setup %lums large=%d size=%ux%u",
                   static_cast<long>(GetTickCount64() - load_started), large ? 1 : 0, width, height);

        if (!large)
        {
            // Small image: decode synchronously at full quality; it is fast enough.
            void* pixels = nullptr;
            int stride = 0;
            m_dib = CopyToDib(m_factory, source, width, height, &pixels, &stride);
            m_pixels = pixels;
            m_stride = stride;
            m_size = { static_cast<LONG>(width), static_cast<LONG>(height) };
            m_dib_size = m_size;
            m_low_quality = false;
        }
        else
        {
            // Large image: return immediately with the dimensions so the window
            // can open within ~100 ms. The worker produces a low-quality preview
            // first and then the full-resolution image; both arrive via messages.
            m_size = { static_cast<LONG>(width), static_cast<LONG>(height) };
            m_low_quality = true;
            m_dib = nullptr;
            m_pixels = nullptr;
            m_stride = 0;
            m_dib_size = {};

            auto state = std::make_shared<WorkerState>();
            state->path = item.path.wstring();
            state->notify_hwnd.store(m_worker_state ? m_worker_state->notify_hwnd.load() : nullptr);
            m_worker_state = state;
            m_worker = std::thread(&ImagePreviewer::WorkerDecode, state, width, height);
            PEEK_TRACE("ImagePreviewer: large image dispatched %lums",
                       static_cast<long>(GetTickCount64() - load_started));
        }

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

// Static worker: receives only a shared state, never the previewer. Cancelling
// (destroying the previewer) sets state->cancelled and detaches the thread, so
// this function can finish in the background without blocking the UI thread.
void ImagePreviewer::WorkerDecode(std::shared_ptr<WorkerState> state,
                                  UINT width, UINT height)
{
    const ULONGLONG started = GetTickCount64();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    struct CoUninit
    {
        ~CoUninit() { CoUninitialize(); }
    } uninit;

    auto notify = [&state]() {
        if (state->cancelled.load())
        {
            return;
        }
        const HWND window = state->notify_hwnd.load();
        if (window && ::IsWindow(window))
        {
            ::PostMessageW(window, PreviewRenderCompletedMessage(), 0, 0);
        }
    };

    auto publish = [&state](HBITMAP bitmap, void* pixels, int stride,
                            SIZE size, bool quick) {
        if (state->cancelled.load())
        {
            if (bitmap)
            {
                DeleteObject(bitmap);
            }
            return;
        }
        ImageResult result;
        result.generation = state->generation;
        result.quick = quick;
        result.bitmap = bitmap;
        result.pixels = pixels;
        result.stride = stride;
        result.size = size;
        std::lock_guard<std::mutex> lock(state->result_mutex);
        state->results.push_back(result);
    };

    try
    {
        CComPtr<IWICImagingFactory> factory;
        CheckHr(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                 IID_PPV_ARGS(&factory)));

        CComPtr<IWICBitmapDecoder> decoder;
        CheckHr(factory->CreateDecoderFromFilename(state->path.c_str(), nullptr, GENERIC_READ,
                                                   WICDecodeMetadataCacheOnDemand, &decoder));
        CComPtr<IWICBitmapFrameDecode> frame;
        CheckHr(decoder->GetFrame(0, &frame));

        SIZE effective{};
        CComPtr<IWICBitmapSource> source = ApplyExifOrientation(factory, frame, state->path, &effective);
        if (effective.cx <= 0 || effective.cy <= 0)
        {
            effective = { static_cast<LONG>(width), static_cast<LONG>(height) };
        }

        // Phase 1: quick low-quality preview. Shell thumbnails already honor
        // EXIF orientation and keep the image aspect ratio; WIC embedded
        // thumbnails are often square with black bars, so they are a fallback.
        int quick_kind = 0;
        if (!state->cancelled.load())
        {
            HBITMAP shell_bitmap = GetShellThumbnail(state->path);
            if (shell_bitmap)
            {
                BITMAP info{};
                GetObjectW(shell_bitmap, sizeof(info), &info);
                publish(shell_bitmap, nullptr, 0,
                        { info.bmWidth, std::abs(info.bmHeight) }, true);
                quick_kind = 2;
                notify();
            }
        }

        if (quick_kind == 0 && !state->cancelled.load())
        {
            CComPtr<IWICBitmapSource> thumbnail;
            if (SUCCEEDED(decoder->GetThumbnail(&thumbnail)) && thumbnail)
            {
                UINT tw = 0;
                UINT th = 0;
                if (SUCCEEDED(thumbnail->GetSize(&tw, &th)) && tw > 0 && th > 0)
                {
                    void* pixels = nullptr;
                    int stride = 0;
                    HBITMAP bitmap = CopyToDib(factory, thumbnail, tw, th, &pixels, &stride);
                    publish(bitmap, pixels, stride, { static_cast<LONG>(tw), static_cast<LONG>(th) }, true);
                    quick_kind = 1;
                    notify();
                }
            }
        }

        PEEK_TRACE("ImagePreviewer: quick preview ready %lums (source=%d)",
                   static_cast<long>(GetTickCount64() - started), quick_kind);

        // Phase 2: full-resolution decode with EXIF orientation applied.
        if (!state->cancelled.load())
        {
            void* pixels = nullptr;
            int stride = 0;
            HBITMAP bitmap = CopyToDib(factory, source,
                                       static_cast<UINT>(effective.cx),
                                       static_cast<UINT>(effective.cy),
                                       &pixels, &stride);
            publish(bitmap, pixels, stride, effective, false);
            PEEK_TRACE("ImagePreviewer: full decode %lums",
                       static_cast<long>(GetTickCount64() - started));
            notify();
        }
    }
    catch (...)
    {
        PEEK_TRACE("ImagePreviewer: worker failed %lums",
                   static_cast<long>(GetTickCount64() - started));
    }
}

void ImagePreviewer::OnRenderCompleted()
{
    if (!m_worker_state)
    {
        return;
    }

    std::vector<ImageResult> results;
    {
        std::lock_guard<std::mutex> lock(m_worker_state->result_mutex);
        results.swap(m_worker_state->results);
    }

    for (auto& result : results)
    {
        if (!result.bitmap)
        {
            continue;
        }

        // A stale quick preview must not replace an already-installed full image.
        if (result.quick && !m_low_quality)
        {
            DeleteObject(result.bitmap);
            continue;
        }

        if (m_dib)
        {
            DeleteObject(m_dib);
        }
        m_dib = result.bitmap;
        m_pixels = result.pixels;
        m_stride = result.stride;
        m_size = result.size;
        m_dib_size = result.size;
        m_low_quality = result.quick;
    }
}

void ImagePreviewer::StopWorker()
{
    if (m_worker_state)
    {
        // Never join: the worker may be in a multi-second full decode. Mark it
        // cancelled and detach; the shared state keeps its data alive.
        m_worker_state->cancelled.store(true);
        {
            std::lock_guard<std::mutex> lock(m_worker_state->result_mutex);
            for (auto& result : m_worker_state->results)
            {
                if (result.bitmap)
                {
                    DeleteObject(result.bitmap);
                }
            }
            m_worker_state->results.clear();
        }
        m_worker_state.reset();
    }

    if (m_worker.joinable())
    {
        m_worker.detach();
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
    if (m_pixels == nullptr)
    {
        // Shell thumbnails are 32bpp with alpha.
        BLENDFUNCTION blend{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        if (!AlphaBlend(dc, rect.left, rect.top, width, height, memory,
                        0, 0, m_dib_size.cx, m_dib_size.cy, blend))
        {
            SetStretchBltMode(dc, HALFTONE);
            SetBrushOrgEx(dc, 0, 0, nullptr);
            StretchBlt(dc, rect.left, rect.top, width, height, memory,
                       0, 0, m_dib_size.cx, m_dib_size.cy, SRCCOPY);
        }
    }
    else
    {
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
        StretchBlt(dc, rect.left, rect.top, width, height, memory,
                   0, 0, m_dib_size.cx, m_dib_size.cy, SRCCOPY);
    }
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
    m_dib_size = {};
    m_stride = 0;
    m_low_quality = false;
    m_zoom = 1.0;
    m_pan_x = 0;
    m_pan_y = 0;
    m_dragging = false;
}
