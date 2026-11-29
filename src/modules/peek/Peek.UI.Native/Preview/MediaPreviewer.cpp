#include "pch.h"
#include "MediaPreviewer.h"
#include "MediaEngineApi.h"
#include "PreviewHost.h"

#include "Trace.h"

#include <mfapi.h>

namespace
{
    constexpr const wchar_t* kMediaExtensions[] = {
        // Video
        L".mp4", L".m4v", L".mov", L".wmv", L".avi", L".mkv", L".webm", L".mpg", L".mpeg",
        L".3gp", L".3g2", L".ts", L".mts", L".m2ts", L".asf", L".hevc", L".h265",
        // Audio
        L".mp3", L".m4a", L".aac", L".wav", L".wma", L".flac", L".ogg", L".oga", L".opus", L".aiff", L".amr"
    };

    constexpr SIZE kDefaultVideoSize{ 960, 540 };
    constexpr SIZE kAudioSize{ 560, 220 };

    constexpr const wchar_t* kAudioExtensions[] = {
        L".mp3", L".m4a", L".aac", L".wav", L".wma", L".flac", L".ogg", L".oga", L".opus", L".aiff", L".amr"
    };

    bool IsLikelyAudio(const std::filesystem::path& path)
    {
        const auto extension = path.extension().wstring();
        for (const auto* candidate : kAudioExtensions)
        {
            if (_wcsicmp(extension.c_str(), candidate) == 0)
            {
                return true;
            }
        }

        return false;
    }

    std::atomic<int> g_mf_users{ 0 };

    bool AcquireMediaFoundation()
    {
        if (g_mf_users.fetch_add(1) == 0)
        {
            if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_FULL)))
            {
                g_mf_users.fetch_sub(1);
                return false;
            }
        }

        return true;
    }

    void ReleaseMediaFoundation()
    {
        if (g_mf_users.fetch_sub(1) == 1)
        {
            MFShutdown();
        }
    }

    // DXGI_FORMAT_B8G8R8A8_UNORM – the pixel format TransferVideoFrame produces.
    constexpr UINT32 kTransferPixelFormat = 87;

    // Computes the letterboxed destination rectangle inside the surface.
    RECT ComputeDestRect(const SIZE& video, int surface_w, int surface_h)
    {
        if (video.cx <= 0 || video.cy <= 0 || surface_w <= 0 || surface_h <= 0)
        {
            return { 0, 0, surface_w, surface_h };
        }

        const double scale = std::min(static_cast<double>(surface_w) / video.cx,
                                      static_cast<double>(surface_h) / video.cy);
        const int w = std::max(1, static_cast<int>(std::lround(video.cx * scale)));
        const int h = std::max(1, static_cast<int>(std::lround(video.cy * scale)));

        return {
            (surface_w - w) / 2,
            (surface_h - h) / 2,
            (surface_w - w) / 2 + w,
            (surface_h - h) / 2 + h,
        };
    }
}

