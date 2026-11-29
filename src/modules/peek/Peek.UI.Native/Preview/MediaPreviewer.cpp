#include "pch.h"
#include "MediaPreviewer.h"
#include "MediaEngineApi.h"

#include "Trace.h"

#include <d3d11.h>
#include <dcomp.h>
#include <dxgi.h>
#include <mfapi.h>
#include <mfidl.h>
#include <propkey.h>

#include <atomic>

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

    // Reads the first frame of the video into a bitmap. The engine needs a moment before
    // it renders, and the preview shows the picture of the video in the meantime.
    // Reads the native frame size of the first video stream so the preview window can be sized
    // before the engine is started.
    HRESULT InspectVideoSize(const std::filesystem::path& path, SIZE& video_size, bool& has_video)
    {
        video_size = kDefaultVideoSize;
        has_video = false;

        CComPtr<IMFSourceResolver> resolver;
        HRESULT hr = MFCreateSourceResolver(&resolver);
        if (FAILED(hr))
        {
            return hr;
        }

        MF_OBJECT_TYPE object_type = MF_OBJECT_INVALID;
        CComPtr<IUnknown> unknown;
        hr = resolver->CreateObjectFromURL(path.c_str(), MF_RESOLUTION_MEDIASOURCE, nullptr, &object_type, &unknown);
        if (FAILED(hr))
        {
            return hr;
        }

        CComQIPtr<IMFMediaSource> source(unknown);
        if (!source)
        {
            return E_NOINTERFACE;
        }

        CComPtr<IMFPresentationDescriptor> descriptor;
        if (FAILED(source->CreatePresentationDescriptor(&descriptor)))
        {
            return E_FAIL;
        }

        DWORD count = 0;
        descriptor->GetStreamDescriptorCount(&count);
        for (DWORD index = 0; index < count; ++index)
        {
            BOOL selected = FALSE;
            CComPtr<IMFStreamDescriptor> stream;
            if (FAILED(descriptor->GetStreamDescriptorByIndex(index, &selected, &stream)) || !stream)
            {
                continue;
            }

            CComPtr<IMFMediaTypeHandler> handler;
            if (FAILED(stream->GetMediaTypeHandler(&handler)) || !handler)
            {
                continue;
            }

            GUID major{};
            if (FAILED(handler->GetMajorType(&major)) || major != MFMediaType_Video)
            {
                continue;
            }

            has_video = true;

            CComPtr<IMFMediaType> type;
            if (SUCCEEDED(handler->GetCurrentMediaType(&type)) && type)
            {
                UINT32 width = 0;
                UINT32 height = 0;
                if (SUCCEEDED(MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &width, &height)) &&
                    width > 0 && height > 0)
                {
                    video_size.cx = static_cast<LONG>(width);
                    video_size.cy = static_cast<LONG>(height);
                }
            }

            break;
        }

        return S_OK;
    }

    // Reads the frame size from the Shell property store. This avoids opening the file a
    // second time just to size the window before the media engine starts.
    HRESULT ReadShellVideoSize(const std::filesystem::path& path, SIZE& video_size, bool& has_video)
    {
        video_size = kDefaultVideoSize;
        has_video = false;

        CComPtr<IPropertyStore> store;
        HRESULT hr = SHGetPropertyStoreFromParsingName(path.c_str(), nullptr, GPS_DEFAULT,
                                                       IID_PPV_ARGS(&store));
        if (FAILED(hr) || !store)
        {
            return hr;
        }

        LONG width = 0;
        LONG height = 0;
        PROPVARIANT value{};
        if (SUCCEEDED(store->GetValue(PKEY_Video_FrameWidth, &value)))
        {
            if (value.vt == VT_UI4 && value.uintVal > 0 && value.uintVal <= static_cast<ULONG>(LONG_MAX))
            {
                width = static_cast<LONG>(value.uintVal);
            }
            else if (value.vt == VT_I4 && value.lVal > 0)
            {
                width = value.lVal;
            }
            PropVariantClear(&value);
        }

        if (SUCCEEDED(store->GetValue(PKEY_Video_FrameHeight, &value)))
        {
            if (value.vt == VT_UI4 && value.uintVal > 0 && value.uintVal <= static_cast<ULONG>(LONG_MAX))
            {
                height = static_cast<LONG>(value.uintVal);
            }
            else if (value.vt == VT_I4 && value.lVal > 0)
            {
                height = value.lVal;
            }
            PropVariantClear(&value);
        }

        if (width <= 0 || height <= 0)
        {
            return E_FAIL;
        }

        video_size = { width, height };
        has_video = true;
        return S_OK;
    }
}