// Frame-server video surface. The media engine writes each frame into a WIC bitmap
// via TransferVideoFrame; the bitmap is then blitted to the host window with GDI.
// This gives us full control over scaling: the engine letterboxes the video into
// whatever destination rectangle we hand it, and the window can be resized freely.
class VideoFrameSurface
{
public:
    bool Initialize(HWND host)
    {
        if (!host)
        {
            return false;
        }

        m_host = host;

        HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                                      CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_wic));
        if (FAILED(hr) || !m_wic)
        {
            PEEK_TRACE("WIC: CoCreateInstance failed hr=0x%08X", static_cast<unsigned>(hr));
            return false;
        }

        RECT client{};
        GetClientRect(host, &client);
        const int w = client.right - client.left;
        const int h = client.bottom - client.top;
        return Resize(w > 0 ? w : 1, h > 0 ? h : 1);
    }

    bool Resize(int width, int height)
    {
        if (!m_wic || width <= 0 || height <= 0)
        {
            return false;
        }

        if (m_bitmap && m_width == width && m_height == height)
        {
            return true;
        }

        m_bitmap.Release();
        const HRESULT hr = m_wic->CreateBitmap(width, height, GUID_WICPixelFormat32bppBGRA,
                                               WICBitmapCacheOnLoad, &m_bitmap);
        if (FAILED(hr) || !m_bitmap)
        {
            PEEK_TRACE("WIC: CreateBitmap(%d,%d) hr=0x%08X", width, height, static_cast<unsigned>(hr));
            m_width = 0;
            m_height = 0;
            return false;
        }

        m_width = width;
        m_height = height;
        PEEK_TRACE("Surface: bitmap %dx%d", width, height);
        return true;
    }

    // Pulls the current frame from the engine and draws it on the host window.
    void Render(IMFMediaEngine* engine, const SIZE& video)
    {
        if (!engine || !m_bitmap || m_width <= 0 || m_height <= 0)
        {
            return;
        }

        // Drive the engine's frame delivery. Must be called periodically.
        LONGLONG pts = 0;
        engine->OnVideoStreamTick(&pts);

        // TransferVideoFrame scales and letterboxes the video into the destination rect
        // and fills the remaining area with the border colour.
        const RECT dest = ComputeDestRect(video, m_width, m_height);
        const MFARGB black{ 0, 0, 0, 255 };

        const HRESULT hr = engine->TransferVideoFrame(m_bitmap, nullptr, &dest, &black);
        if (SUCCEEDED(hr))
        {
            m_has_frame = true;
            BlitToWindow();
        }
    }

    // Blits the current bitmap contents to the host window (called from WM_PAINT too).
    void PaintToDC(HDC dc)
    {
        if (!dc || !m_bitmap || m_width <= 0 || m_height <= 0)
        {
            return;
        }

        WICRect rect{ 0, 0, m_width, m_height };
        CComPtr<IWICBitmapLock> lock;
        if (FAILED(m_bitmap->Lock(&rect, WICBitmapLockRead, &lock)) || !lock)
        {
            return;
        }

        UINT data_size = 0;
        BYTE* data = nullptr;
        if (FAILED(lock->GetDataPointer(&data_size, &data)) || !data)
        {
            return;
        }

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = m_width;
        bmi.bmiHeader.biHeight = -m_height; // top-down
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        SetDIBitsToDevice(dc, 0, 0, m_width, m_height,
                          0, 0, 0, m_height,
                          data, &bmi, DIB_RGB_COLORS);
    }

    bool HasFrame() const { return m_has_frame; }
    bool IsValid() const { return m_bitmap != nullptr; }

    void Shutdown()
    {
        m_bitmap.Release();
        m_wic.Release();
        m_width = 0;
        m_height = 0;
        m_has_frame = false;
        m_host = nullptr;
    }

private:
    void BlitToWindow()
    {
        if (!m_host)
        {
            return;
        }

        HDC dc = GetDC(m_host);
        if (dc)
        {
            PaintToDC(dc);
            ReleaseDC(m_host, dc);
        }
    }

    HWND m_host = nullptr;
    CComPtr<IWICImagingFactory> m_wic;
    CComPtr<IWICBitmap> m_bitmap;
    int m_width = 0;
    int m_height = 0;
    bool m_has_frame = false;
};

// Child window the media engine renders the video into. A periodic timer pulls
// frames from the engine in frame-server mode.
class MediaHostWindow : public CWindowImpl<MediaHostWindow>
{
public:
    DECLARE_WND_CLASS_EX(L"Peek.MediaHost", CS_HREDRAW | CS_VREDRAW, BLACK_BRUSH)

    void SetOwner(MediaPreviewer* owner) { m_owner = owner; }

    BEGIN_MSG_MAP(MediaHostWindow)
        MSG_WM_CREATE(OnCreate)
        MSG_WM_DESTROY(OnDestroy)
        MSG_WM_TIMER(OnTimer)
        MSG_WM_ERASEBKGND(OnEraseBackground)
        MSG_WM_PAINT(OnPaint)
        MSG_WM_LBUTTONDOWN(OnLButtonDown)
        MSG_WM_MOUSEMOVE(OnMouseMove)
        MSG_WM_MOUSELEAVE(OnMouseLeave)
    END_MSG_MAP()

private:
    static constexpr UINT_PTR kRenderTimerId = 1;
    static constexpr UINT kRenderIntervalMs = 16; // ~60 fps

    int OnCreate(LPCREATESTRUCT)
    {
        SetTimer(kRenderTimerId, kRenderIntervalMs);
        return 0;
    }

    void OnDestroy()
    {
        KillTimer(kRenderTimerId);
    }

    void OnTimer(UINT_PTR id)
    {
        if (id == kRenderTimerId && m_owner)
        {
            m_owner->OnRenderTimer();
        }
    }

    BOOL OnEraseBackground(HDC)
    {
        // Prevent flickering: the render timer / WM_PAINT paints every pixel.
        return TRUE;
    }

    void OnPaint(HDC)
    {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(&ps);
        if (m_owner)
        {
            m_owner->PaintSurfaceToDC(dc);
        }
        EndPaint(&ps);
    }

    void OnLButtonDown(UINT, CPoint)
    {
        if (m_owner)
        {
            m_owner->OnSurfaceClick();
        }
    }

    void OnMouseMove(UINT, CPoint)
    {
        if (!m_mouse_tracked)
        {
            TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE, m_hWnd, 0 };
            TrackMouseEvent(&track);
            m_mouse_tracked = true;
        }

        if (m_owner)
        {
            m_owner->OnPointerHover(true);
        }
    }

    void OnMouseLeave()
    {
        m_mouse_tracked = false;

        if (m_owner)
        {
            m_owner->OnPointerHover(false);
        }
    }

    MediaPreviewer* m_owner = nullptr;
    bool m_mouse_tracked = false;
};

// Receives the media engine events on the thread that created the engine. The engine
// can fire callbacks on its own thread while the UI thread tears the previewer down,
// so the callback only posts a message to a message-only window owned by this object.
// The previewer is touched exclusively from that window's handler, on the UI thread.
class MediaPreviewer::EngineNotify : public IMFMediaEngineNotify,
                                     public CWindowImpl<EngineNotify>
{
public:
    DECLARE_WND_CLASS(L"Peek.MediaEngineNotify")

    explicit EngineNotify(MediaPreviewer* owner) :
        m_owner(owner)
    {
        Create(HWND_MESSAGE, nullptr, nullptr, 0);
    }

    ~EngineNotify()
    {
        if (m_hWnd)
        {
            DestroyWindow();
        }
    }

    // Called on the UI thread before the previewer goes away. A queued message may
    // outlive the window when the engine still holds a reference to this object.
    void DetachOwner() { m_owner = nullptr; }

    BEGIN_MSG_MAP(EngineNotify)
        MESSAGE_HANDLER(MediaPreviewer::EngineEventMessage(), OnEngineEventMessage)
    END_MSG_MAP()

    LRESULT OnEngineEventMessage(UINT, WPARAM wParam, LPARAM lParam, BOOL&)
    {
        if (m_owner)
        {
            m_owner->OnEngineEvent(static_cast<DWORD>(wParam), static_cast<DWORD_PTR>(lParam));
        }

        return 0;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override
    {
        if (!object)
        {
            return E_POINTER;
        }

        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFMediaEngineNotify))
        {
            *object = static_cast<IMFMediaEngineNotify*>(this);
            AddRef();
            return S_OK;
        }

        *object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override
    {
        return ++m_references;
    }

    ULONG STDMETHODCALLTYPE Release() override
    {
        const LONG count = --m_references;
        if (count == 0)
        {
            delete this;
        }

        return static_cast<ULONG>(count);
    }

    HRESULT STDMETHODCALLTYPE EventNotify(DWORD event, DWORD_PTR param1, DWORD param2) override
    {
        static_cast<void>(param2);

        // Shutdown() has returned but a callback may still be in flight. Only the
        // message-only window is touched here; it is destroyed together with this
        // object once the engine has released its last reference.
        if (m_hWnd)
        {
            ::PostMessageW(m_hWnd, MediaPreviewer::EngineEventMessage(),
                           static_cast<WPARAM>(event), static_cast<LPARAM>(param1));
        }

        return S_OK;
    }

private:
    std::atomic<LONG> m_references{ 1 };
    MediaPreviewer* m_owner = nullptr;
};