// Direct composition layer that lets the media engine render into a visual instead of a
// fixed-size legacy video window. The visual can be scaled uniformly to any client area,
// which is what makes resizing and maximizing keep the picture's proportions.
class VideoComposition
{
public:
    bool IsValid() const { return m_video != nullptr; }

    bool Initialize(HWND host)
    {
        if (!host)
        {
            return false;
        }

        constexpr D3D_FEATURE_LEVEL levels[] = {
            D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
            D3D_FEATURE_LEVEL_10_0, D3D_FEATURE_LEVEL_9_3,  D3D_FEATURE_LEVEL_9_1,
        };

        CComPtr<ID3D11Device> device;
        HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                       D3D11_CREATE_DEVICE_BGRA_SUPPORT |
                                       D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS,
                                       levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
                                       &device, nullptr, nullptr);
        if (FAILED(hr) || !device)
        {
            PEEK_TRACE("DComp: D3D11CreateDevice failed hr=0x%08X", static_cast<unsigned>(hr));
            return false;
        }

        CComPtr<IDXGIDevice> dxgi_device;
        if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi_device))))
        {
            return false;
        }

        CComPtr<IDCompositionDevice2> device2;
        hr = DCompositionCreateDevice2(dxgi_device.p, IID_PPV_ARGS(&device2));
        if (FAILED(hr) || !device2)
        {
            PEEK_TRACE("DComp: DCompositionCreateDevice2 failed hr=0x%08X", static_cast<unsigned>(hr));
            return false;
        }

        CComPtr<IDCompositionDesktopDevice> desktop;
        if (FAILED(device2->QueryInterface(IID_PPV_ARGS(&desktop))))
        {
            return false;
        }

        CComPtr<IDCompositionTarget> target;
        if (FAILED(desktop->CreateTargetForHwnd(host, TRUE, &target)))
        {
            return false;
        }

        CComPtr<IDCompositionDevice> composition;
        if (FAILED(device2->QueryInterface(IID_PPV_ARGS(&composition))))
        {
            return false;
        }

        CComPtr<IDCompositionVisual> root;
        CComPtr<IDCompositionVisual> scale;
        CComPtr<IDCompositionVisual> video;
        CComPtr<IDCompositionScaleTransform> transform;
        if (FAILED(composition->CreateVisual(&root)) ||
            FAILED(composition->CreateVisual(&scale)) ||
            FAILED(composition->CreateVisual(&video)) ||
            FAILED(composition->CreateScaleTransform(&transform)) ||
            FAILED(target->SetRoot(root)) ||
            FAILED(root->AddVisual(scale, TRUE, nullptr)) ||
            FAILED(scale->AddVisual(video, TRUE, nullptr)) ||
            FAILED(scale->SetTransform(transform)) ||
            FAILED(composition->Commit()))
        {
            return false;
        }

        m_device.Attach(device.Detach());
        m_device2.Attach(device2.Detach());
        m_composition.Attach(composition.Detach());
        m_target.Attach(target.Detach());
        m_root.Attach(root.Detach());
        m_scale.Attach(scale.Detach());
        m_video.Attach(video.Detach());
        m_transform.Attach(transform.Detach());
        PEEK_TRACE("DComp: visual ready");
        return true;
    }

    IUnknown* Visual() const { return m_video.p; }

    // The media engine owns the video visual and may reset its properties on every
    // frame. Scaling its parent visual instead survives those updates.
    void SetRect(const SIZE& video, const RECT& bounds)
    {
        if (!IsValid() || !m_transform)
        {
            return;
        }

        const int width = bounds.right - bounds.left;
        const int height = bounds.bottom - bounds.top;
        if (video.cx <= 0 || video.cy <= 0 || width <= 0 || height <= 0)
        {
            return;
        }

        const double scale = std::min(static_cast<double>(width) / video.cx,
                                      static_cast<double>(height) / video.cy);
        const float uniform = static_cast<float>(scale);
        const float offset_x = static_cast<float>((width - static_cast<int>(std::lround(video.cx * scale))) / 2);
        const float offset_y = static_cast<float>((height - static_cast<int>(std::lround(video.cy * scale))) / 2);

        m_transform->SetScaleX(uniform);
        m_transform->SetScaleY(uniform);
        m_scale->SetOffsetX(offset_x);
        m_scale->SetOffsetY(offset_y);
        m_composition->Commit();
        PEEK_TRACE("DComp: scale %.4f offset %.1f,%.1f", uniform, offset_x, offset_y);
    }

    void Shutdown()
    {
        m_transform.Release();
        m_video.Release();
        m_scale.Release();
        m_root.Release();
        m_target.Release();
        m_composition.Release();
        m_device2.Release();
        m_device.Release();
    }