MediaPreviewer::MediaPreviewer() = default;

MediaPreviewer::~MediaPreviewer()
{
    DestroyHost();

    if (m_icon)
    {
        DestroyIcon(m_icon);
        m_icon = nullptr;
    }

    if (m_mf_started)
    {
        ReleaseMediaFoundation();
        m_mf_started = false;
    }
}

bool MediaPreviewer::IsSupported(const FileItem& item)
{
    if (item.is_folder)
    {
        return false;
    }

    const auto extension = item.path.extension().wstring();
    for (const auto* candidate : kMediaExtensions)
    {
        if (_wcsicmp(extension.c_str(), candidate) == 0)
        {
            return true;
        }
    }

    return false;
}

bool MediaPreviewer::Load(const FileItem& item)
{
    m_path = item.path;
    m_name = item.name;
    // Audio only files can be identified from the extension. For everything else the
    // engine reports the real size as soon as it has read the stream metadata.
    m_audio_only = IsLikelyAudio(item.path);
    m_failed = false;
    m_first_frame = false;
    if (m_icon)
    {
        DestroyIcon(m_icon);
        m_icon = nullptr;
    }

    PEEK_TRACE("Load media %ls autoplay=%d", m_path.c_str(), m_auto_play ? 1 : 0);

    if (!AcquireMediaFoundation())
    {
        return false;
    }

    m_mf_started = true;

    // The media engine streams the file. Nothing is opened here, so a large video starts
    // playing immediately instead of waiting for a property store or a second media source.
    m_size = m_audio_only ? kAudioSize : kDefaultVideoSize;
    return true;
}

SIZE MediaPreviewer::PreferredSize() const
{
    return m_size;
}

HWND MediaPreviewer::CreateHost(HWND parent, const RECT& bounds)
{
    m_parent = parent;

    if (m_host)
    {
        return m_host;
    }

    if (m_audio_only)
    {
        // Audio only files are shown as a card; the engine just renders the sound.
        StartEngine();
    }
    else
    {
        // The render window is created with the size of the video, so that it usually does
        // not have to be resized at all.
        RECT host_rect{ 0, 0, m_size.cx, m_size.cy };
        if (host_rect.right <= 0 || host_rect.bottom <= 0)
        {
            host_rect = bounds;
        }

        m_host_window = std::make_unique<MediaHostWindow>();
        m_host_window->SetOwner(this);

        if (!m_host_window->Create(parent, host_rect, nullptr, WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS))
        {
            m_host_window.reset();
            return nullptr;
        }

        m_host = m_host_window->m_hWnd;

        // Create the WIC bitmap surface that TransferVideoFrame writes to.
        m_surface = std::make_unique<VideoFrameSurface>();
        const int w = host_rect.right - host_rect.left;
        const int h = host_rect.bottom - host_rect.top;
        if (!m_surface->Initialize(m_host) || !m_surface->Resize(w > 0 ? w : 1, h > 0 ? h : 1))
        {
            m_surface.reset();
        }

        // Frame-server mode: no playback HWND / visual. The engine writes frames to
        // the WIC bitmap through TransferVideoFrame, called by the render timer.
        if (!StartEngine())
        {
            if (m_host_window->IsWindow())
            {
                m_host_window->DestroyWindow();
            }

            m_host_window.reset();
            m_surface.reset();
            m_host = nullptr;
            return nullptr;
        }

        // The video surface is shown immediately. The engine streams the file and paints
        // black until its first decoded frame is ready, so there is no information page
        // in between.
        ::ShowWindow(m_host, SW_SHOWNA);
    }

    // The control bar floats above the preview surface.
    CreateControlBar(parent);

    // Apply the size that is known now so the floating controls are centred from the start.
    ResizeHost(bounds);

    return m_host;
}

void MediaPreviewer::CreateControlBar(HWND parent)
{
    const HWND owner = GetAncestor(parent, GA_ROOT);

    m_control_bar = std::make_unique<MediaControlBar>();
    // The controls sit on the picture of the video, not on the whole area.
    const HWND anchor = m_host ? m_host : parent;
    if (!m_control_bar->Create(owner, anchor, this))
    {
        m_control_bar.reset();
        return;
    }

    m_control_bar->Layout();
    m_control_bar->Hide();
}

void MediaPreviewer::UpdateVideoSizeFromEngine()
{
    if (m_audio_only || !m_engine)
    {
        return;
    }

    DWORD video_width = 0;
    DWORD video_height = 0;
    const HRESULT hr = m_engine->GetNativeVideoSize(&video_width, &video_height);
    PEEK_TRACE("GetNativeVideoSize hr=0x%08X %lux%lu", static_cast<unsigned>(hr), video_width, video_height);
    if (FAILED(hr) || video_width == 0 || video_height == 0)
    {
        return;
    }

    const SIZE size{ static_cast<LONG>(video_width), static_cast<LONG>(video_height) };
    if (size.cx == m_size.cx && size.cy == m_size.cy)
    {
        return;
    }

    m_size = size;

    // Rescale the surface with the bounds it already has; the top level window resizes
    // itself afterwards once the content size has changed.
    if (m_host && m_bounds.right > m_bounds.left && m_bounds.bottom > m_bounds.top)
    {
        ResizeHost(m_bounds);
    }

    if (m_parent)
    {
        ::PostMessageW(m_parent, PreviewHost::SizeChangedMessage(), 0, 0);
    }
}

void MediaPreviewer::ResizeHost(const RECT& bounds)
{
    if (!m_host)
    {
        return;
    }

    m_bounds = bounds;

    const int width = bounds.right - bounds.left;
    const int height = bounds.bottom - bounds.top;

    SetWindowPos(m_host, nullptr, bounds.left, bounds.top, width, height,
                 SWP_NOZORDER | SWP_NOACTIVATE);

    // Resize the WIC bitmap so TransferVideoFrame writes at the new resolution.
    if (m_surface && width > 0 && height > 0)
    {
        m_surface->Resize(width, height);
    }

    if (m_control_bar)
    {
        // The controls are anchored to the surface, so they follow the window.
        m_control_bar->Layout();
    }
}

void MediaPreviewer::PaintPlaceholder(HDC dc, const RECT& client)
{
    // Until the engine has rendered, the icon and the name of the file are shown,
    // so that the window does not stay empty.
    FillRect(dc, &client, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));

    const int dpi = static_cast<int>(m_dpi == 0 ? 96 : m_dpi);
    const int icon_size = MulDiv(64, dpi, 96);
    const int padding = MulDiv(32, dpi, 96);

    int icon_left = client.left + (client.right - client.left - icon_size) / 2;
    int icon_top = client.top + (client.bottom - client.top - icon_size) / 2 - MulDiv(20, dpi, 96);

    if (m_icon)
    {
        DrawIconEx(dc, icon_left, icon_top, m_icon, icon_size, icon_size, 0, nullptr, DI_NORMAL);
    }

    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(200, 200, 200));

    const HFONT font = CreateFontW(-MulDiv(15, dpi, 96),
                                    0,
                                    0,
                                    0,
                                    FW_NORMAL,
                                    FALSE,
                                    FALSE,
                                    FALSE,
                                    DEFAULT_CHARSET,
                                    OUT_DEFAULT_PRECIS,
                                    CLIP_DEFAULT_PRECIS,
                                    CLEARTYPE_QUALITY,
                                    DEFAULT_PITCH | FF_DONTCARE,
                                    L"Segoe UI");
    const HGDIOBJ old_font = SelectObject(dc, font);

    RECT name{ client.left + padding,
               icon_top + icon_size + MulDiv(12, dpi, 96),
               client.right - padding,
               icon_top + icon_size + MulDiv(40, dpi, 96) };
    DrawTextW(dc, m_name.c_str(), -1, &name, DT_CENTER | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

    SelectObject(dc, old_font);
    DeleteObject(font);
}