private:
    CComPtr<ID3D11Device> m_device;
    CComPtr<IDCompositionDevice2> m_device2;
    CComPtr<IDCompositionDevice> m_composition;
    CComPtr<IDCompositionTarget> m_target;
    CComPtr<IDCompositionVisual> m_root;
    CComPtr<IDCompositionVisual> m_scale;
    CComPtr<IDCompositionVisual> m_video;
    CComPtr<IDCompositionScaleTransform> m_transform;
};

// Child window the media engine renders the video into.
class MediaHostWindow : public CWindowImpl<MediaHostWindow>
{
public:
    DECLARE_WND_CLASS_EX(L"Peek.MediaHost", CS_HREDRAW | CS_VREDRAW, BLACK_BRUSH)

    void SetOwner(MediaPreviewer* owner) { m_owner = owner; }

    BEGIN_MSG_MAP(MediaHostWindow)
        MSG_WM_ERASEBKGND(OnEraseBackground)
        MSG_WM_LBUTTONDOWN(OnLButtonDown)
        MSG_WM_MOUSEMOVE(OnMouseMove)
        MSG_WM_MOUSELEAVE(OnMouseLeave)
        MESSAGE_HANDLER(MediaPreviewer::FirstFrameMessage(), OnFirstFrame)
    END_MSG_MAP()

private:
    BOOL OnEraseBackground(HDC dc)
    {
        RECT client{};
        GetClientRect(&client);
        FillRect(dc, &client, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        return TRUE;
    }

    // Clicking the picture toggles the playback.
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

    // The engine rendered its first frame, so the window can be resized now.
    LRESULT OnFirstFrame(UINT, WPARAM, LPARAM, BOOL&)
    {
        if (m_owner)
        {
            m_owner->OnFirstFrameReady();
        }

        return 0;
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
    m_audio_only = false;
    m_failed = false;
    m_first_frame = false;
    m_using_composition = false;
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

    SIZE video_size{};
    bool has_video = false;
    HRESULT size_result = ReadShellVideoSize(m_path, video_size, has_video);
    if (FAILED(size_result) || !has_video)
    {
        // Some containers do not expose frame dimensions to the Shell. Opening the source
        // once here is the fallback; the common case avoids that extra open.
        PEEK_TRACE("Load: shell size unavailable, opening media source");
        size_result = InspectVideoSize(m_path, video_size, has_video);
    }
    if (FAILED(size_result))
    {
        PEEK_TRACE("Load: cannot inspect %ls", m_path.c_str());
        return false;
    }

    m_audio_only = !has_video;
    m_size = has_video ? video_size : kAudioSize;

    // The icon of the file is shown until the engine has rendered its first frame,
    // which takes a moment.
    SHFILEINFOW info{};
    if (SHGetFileInfoW(m_path.c_str(), FILE_ATTRIBUTE_NORMAL, &info, sizeof(info), SHGFI_ICON | SHGFI_LARGEICON))
    {
        m_icon = info.hIcon;
    }

    PEEK_TRACE("Load: has_video=%d size=%ldx%ld", has_video ? 1 : 0, m_size.cx, m_size.cy);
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
        StartEngine(nullptr, nullptr);
    }
    else
    {
        // The media engine renders the video into this child window. The window object has to stay
        // alive as long as the window exists, otherwise the ATL window wrapper destroys it.
        m_host_window = std::make_unique<MediaHostWindow>();
        m_host_window->SetOwner(this);

        // The render window is created with the size of the video, so that it usually does
        // not have to be resized at all.
        RECT host_rect{ 0, 0, m_size.cx, m_size.cy };
        if (host_rect.right <= 0 || host_rect.bottom <= 0)
        {
            host_rect = bounds;
        }

        // The window stays hidden until the engine has rendered, so that the picture
        // of the video is shown in the meantime.
        if (!m_host_window->Create(parent, host_rect, nullptr, WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS))
        {
            m_host_window.reset();
            return nullptr;
        }

        m_host = m_host_window->m_hWnd;

        // Render through a DirectComposition visual when possible. The legacy playback
        // window keeps the video at its native size and ignores later resizes.
        m_composition = std::make_unique<VideoComposition>();
        IUnknown* playback_visual = nullptr;
        if (m_composition->Initialize(m_host))
        {
            playback_visual = m_composition->Visual();
        }
        else
        {
            m_composition.reset();
        }

        if (!StartEngine(m_host, playback_visual))
        {
            if (m_host_window->IsWindow())
            {
                m_host_window->DestroyWindow();
            }

            m_host_window.reset();
            m_composition.reset();
            m_host = nullptr;
            return nullptr;
        }

        if (!m_using_composition)
        {
            m_composition.reset();
        }
    }

    // The control bar floats above the preview surface.
    CreateControlBar(parent);

    // Apply the size that is known now. DirectComposition can scale the video before the
    // first frame arrives, so the floating controls are centered from the start.
    ResizeHost(bounds);

    return m_host;
}

void MediaPreviewer::CreateControlBar(HWND parent)
{
    // The controls float above the picture. The media engine renders the video through
    // DirectComposition, so they cannot live inside the preview window.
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

bool MediaPreviewer::ApplyVideoRect(const RECT& client)
{
    if (m_audio_only || !m_engine || m_size.cx <= 0 || m_size.cy <= 0)
    {
        return false;
    }

    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    if (width <= 0 || height <= 0)
    {
        return false;
    }

    CComQIPtr<IMFMediaEngineEx> engine_ex(m_engine.p);
    if (!engine_ex)
    {
        PEEK_TRACE("MediaEngineEx unavailable; using the window fallback");
        return false;
    }

    const double scale = std::min(static_cast<double>(width) / m_size.cx,
                                  static_cast<double>(height) / m_size.cy);
    const int video_width = std::max(1, static_cast<int>(std::lround(m_size.cx * scale)));
    const int video_height = std::max(1, static_cast<int>(std::lround(m_size.cy * scale)));

    RECT destination{
        (width - video_width) / 2,
        (height - video_height) / 2,
        (width - video_width) / 2 + video_width,
        (height - video_height) / 2 + video_height,
    };
    const MFARGB black{ 0, 0, 0, 255 };

    const HRESULT hr = engine_ex->UpdateVideoStream(nullptr, &destination, &black);
    PEEK_TRACE("UpdateVideoStream(%ldx%ld in %ldx%ld) hr=0x%08X",
               static_cast<long>(video_width), static_cast<long>(video_height),
               static_cast<long>(width), static_cast<long>(height), static_cast<unsigned>(hr));
    return SUCCEEDED(hr);
}

void MediaPreviewer::ResizeHost(const RECT& bounds)
{
    if (!m_host)
    {
        return;
    }

    const bool composition_ready = m_using_composition && m_composition && m_composition->IsValid();
    if (!m_first_frame.load(std::memory_order_relaxed) && !composition_ready)
    {
        // The engine creates its surface when the legacy playback window appears. Resizing
        // that window while the surface is created can crash, so the bounds are applied as
        // soon as the first frame is rendered. The visual mode has no such restriction.
        m_pending_bounds = bounds;
        m_has_pending_bounds = true;
        return;
    }

    const int width = bounds.right - bounds.left;
    const int height = bounds.bottom - bounds.top;

    SetWindowPos(m_host, nullptr, bounds.left, bounds.top, width, height,
                 SWP_NOZORDER | SWP_NOACTIVATE);

    if (composition_ready)
    {
        // Scale the parent visual. The engine owns the child visual and can overwrite its
        // transform, but it never touches the parent we put between it and the root.
        m_composition->SetRect(m_size, { 0, 0, width, height });
    }
    else if (!ApplyVideoRect({ 0, 0, width, height }) && m_size.cx > 0 && m_size.cy > 0)
    {
        // Last resort for the legacy window: letterbox the window itself.
        const double scale = std::min(static_cast<double>(width) / m_size.cx,
                                      static_cast<double>(height) / m_size.cy);
        const int video_width = std::max(1, static_cast<int>(std::lround(m_size.cx * scale)));
        const int video_height = std::max(1, static_cast<int>(std::lround(m_size.cy * scale)));
        SetWindowPos(m_host, nullptr,
                     bounds.left + (width - video_width) / 2,
                     bounds.top + (height - video_height) / 2,
                     video_width, video_height,
                     SWP_NOZORDER | SWP_NOACTIVATE);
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

void MediaPreviewer::OnFirstFrameReady()
{
    if (m_host)
    {
        ::ShowWindow(m_host, SW_SHOWNA);
    }

    if (!m_has_pending_bounds)
    {
        return;
    }

    m_has_pending_bounds = false;
    const RECT bounds = m_pending_bounds;
    ResizeHost(bounds);
}

void MediaPreviewer::DestroyHost()
{
    StopEngine();

    if (m_composition)
    {
        m_composition->Shutdown();
        m_composition.reset();
    }

    if (m_control_bar)
    {
        if (m_control_bar->IsWindow())
        {
            m_control_bar->DestroyWindow();
        }

        m_control_bar.reset();
    }

    if (m_host_window)
    {
        if (m_host_window->IsWindow())
        {
            m_host_window->DestroyWindow();
        }

        m_host_window.reset();
    }

    m_host = nullptr;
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

bool MediaPreviewer::StartEngine(HWND video_window, IUnknown* playback_visual)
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
        // Keep ownership in a unique_ptr until the window is known to be alive; the
        // COM reference is only handed to CComPtr once construction has succeeded.
        auto notify = std::make_unique<EngineNotify>(this);
        if (!notify->IsWindow())
        {
            return false;
        }
        m_notify.Attach(notify.release());
    }

    m_using_composition = false;

    // The media engine creates its own Direct3D device. Handing it a device of our own makes
    // the hardware decoders for HEVC and AV1 crash while they render the first frame, so the
    // engine gets to manage the device on its own.
    auto build_attributes = [&](IUnknown* visual) -> CComPtr<IMFAttributes> {
        CComPtr<IMFAttributes> result;
        if (FAILED(MFCreateAttributes(&result, 2)) || !result)
        {
            return nullptr;
        }

        HRESULT attribute_result = result->SetUnknown(MF_MEDIA_ENGINE_CALLBACK, m_notify.p);
        PEEK_TRACE("SetUnknown(callback) hr=0x%08X", static_cast<unsigned>(attribute_result));

        if (visual)
        {
            attribute_result = result->SetUnknown(MF_MEDIA_ENGINE_PLAYBACK_VISUAL, visual);
            PEEK_TRACE("SetUnknown(playback visual) hr=0x%08X", static_cast<unsigned>(attribute_result));
        }
        else if (video_window)
        {
            attribute_result = result->SetUINT64(MF_MEDIA_ENGINE_PLAYBACK_HWND, reinterpret_cast<UINT64>(video_window));
            PEEK_TRACE("SetUINT64(playback hwnd) hr=0x%08X", static_cast<unsigned>(attribute_result));
        }

        return result;
    };

    CComPtr<IMFAttributes> attributes = build_attributes(playback_visual);
    if (!attributes)
    {
        return false;
    }

    bool visual_mode = false;
    hr = m_factory->CreateInstance(0, attributes.p, &m_engine);
    PEEK_TRACE("MediaEngine CreateInstance(visual=%d) hr=0x%08X engine=%p",
               playback_visual ? 1 : 0, static_cast<unsigned>(hr), static_cast<void*>(m_engine.p));
    if (SUCCEEDED(hr) && m_engine)
    {
        visual_mode = playback_visual != nullptr;
    }
    else if (playback_visual)
    {
        // Fall back to the legacy playback window on systems that reject the visual mode.
        m_engine.Release();
        attributes = build_attributes(nullptr);
        if (!attributes)
        {
            return false;
        }

        hr = m_factory->CreateInstance(0, attributes.p, &m_engine);
        PEEK_TRACE("MediaEngine CreateInstance(hwnd fallback) hr=0x%08X", static_cast<unsigned>(hr));
    }

    if (FAILED(hr) || !m_engine)
    {
        return false;
    }

    m_using_composition = visual_mode;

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

    DWORD video_width = 0;
    DWORD video_height = 0;
    m_engine->GetNativeVideoSize(&video_width, &video_height);
    PEEK_TRACE("engine has video=%d size=%lux%lu", m_engine->HasVideo() ? 1 : 0, video_width, video_height);
    if (video_width > 0 && video_height > 0)
    {
        // Shell metadata can be missing or report the dimensions of a rotated frame.
        // The engine is authoritative for the picture it renders.
        m_size = { static_cast<LONG>(video_width), static_cast<LONG>(video_height) };
    }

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

    case MF_MEDIA_ENGINE_EVENT_FIRSTFRAMEREADY:
        PEEK_TRACE("media engine first frame ready");
        m_first_frame = true;

        // The event arrives on the thread of the engine, so the resize of the render window
        // has to happen on the thread that owns it.
        if (m_host)
        {
            ::PostMessageW(m_host, FirstFrameMessage(), 0, 0);
        }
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

void MediaPreviewer::Paint(HDC dc, const RECT& client)
{
    // Until the engine has rendered, the icon and the name of the file are shown.
    if (!m_first_frame.load(std::memory_order_relaxed))
    {
        PaintPlaceholder(dc, client);
        return;
    }

    if (m_audio_only)
    {
        PaintAudioCard(dc, client);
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