void MediaPreviewer::DestroyHost()
{
    // Destroy the host window first so the render timer stops before the engine goes away.
    if (m_host_window)
    {
        if (m_host_window->IsWindow())
        {
            m_host_window->DestroyWindow();
        }

        m_host_window.reset();
    }
    m_host = nullptr;

    StopEngine();

    if (m_surface)
    {
        m_surface->Shutdown();
        m_surface.reset();
    }

    if (m_control_bar)
    {
        if (m_control_bar->IsWindow())
        {
            m_control_bar->DestroyWindow();
        }

        m_control_bar.reset();
    }

    m_parent = nullptr;
}

void MediaPreviewer::SetFocusToPreview()
{
    if (m_host)
    {
        SetFocus(m_host);
    }
}

void MediaPreviewer::OnSurfaceClick()
{
    if (!m_engine)
    {
        return;
    }

    if (m_playing)
    {
        Pause();
    }
    else
    {
        Play();
    }
}

void MediaPreviewer::OnPointerHover(bool hovered)
{
    if (!m_control_bar)
    {
        return;
    }

    if (hovered)
    {
        m_control_bar->Show();
    }
    else
    {
        m_control_bar->ScheduleHide();
    }
}

void MediaPreviewer::OnTogglePlayPause()
{
    OnSurfaceClick();
}

void MediaPreviewer::OnSeek(double seconds)
{
    if (!m_engine)
    {
        return;
    }

    const double duration = m_engine->GetDuration();
    if (duration > 0)
    {
        seconds = std::clamp(seconds, 0.0, duration);
    }
    else if (seconds < 0)
    {
        return;
    }

    const HRESULT hr = m_engine->SetCurrentTime(seconds);
    PEEK_TRACE("MediaEngine SetCurrentTime(%f) hr=0x%08X", seconds, static_cast<unsigned>(hr));
}

void MediaPreviewer::OnSetPlaybackRate(double rate)
{
    if (!m_engine)
    {
        return;
    }

    const HRESULT hr = m_engine->SetPlaybackRate(rate);
    PEEK_TRACE("MediaEngine SetPlaybackRate(%f) hr=0x%08X", rate, static_cast<unsigned>(hr));
    if (SUCCEEDED(hr))
    {
        m_rate = rate;
    }
}

double MediaPreviewer::CurrentTime() const
{
    if (!m_engine)
    {
        return 0.0;
    }

    const double time = m_engine->GetCurrentTime();
    return time > 0 ? time : 0.0;
}

double MediaPreviewer::Duration() const
{
    if (!m_engine)
    {
        return 0.0;
    }

    const double duration = m_engine->GetDuration();
    return duration > 0 ? duration : 0.0;
}

bool MediaPreviewer::IsPlaying() const
{
    return m_playing.load(std::memory_order_relaxed);
}

double MediaPreviewer::PlaybackRate() const
{
    return m_rate;
}

bool MediaPreviewer::StartEngine()
{
    StopEngine();

    HRESULT hr = CoCreateInstance(CLSID_MFMediaEngineClassFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_factory));
    PEEK_TRACE("CoCreateInstance(MediaEngineClassFactory) hr=0x%08X", static_cast<unsigned>(hr));
    if (FAILED(hr) || !m_factory)
    {
        return false;
    }

    if (!m_notify)
    {
        auto notify = std::make_unique<EngineNotify>(this);
        if (!notify->IsWindow())
        {
            return false;
        }
        m_notify.Attach(notify.release());
    }

    // Frame-server mode: no MF_MEDIA_ENGINE_PLAYBACK_HWND and no MF_MEDIA_ENGINE_PLAYBACK_VISUAL.
    // The application pulls frames with OnVideoStreamTick + TransferVideoFrame.
    CComPtr<IMFAttributes> attributes;
    if (FAILED(MFCreateAttributes(&attributes, 3)) || !attributes)
    {
        return false;
    }

    HRESULT attribute_result = attributes->SetUnknown(MF_MEDIA_ENGINE_CALLBACK, m_notify.p);
    PEEK_TRACE("SetUnknown(callback) hr=0x%08X", static_cast<unsigned>(attribute_result));

    attribute_result = attributes->SetUINT32(MF_MEDIA_ENGINE_VIDEO_OUTPUT_FORMAT, kTransferPixelFormat);
    PEEK_TRACE("SetUINT32(video output format) hr=0x%08X", static_cast<unsigned>(attribute_result));

    hr = m_factory->CreateInstance(0, attributes.p, &m_engine);
    PEEK_TRACE("MediaEngine CreateInstance(frame-server) hr=0x%08X engine=%p",
               static_cast<unsigned>(hr), static_cast<void*>(m_engine.p));
    if (FAILED(hr) || !m_engine)
    {
        return false;
    }

    BSTR source = SysAllocString(m_path.c_str());
    if (!source)
    {
        return false;
    }

    hr = m_engine->SetSource(source);
    SysFreeString(source);
    PEEK_TRACE("MediaEngine SetSource hr=0x%08X", static_cast<unsigned>(hr));
    if (FAILED(hr))
    {
        return false;
    }

    hr = m_engine->Load();
    PEEK_TRACE("MediaEngine Load hr=0x%08X", static_cast<unsigned>(hr));
    if (FAILED(hr))
    {
        return false;
    }

    // Start and immediately pause when auto playback is off: the engine then shows the first
    // frame while staying paused.
    hr = m_engine->Play();
    PEEK_TRACE("MediaEngine Play hr=0x%08X", static_cast<unsigned>(hr));
    if (FAILED(hr))
    {
        m_failed = true;
        return false;
    }

    if (!m_auto_play)
    {
        Pause();
    }
    else
    {
        m_playing.store(true, std::memory_order_relaxed);
    }

    // The dimensions are known as soon as the engine has read the stream metadata. The
    // window is resized when that happens instead of before playback starts.
    UpdateVideoSizeFromEngine();

    return true;
}

void MediaPreviewer::StopEngine()
{
    if (m_engine)
    {
        m_engine->Shutdown();
        m_engine.Release();
    }

    m_factory.Release();
    if (auto* notify = dynamic_cast<EngineNotify*>(m_notify.p))
    {
        notify->DetachOwner();
    }

    m_notify.Release();
    m_playing.store(false, std::memory_order_relaxed);
}

void MediaPreviewer::Play()
{
    if (!m_engine)
    {
        return;
    }

    const HRESULT hr = m_engine->Play();
    PEEK_TRACE("MediaEngine Play hr=0x%08X", static_cast<unsigned>(hr));
    m_playing.store(SUCCEEDED(hr), std::memory_order_relaxed);
}

void MediaPreviewer::Pause()
{
    if (!m_engine)
    {
        return;
    }

    const HRESULT hr = m_engine->Pause();
    PEEK_TRACE("MediaEngine Pause hr=0x%08X", static_cast<unsigned>(hr));
    m_playing.store(false, std::memory_order_relaxed);
}

void MediaPreviewer::OnEngineEvent(DWORD event, DWORD_PTR param1)
{
    switch (event)
    {
    case MF_MEDIA_ENGINE_EVENT_ERROR:
        PEEK_TRACE("media engine error param1=0x%llX", static_cast<unsigned long long>(param1));
        m_failed = true;
        break;

    case MF_MEDIA_ENGINE_EVENT_LOADEDMETADATA:
    case MF_MEDIA_ENGINE_EVENT_LOADEDDATA:
    case MF_MEDIA_ENGINE_EVENT_CANPLAY:
        UpdateVideoSizeFromEngine();
        break;

    case MF_MEDIA_ENGINE_EVENT_FIRSTFRAMEREADY:
        PEEK_TRACE("media engine first frame ready");
        m_first_frame = true;
        break;

    case MF_MEDIA_ENGINE_EVENT_ENDED:
        // Loop the preview so it keeps playing while the user browses the folder.
        if (m_engine)
        {
            m_engine->SetCurrentTime(0.0);
            if (m_auto_play)
            {
                m_engine->Play();
            }
        }
        break;

    default:
        break;
    }
}

void MediaPreviewer::OnRenderTimer()
{
    if (m_audio_only || !m_engine || !m_surface)
    {
        return;
    }

    m_surface->Render(m_engine, m_size);

    if (!m_first_frame.load(std::memory_order_relaxed) && m_surface->HasFrame())
    {
        m_first_frame = true;
    }
}

void MediaPreviewer::PaintSurfaceToDC(HDC dc)
{
    if (m_surface)
    {
        m_surface->PaintToDC(dc);
    }
}

void MediaPreviewer::Paint(HDC dc, const RECT& client)
{
    if (m_audio_only)
    {
        PaintAudioCard(dc, client);
        return;
    }

    // Until the engine has rendered, the icon and the name of the file are shown.
    if (!m_first_frame.load(std::memory_order_relaxed))
    {
        PaintPlaceholder(dc, client);
    }
}

void MediaPreviewer::PaintAudioCard(HDC dc, const RECT& client)
{
    FillRect(dc, &client, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));

    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    if (width <= 0 || height <= 0)
    {
        return;
    }

    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(96, 96, 96));

    // Use the DPI reported by the host, not the one of the memory DC, which is the
    // system DPI and would be wrong on a secondary monitor with another scale.
    const int dpi = static_cast<int>(m_dpi == 0 ? 96 : m_dpi);

    HFONT glyph_font = CreateFontW(-MulDiv(64, dpi, 96),
                                   0,
                                   0,
                                   0,
                                   FW_NORMAL,
                                   FALSE,
                                   FALSE,
                                   FALSE,
                                   DEFAULT_CHARSET,
                                   OUT_DEFAULT_PRECIS,
                                   CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY,
                                   DEFAULT_PITCH | FF_DONTCARE,
                                   L"Segoe MDL2 Assets");
    if (glyph_font)
    {
        HGDIOBJ previous = SelectObject(dc, glyph_font);
        RECT glyph_rect{ client.left, client.top + height / 4, client.right, client.top + height / 4 + MulDiv(80, dpi, 96) };
        DrawTextW(dc, L"\xE8D6", 1, &glyph_rect, DT_CENTER | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, previous);
        DeleteObject(glyph_font);
    }

    HFONT text_font = CreateFontW(-MulDiv(14, dpi, 96),
                                  0,
                                  0,
                                  0,
                                  FW_SEMIBOLD,
                                  FALSE,
                                  FALSE,
                                  FALSE,
                                  DEFAULT_CHARSET,
                                  OUT_DEFAULT_PRECIS,
                                  CLIP_DEFAULT_PRECIS,
                                  CLEARTYPE_QUALITY,
                                  DEFAULT_PITCH | FF_DONTCARE,
                                  L"Segoe UI");
    if (text_font)
    {
        HGDIOBJ previous = SelectObject(dc, text_font);
        SetTextColor(dc, RGB(32, 32, 32));
        RECT name_rect{ client.left + 24, client.bottom - 64, client.right - 24, client.bottom - 32 };
        DrawTextW(dc, m_name.c_str(), -1, &name_rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(dc, previous);
        DeleteObject(text_font);
    }
}
