#include "pch.h"
#include "MediaPreviewer.h"
#include "ActionToolbar.h"
#include "MediaEngineApi.h"
#include "PreviewHost.h"
#include "Localization.h"

#include "Trace.h"

#include <mfapi.h>
#include <propkey.h>

#include <algorithm>
#include <cmath>
#include <cstring>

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

    // A sound file is shown as a card: a square cover on the left, the tags on the right
    // and the playback controls along the bottom. The card reports no content size, so
    // this is the size of the window itself.
    constexpr SIZE kAudioSize{ 520, 208 };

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

    // DXGI_FORMAT_B8G8R8A8_UNORM - the pixel format TransferVideoFrame produces.
    constexpr UINT32 kTransferPixelFormat = 87;

    // The Shell property store carries the frame dimensions for indexed media without
    // opening the stream. Reading it here gives the window a near-correct size on the
    // first paint; the media engine still corrects it later through the metadata events
    // (the Shell can report stale dimensions or miss rotated frames).
    HRESULT ReadShellVideoSize(const std::filesystem::path& path, SIZE& video_size)
    {
        video_size = kDefaultVideoSize;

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
        return S_OK;
    }

    // Reads a string property from the Shell property store. Returns false when the
    // property is missing or does not hold a string.
    bool ReadShellString(IPropertyStore* store, REFPROPERTYKEY key, std::wstring& out)
    {
        PROPVARIANT value{};
        if (FAILED(store->GetValue(key, &value)))
        {
            return false;
        }

        bool found = false;
        if (value.vt == VT_LPWSTR && value.pwszVal)
        {
            out = value.pwszVal;
            found = true;
        }
        else if (value.vt == VT_BSTR && value.bstrVal)
        {
            out = value.bstrVal;
            found = true;
        }

        PropVariantClear(&value);
        return found;
    }

    // The Shell reports the video codec as a FourCC GUID such as
    // {43564548-0000-0010-8000-00AA00389B71}. The first DWORD holds the
    // FourCC in little-endian byte order: 0x43564548 spells "HEVC".
    std::wstring FourCCFromGuidString(const std::wstring& value)
    {
        unsigned long data1 = 0;
        if (value.size() < 9 || swscanf_s(value.c_str(), L"{%8lx-", &data1) != 1)
        {
            return {};
        }

        const unsigned char bytes[4] = {
            static_cast<unsigned char>(data1),
            static_cast<unsigned char>(data1 >> 8),
            static_cast<unsigned char>(data1 >> 16),
            static_cast<unsigned char>(data1 >> 24),
        };
        std::wstring fourcc;
        fourcc.reserve(4);
        for (const unsigned char byte : bytes)
        {
            if (byte < 0x20 || byte > 0x7e) return {};
            fourcc.push_back(static_cast<wchar_t>(byte));
        }
        return fourcc;
    }

    // The tags of a sound file, as far as the Shell knows them. A file without tags
    // simply reports nothing, and the caller decides what to show instead.
    void ReadShellAudioTags(const std::filesystem::path& path,
                            std::wstring& title,
                            std::wstring& artist,
                            std::wstring& album)
    {
        CComPtr<IPropertyStore> store;
        if (FAILED(SHGetPropertyStoreFromParsingName(path.c_str(), nullptr, GPS_DEFAULT,
                                                     IID_PPV_ARGS(&store))) ||
            !store)
        {
            return;
        }

        ReadShellString(store, PKEY_Title, title);
        ReadShellString(store, PKEY_Music_Artist, artist);
        ReadShellString(store, PKEY_Music_AlbumTitle, album);
    }
}

// Frame-server surface for the media engine. The engine decodes each frame into a WIC
// bitmap through TransferVideoFrame; the bitmap is then drawn straight on the preview
// surface. Because the destination rectangle always covers the whole bitmap, the engine
// letterboxes the video into exactly the area the preview has, so the picture scales
// with the window instead of being pinned to its native size.
class VideoFrameSurface
{
public:
    bool Initialize()
    {
        HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                                      CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_wic));
        if (FAILED(hr) || !m_wic)
        {
            PEEK_TRACE("WIC: CoCreateInstance failed hr=0x%08X", static_cast<unsigned>(hr));
            return false;
        }

        return true;
    }

    // Makes sure the bitmap can hold a frame of the given size. The bitmap only grows:
    // shrinking reuses the larger allocation, so a resize never throws the picture away.
    bool EnsureSize(int width, int height)
    {
        if (!m_wic || width <= 0 || height <= 0)
        {
            return false;
        }

        const int requested_width = width;
        const int requested_height = height;

        CComPtr<IWICBitmap> previous;
        bool had_frame = false;
        if (m_bitmap)
        {
            if (requested_width <= m_width && requested_height <= m_height)
            {
                m_used_width = requested_width;
                m_used_height = requested_height;
                return true;
            }

            // Grow to the largest size seen so far, in one step. Keep the old bitmap
            // alive: it is stretched into the new one below so the window never shows
            // a black gap while the engine produces the next frame.
            previous = m_bitmap;
            had_frame = m_has_frame;
            width = std::max(requested_width, m_width);
            height = std::max(requested_height, m_height);
            m_bitmap.Release();
            m_has_frame = false;
        }

        const HRESULT hr = m_wic->CreateBitmap(width, height, GUID_WICPixelFormat32bppBGRA,
                                               WICBitmapCacheOnLoad, &m_bitmap);
        if (FAILED(hr) || !m_bitmap)
        {
            PEEK_TRACE("WIC: CreateBitmap(%d,%d) hr=0x%08X", width, height, static_cast<unsigned>(hr));
            m_width = 0;
            m_height = 0;
            m_used_width = 0;
            m_used_height = 0;
            return false;
        }

        m_width = width;
        m_height = height;
        m_used_width = requested_width;
        m_used_height = requested_height;

        // The reallocation happens exactly when the video's real dimensions arrive and
        // the window jumps from the default size. Stretch the frame already on screen
        // into the new bitmap so the picture survives the resize instead of going black
        // until the next OnVideoStreamTick delivers a frame.
        if (previous && had_frame)
        {
            CComPtr<IWICBitmapScaler> scaler;
            if (SUCCEEDED(m_wic->CreateBitmapScaler(&scaler)) &&
                SUCCEEDED(scaler->Initialize(previous, width, height, WICBitmapInterpolationModeFant)))
            {
                const WICRect rect{ 0, 0, width, height };
                CComPtr<IWICBitmapLock> lock;
                if (SUCCEEDED(m_bitmap->Lock(&rect, WICBitmapLockWrite, &lock)))
                {
                    UINT stride = 0;
                    UINT size = 0;
                    BYTE* data = nullptr;
                    if (SUCCEEDED(lock->GetStride(&stride)) &&
                        SUCCEEDED(lock->GetDataPointer(&size, &data)) &&
                        size >= stride * static_cast<UINT>(height) &&
                        SUCCEEDED(scaler->CopyPixels(nullptr, stride, stride * static_cast<UINT>(height), data)))
                    {
                        m_has_frame = true;
                    }
                }
            }
        }

        PEEK_TRACE("Surface: bitmap %dx%d used %dx%d kept_frame=%d",
                   width, height, requested_width, requested_height, m_has_frame ? 1 : 0);
        return true;
    }

    // Pulls the current frame from the engine into the bitmap. Returns true when a new
    // frame was written.
    bool Render(IMFMediaEngine* engine, bool force)
    {
        if (!engine || !m_bitmap || m_used_width <= 0 || m_used_height <= 0)
        {
            return false;
        }

        // Drives the engine's frame delivery. It reports S_FALSE when no new frame is
        // ready; a forced render (after a resize or a seek) still asks for the current one.
        LONGLONG pts = 0;
        const HRESULT tick = engine->OnVideoStreamTick(&pts);
        if (tick != S_OK && !force)
        {
            return false;
        }

        // The destination covers the whole used area, so the engine scales the video to
        // fit and letterboxes it; the client area is never left partly unpainted.
        const RECT dest{ 0, 0, m_used_width, m_used_height };
        const MFARGB black{ 0, 0, 0, 255 };

        const HRESULT hr = engine->TransferVideoFrame(m_bitmap, nullptr, &dest, &black);
        if (FAILED(hr))
        {
            PEEK_TRACE("TransferVideoFrame(%ldx%ld) hr=0x%08X",
                       static_cast<long>(m_used_width), static_cast<long>(m_used_height),
                       static_cast<unsigned>(hr));
            return false;
        }

        m_has_frame = true;
        return true;
    }

    // Draws the current frame scaled into the given target rectangle.
    void DrawTo(HDC dc, const RECT& target)
    {
        if (!dc || !m_bitmap || !m_has_frame || m_used_width <= 0 || m_used_height <= 0)
        {
            return;
        }

        WICRect rect{ 0, 0, m_used_width, m_used_height };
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

        UINT stride = 0;
        if (FAILED(lock->GetStride(&stride)) || stride == 0)
        {
            return;
        }

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        // The header has to describe the whole allocation, not just the region that is
        // drawn: the row stride of the DIB is derived from biWidth, and a narrower header
        // would make every row start at the wrong offset (a sheared picture).
        bmi.bmiHeader.biWidth = m_width;
        bmi.bmiHeader.biHeight = -m_height; // top-down
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        // GDI derives the row stride from the BITMAPINFO, so a surface whose rows are
        // padded differently has to be packed first.
        const size_t packed_stride = static_cast<size_t>(m_width) * 4;
        std::vector<BYTE> packed;
        const BYTE* pixels = data;
        if (stride != packed_stride)
        {
            packed.resize(packed_stride * static_cast<size_t>(m_height));
            for (int row = 0; row < m_height; ++row)
            {
                std::memcpy(packed.data() + static_cast<size_t>(row) * packed_stride,
                            data + static_cast<size_t>(row) * stride,
                            packed_stride);
            }

            pixels = packed.data();
        }

        const int target_width = target.right - target.left;
        const int target_height = target.bottom - target.top;
        if (target_width <= 0 || target_height <= 0)
        {
            return;
        }

        SetStretchBltMode(dc, COLORONCOLOR);
        StretchDIBits(dc,
                      target.left, target.top, target_width, target_height,
                      0, 0, m_used_width, m_used_height,
                      pixels, &bmi, DIB_RGB_COLORS, SRCCOPY);
    }

    bool HasFrame() const { return m_has_frame; }

    void Shutdown()
    {
        m_bitmap.Release();
        m_wic.Release();
        m_width = 0;
        m_height = 0;
        m_used_width = 0;
        m_used_height = 0;
        m_has_frame = false;
    }

private:
    CComPtr<IWICImagingFactory> m_wic;
    CComPtr<IWICBitmap> m_bitmap;
    int m_width = 0;
    int m_height = 0;
    int m_used_width = 0;
    int m_used_height = 0;
    bool m_has_frame = false;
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

    if (m_cover_thread.joinable())
    {
        m_cover_thread.join();
    }
    ReleaseCover();

    if (m_mf_started)
    {
        ReleaseMediaFoundation();
        m_mf_started = false;
    }
}

void MediaPreviewer::ReleaseCover()
{
    if (m_cover)
    {
        DeleteObject(m_cover);
        m_cover = nullptr;
    }
    m_cover_width = 0;
    m_cover_height = 0;

    if (m_pending_cover)
    {
        DeleteObject(m_pending_cover);
        m_pending_cover = nullptr;
    }
    m_pending_width = 0;
    m_pending_height = 0;
}

void MediaPreviewer::LoadCover(SIZE requested)
{
    ReleaseCover();
    m_cover_done = false;

    const std::wstring path = m_path.wstring();
    m_cover_thread = std::thread([this, path, requested]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

        CComPtr<IShellItem> item;
        HRESULT hr = SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item));
        if (FAILED(hr) || !item)
        {
            m_cover_done = true;
            return;
        }

        CComPtr<IShellItemImageFactory> factory;
        hr = item->QueryInterface(IID_PPV_ARGS(&factory));
        if (FAILED(hr) || !factory)
        {
            m_cover_done = true;
            return;
        }

        // A thumbnail is enough for a loading placeholder, and for the cover of a sound
        // file. BIGGERSIZEOK lets the Shell reuse an already generated larger image
        // instead of rendering one.
        HBITMAP bitmap = nullptr;
        hr = factory->GetImage(requested, SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK, &bitmap);
        if (SUCCEEDED(hr) && bitmap)
        {
            BITMAP info{};
            if (GetObjectW(bitmap, sizeof(info), &info) == sizeof(info))
            {
                m_pending_width = info.bmWidth;
                m_pending_height = info.bmHeight;
                m_pending_cover = bitmap;
            }
            else
            {
                DeleteObject(bitmap);
            }
        }

        m_cover_done = true;
        CoUninitialize();
    });
}

void MediaPreviewer::CollectCover()
{
    if (!m_cover_done.exchange(false))
    {
        return;
    }

    if (m_cover_thread.joinable())
    {
        m_cover_thread.join();
    }

    if (m_pending_cover)
    {
        if (m_cover)
        {
            DeleteObject(m_cover);
        }
        m_cover = m_pending_cover;
        m_cover_width = m_pending_width;
        m_cover_height = m_pending_height;
        m_pending_cover = nullptr;
        m_pending_width = 0;
        m_pending_height = 0;
        PEEK_TRACE("Cover: %dx%d", m_cover_width, m_cover_height);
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

std::wstring MediaPreviewer::ReadCodecFourCC() const
{
    CComPtr<IPropertyStore> store;
    if (FAILED(SHGetPropertyStoreFromParsingName(m_path.c_str(), nullptr, GPS_DEFAULT,
                                                 IID_PPV_ARGS(&store))) || !store)
    {
        return {};
    }

    std::wstring compression;
    if (!ReadShellString(store, PKEY_Video_Compression, compression))
    {
        return {};
    }
    return FourCCFromGuidString(compression);
}

MediaPreviewer::CodecHelp MediaPreviewer::CodecHelpFor(const std::wstring& fourcc)
{
    // Only codecs with a dedicated Microsoft Store decoder extension are worth
    // offering; everything else falls back to the generic failure message.
    if (fourcc == L"HEVC" || fourcc == L"H265" || fourcc == L"hvc1" || fourcc == L"hev1")
    {
        return { L"HEVC", L"ms-windows-store://pdp/?ProductId=9N4WGH0Z6VHQ" };
    }
    if (fourcc == L"AV01" || fourcc == L"AV1 " || fourcc == L"av01")
    {
        return { L"AV1", L"ms-windows-store://pdp/?ProductId=9MVZQVXJBQ9V" };
    }
    return {};
}

bool MediaPreviewer::Load(const FileItem& item)
{
    m_path = item.path;
    m_name = item.name;
    m_audio_only = IsLikelyAudio(item.path);
    m_failed = false;
    m_first_frame = false;
    m_link_visible = false;
    m_codec_fourcc.clear();
    m_codec_help = {};
    if (!m_audio_only)
    {
        m_codec_fourcc = ReadCodecFourCC();
        m_codec_help = CodecHelpFor(m_codec_fourcc);
        if (!m_codec_fourcc.empty())
        {
            PEEK_TRACE("video codec FourCC=%ls help=%ls",
                       m_codec_fourcc.c_str(), m_codec_help.name.c_str());
        }
    }

#ifdef _DEBUG
    const ULONGLONG load_start = GetTickCount64();
#endif
    PEEK_TRACE("Load media %ls autoplay=%d", m_path.c_str(), m_auto_play ? 1 : 0);

    if (!AcquireMediaFoundation())
    {
        return false;
    }

    m_mf_started = true;

    // Default first, then try the Shell cache. The read is bounded to the property store
    // (no stream is opened), so it normally costs well under a millisecond; if the file
    // is not indexed it simply fails and the window opens at the default size as before.
    m_size = m_audio_only ? kAudioSize : kDefaultVideoSize;
    if (!m_audio_only)
    {
        SIZE shell_size{};
        if (SUCCEEDED(ReadShellVideoSize(m_path, shell_size)))
        {
            m_size = shell_size;
        }
    }
    else
    {
        // The card shows what the file says about itself. The title falls back to the
        // file name, so that a file without tags still has a heading.
        ReadShellAudioTags(m_path, m_title, m_artist, m_album);
        if (m_title.empty())
        {
            m_title = m_name;
        }
    }

    PEEK_TRACE("Load: shell size %ldx%ld", m_size.cx, m_size.cy);
    PEEK_TRACE_TIMING("Load: shell lookup elapsed=%llums", GetTickCount64() - load_start);

    m_spinner_tick = GetTickCount64();

    // A sound file shows its cover art, which the Shell takes from the tags of the file
    // and which is square. A video shows a frame of the film while the engine starts.
    LoadCover(m_audio_only ? SIZE{ 256, 256 } : SIZE{ 640, 360 });
    return true;
}

SIZE MediaPreviewer::PreferredSize() const
{
    return m_size;
}

HWND MediaPreviewer::CreateHost(HWND parent, const RECT& bounds)
{
#ifdef _DEBUG
    m_start_tick = GetTickCount64();
#endif
    m_parent = parent;
    m_bounds = bounds;

    if (m_audio_only)
    {
        // Audio only files are shown as a card; the engine just renders the sound.
        StartEngine();
    }
    else
    {
        m_surface = std::make_unique<VideoFrameSurface>();
        if (!m_surface->Initialize())
        {
            m_surface.reset();
        }
        else
        {
            const int width = bounds.right - bounds.left;
            const int height = bounds.bottom - bounds.top;
            m_surface->EnsureSize(width > 0 ? width : 1, height > 0 ? height : 1);
        }

        // Frame-server mode: no playback HWND and no playback visual. The engine writes
        // frames into the WIC bitmap, which is drawn on the preview surface itself.
        if (!StartEngine())
        {
            if (m_surface)
            {
                m_surface->Shutdown();
                m_surface.reset();
            }
        }
    }

    // The control bar floats above the preview surface.
    CreateControlBar(parent);

    // There is no child window: the video is painted by the preview host.
    return nullptr;
}

void MediaPreviewer::CreateControlBar(HWND parent)
{
    const HWND owner = GetAncestor(parent, GA_ROOT);

    m_control_bar = std::make_unique<MediaControlBar>();
    if (!m_control_bar->Create(owner, parent, this))
    {
        m_control_bar.reset();
        return;
    }

    m_control_bar->Layout();

    // The card of a sound file has no picture to hide, so its controls stay where they
    // are. Over a video the bar floats in and out with the pointer.
    if (m_audio_only)
    {
        m_control_bar->Show();
    }
    else
    {
        m_control_bar->Hide();
    }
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
    PEEK_TRACE("GetNativeVideoSize hr=0x%08X %lux%lu",
               static_cast<unsigned>(hr), video_width, video_height);
    PEEK_TRACE_TIMING("size event elapsed=%llums", GetTickCount64() - m_start_tick);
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

    // The top level window resizes itself so that the video is shown without bars.
    if (m_parent)
    {
        ::PostMessageW(m_parent, PreviewHost::SizeChangedMessage(), 0, 0);
    }
}

void MediaPreviewer::ResizeHost(const RECT& bounds)
{
    m_bounds = bounds;

    const int width = bounds.right - bounds.left;
    const int height = bounds.bottom - bounds.top;
    if (width <= 0 || height <= 0)
    {
        return;
    }

    if (m_surface)
    {
        m_surface->EnsureSize(width, height);

        // The bitmap may have been re-created, so ask for a fresh frame at the new size.
        m_force_redraw = true;
    }

    // The bar floats over the anchor window, so it follows the window even when there
    // is no video surface to resize.
    if (m_control_bar)
    {
        m_control_bar->Layout();

        // The controls of a sound file belong to the card: there is no picture they could
        // cover, so the seek bar is there from the start and stays there.
        if (m_audio_only)
        {
            m_control_bar->Show();
        }
    }
}

void MediaPreviewer::InvalidateSurface()
{
    if (m_parent)
    {
        ::InvalidateRect(m_parent, nullptr, FALSE);
    }
}

void MediaPreviewer::OnAnimationTick()
{
    const bool cover_was_missing = m_cover == nullptr;
    CollectCover();

    // Keep the spinner turning while the first frame is still being decoded, and repaint
    // the card of a sound file once its cover art has arrived.
    if (!m_first_frame.load(std::memory_order_relaxed) && !m_audio_only && !m_failed)
    {
        InvalidateSurface();
    }
    else if (m_audio_only && cover_was_missing && m_cover)
    {
        InvalidateSurface();
    }

    if (m_audio_only || !m_engine || !m_surface)
    {
        return;
    }

    const bool force = m_force_redraw;
    if (!m_playing && !force)
    {
        return;
    }

    if (m_surface->Render(m_engine, force))
    {
        m_force_redraw = false;

        if (!m_first_frame.load(std::memory_order_relaxed))
        {
            m_first_frame = true;
            PEEK_TRACE("media engine first frame drawn");
            PEEK_TRACE_TIMING("first frame elapsed=%llums", GetTickCount64() - m_start_tick);
        }

        InvalidateSurface();
    }
}

void MediaPreviewer::PaintLoading(HDC dc, const RECT& client)
{
    // The Shell thumbnail is drawn first so the window shows the actual media
    // instead of a black rectangle while the engine opens the stream.
    if (m_cover)
    {
        HDC cover_dc = CreateCompatibleDC(dc);
        if (cover_dc)
        {
            const HGDIOBJ old = SelectObject(cover_dc, m_cover);
            const int width = client.right - client.left;
            const int height = client.bottom - client.top;
            SetStretchBltMode(dc, COLORONCOLOR);
            StretchBlt(dc, client.left, client.top, width, height,
                       cover_dc, 0, 0, m_cover_width, m_cover_height, SRCCOPY);
            SelectObject(cover_dc, old);
            DeleteDC(cover_dc);
        }
    }
    else
    {
        FillRect(dc, &client, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    }

    // Spinner: a rotating arc drawn with a gradient of pen widths is not available
    // in GDI, so use a single bright arc with a dimmer full ring behind it.
    const int dpi = static_cast<int>(m_dpi == 0 ? 96 : m_dpi);
    const int radius = MulDiv(20, dpi, 96);
    const int cx = (client.left + client.right) / 2;
    const int cy = (client.top + client.bottom) / 2;

    const HPEN ring_pen = CreatePen(PS_SOLID, MulDiv(3, dpi, 96), RGB(90, 90, 90));
    const HPEN arc_pen = CreatePen(PS_SOLID, MulDiv(3, dpi, 96), RGB(245, 245, 245));
    if (ring_pen && arc_pen)
    {
        const HGDIOBJ old_pen = SelectObject(dc, ring_pen);
        Arc(dc, cx - radius, cy - radius, cx + radius, cy + radius, 0, 0, 0, 0);

        const double angle = static_cast<double>(GetTickCount64() - m_spinner_tick) / 1000.0 * 360.0;
        SelectObject(dc, arc_pen);
        Arc(dc, cx - radius, cy - radius, cx + radius, cy + radius,
            cx + static_cast<int>(radius * std::cos(angle * 3.141592653589793 / 180.0)),
            cy - static_cast<int>(radius * std::sin(angle * 3.141592653589793 / 180.0)),
            cx + static_cast<int>(radius * std::cos((angle + 90.0) * 3.141592653589793 / 180.0)),
            cy - static_cast<int>(radius * std::sin((angle + 90.0) * 3.141592653589793 / 180.0)));
        SelectObject(dc, old_pen);
    }
    if (ring_pen) DeleteObject(ring_pen);
    if (arc_pen) DeleteObject(arc_pen);
}

void MediaPreviewer::PaintPlaceholder(HDC dc, const RECT& client)
{
    FillRect(dc, &client, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    SetBkMode(dc, TRANSPARENT);

    const int dpi = static_cast<int>(m_dpi == 0 ? 96 : m_dpi);
    const int padding = MulDiv(24, dpi, 96);
    const auto make_font = [&](int size_px, bool underline) -> HFONT {
        return CreateFontW(-MulDiv(size_px, dpi, 96), 0, 0, 0, FW_NORMAL,
                           FALSE, underline ? TRUE : FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    };

    const int total_height = MulDiv(120, dpi, 96);
    int y = client.top + (client.bottom - client.top - total_height) / 2;
    if (y < client.top + MulDiv(8, dpi, 96)) y = client.top + MulDiv(8, dpi, 96);

    // File name.
    HFONT font = make_font(15, false);
    HGDIOBJ old_font = SelectObject(dc, font);
    SetTextColor(dc, RGB(235, 235, 235));
    RECT line{ client.left + padding, y, client.right - padding, y + MulDiv(24, dpi, 96) };
    DrawTextW(dc, m_name.c_str(), -1, &line,
              DT_CENTER | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(dc, old_font);
    DeleteObject(font);
    y += MulDiv(34, dpi, 96);

    // When decoding failed and a known codec is available, explain which
    // decoder is missing and offer the matching Store extension.
    if (m_failed && !m_codec_help.name.empty())
    {
        const std::wstring heading = i18n::Get(StringId::MediaUnsupportedFormat);
        const std::wstring hint = i18n::Format(StringId::MediaInstallCodec, m_codec_help.name);
        const std::wstring link = i18n::Get(StringId::MediaDownloadCodec);

        font = make_font(14, false);
        old_font = SelectObject(dc, font);
        SetTextColor(dc, RGB(255, 170, 120));
        line = RECT{ client.left + padding, y, client.right - padding, y + MulDiv(22, dpi, 96) };
        DrawTextW(dc, heading.c_str(), -1, &line, DT_CENTER | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
        y += MulDiv(24, dpi, 96);

        SetTextColor(dc, RGB(190, 190, 190));
        line = RECT{ client.left + padding, y, client.right - padding, y + MulDiv(22, dpi, 96) };
        DrawTextW(dc, hint.c_str(), -1, &line, DT_CENTER | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, old_font);
        DeleteObject(font);
        y += MulDiv(26, dpi, 96);

        // Download link, underlined and coloured like a hyperlink. Its bounds
        // are kept for click hit-testing in OnSurfaceClickAt.
        font = make_font(14, true);
        old_font = SelectObject(dc, font);
        SIZE link_size{};
        GetTextExtentPoint32W(dc, link.c_str(), static_cast<int>(link.size()), &link_size);
        const int link_left = (client.left + client.right - link_size.cx) / 2;
        SetTextColor(dc, RGB(90, 170, 255));
        m_link_rect = RECT{ link_left, y, link_left + link_size.cx, y + MulDiv(22, dpi, 96) };
        DrawTextW(dc, link.c_str(), -1, &m_link_rect, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
        m_link_visible = true;
        SelectObject(dc, old_font);
        DeleteObject(font);
    }
    else
    {
        font = make_font(14, false);
        old_font = SelectObject(dc, font);
        SetTextColor(dc, RGB(200, 200, 200));
        line = RECT{ client.left + padding, y, client.right - padding, y + MulDiv(22, dpi, 96) };
        const std::wstring text = m_failed
                                      ? i18n::Get(StringId::MediaPlaybackFailed)
                                      : m_name;
        DrawTextW(dc, text.c_str(), -1, &line, DT_CENTER | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(dc, old_font);
        DeleteObject(font);
        m_link_visible = false;
    }
}

void MediaPreviewer::DestroyHost()
{
    StopEngine();

    if (m_cover_thread.joinable())
    {
        m_cover_thread.join();
    }
    ReleaseCover();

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

void MediaPreviewer::OnSurfaceClickAt(POINT point)
{
    if (!m_link_visible || m_codec_help.store_uri.empty())
    {
        return;
    }

    if (point.x < m_link_rect.left || point.x > m_link_rect.right ||
        point.y < m_link_rect.top || point.y > m_link_rect.bottom)
    {
        return;
    }

    // Open the Store page of the missing decoder extension.
    const HINSTANCE result = ShellExecuteW(nullptr, L"open",
                                           m_codec_help.store_uri.c_str(),
                                           nullptr, nullptr, SW_SHOWNORMAL);
    PEEK_TRACE("codec store link hr=%p uri=%ls", result, m_codec_help.store_uri.c_str());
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

    // The controls of a sound file are part of the card and stay put.
    if (m_audio_only)
    {
        m_control_bar->Show();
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

    // Ask for the frame at the new position even when the playback is paused.
    m_force_redraw = true;
    InvalidateSurface();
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

void MediaPreviewer::SetActions(bool open_with,
                                bool pinned,
                                const std::wstring& open_with_text,
                                const std::wstring& info_text)
{
    if (m_control_bar)
    {
        m_control_bar->SetActions(open_with, pinned, open_with_text, info_text);
    }
}

void MediaPreviewer::OnOpenWith()
{
    if (m_action_callback)
    {
        m_action_callback(static_cast<int>(ActionToolbar::Part::OpenWith));
    }
}

void MediaPreviewer::OnTogglePin()
{
    if (m_action_callback)
    {
        m_action_callback(static_cast<int>(ActionToolbar::Part::Pin));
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
#ifdef _DEBUG
    const ULONGLONG engine_start = GetTickCount64();
#endif
    StopEngine();

    HRESULT hr = CoCreateInstance(CLSID_MFMediaEngineClassFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_factory));
    PEEK_TRACE("CoCreateInstance(MediaEngineClassFactory) hr=0x%08X", static_cast<unsigned>(hr));
    PEEK_TRACE_TIMING("engine create elapsed=%llums", GetTickCount64() - engine_start);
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
    PEEK_TRACE_TIMING("SetSource elapsed=%llums", GetTickCount64() - engine_start);
    if (FAILED(hr))
    {
        return false;
    }

    hr = m_engine->Load();
    PEEK_TRACE("MediaEngine Load hr=0x%08X", static_cast<unsigned>(hr));
    PEEK_TRACE_TIMING("engine Load elapsed=%llums", GetTickCount64() - engine_start);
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

    // The dimensions are known as soon as the engine has read the stream metadata.
    PEEK_TRACE_TIMING("Engine ready elapsed=%llums", GetTickCount64() - engine_start);
    UpdateVideoSizeFromEngine();

    m_force_redraw = true;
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

    // A sound file shows its seek bar as soon as it plays, without waiting for the
    // pointer to come near it.
    if (m_audio_only && m_control_bar)
    {
        m_control_bar->Show();
    }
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
        m_force_redraw = true;
        InvalidateSurface();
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
    if (m_audio_only)
    {
        PaintAudioCard(dc, client);
        return;
    }

    // Keep the surface in step with the area it is drawn into.
    if (m_surface)
    {
        const int width = client.right - client.left;
        const int height = client.bottom - client.top;
        if (width > 0 && height > 0)
        {
            m_surface->EnsureSize(width, height);
        }
    }

    if (m_surface && m_surface->HasFrame())
    {
        // The frame covers the whole client area, so the picture scales with the window.
        m_surface->DrawTo(dc, client);
        return;
    }

    // The engine has not produced a picture yet.
    if (m_failed)
    {
        PaintPlaceholder(dc, client);
    }
    else
    {
        PaintLoading(dc, client);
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

    // Use the DPI reported by the host, not the one of the memory DC, which is the
    // system DPI and would be wrong on a secondary monitor with another scale.
    const int dpi = static_cast<int>(m_dpi == 0 ? 96 : m_dpi);
    const auto scale = [dpi](int value) { return MulDiv(value, dpi, 96); };

    // The control bar floats over the bottom of the window: a margin, its own height and
    // a gap above it. The card is laid out in what is left.
    const int pad = scale(16);
    const int top = client.top + pad;
    const int bottom = client.bottom - scale(12) - scale(48) - scale(10);
    const int inner_height = bottom - top;
    if (inner_height <= 0)
    {
        return;
    }

    // A square cover on the left. It never grows past what the card has to offer.
    const int cover_side = std::min(inner_height, std::min(scale(176), width - 2 * pad));
    if (cover_side <= 0)
    {
        return;
    }

    const RECT cover{ client.left + pad, top, client.left + pad + cover_side, top + cover_side };

    // The tags on the right of the cover, as a block that is centred on the cover.
    const int text_left = cover.right + scale(16);
    const int text_right = client.right - pad;
    if (text_right - text_left < scale(60))
    {
        return;
    }

    const int title_height = scale(24);
    const int tag_height = scale(20);
    const int line_gap = scale(2);
    const int text_height = title_height + line_gap + tag_height + line_gap + tag_height;
    int text_top = cover.top + (cover_side - text_height) / 2;
    if (text_top < top)
    {
        text_top = top;
    }

    const auto draw_line = [&](const std::wstring& text, int y, int line_height, int size, int weight, COLORREF color) {
        if (text.empty())
        {
            return;
        }

        HFONT font = CreateFontW(-scale(size),
                                 0,
                                 0,
                                 0,
                                 weight,
                                 FALSE,
                                 FALSE,
                                 FALSE,
                                 DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS,
                                 CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY,
                                 DEFAULT_PITCH | FF_DONTCARE,
                                 L"Segoe UI");
        if (!font)
        {
            return;
        }

        const HGDIOBJ previous = SelectObject(dc, font);
        SetTextColor(dc, color);
        RECT line{ text_left, y, text_right, y + line_height };
        DrawTextW(dc, text.c_str(), -1, &line, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(dc, previous);
        DeleteObject(font);
    };

    // The title is always there: it falls back to the file name. The artist and the
    // album stay empty when the file carries no tags, which leaves the gap open.
    draw_line(m_title, text_top, title_height, 15, FW_SEMIBOLD, RGB(28, 28, 32));
    draw_line(m_artist, text_top + title_height + line_gap, tag_height, 13, FW_NORMAL, RGB(92, 92, 100));
    draw_line(m_album, text_top + title_height + line_gap + tag_height + line_gap, tag_height, 13, FW_NORMAL, RGB(92, 92, 100));

    // The cover is drawn last so that it sits on top of nothing else.
    PaintAudioCover(dc, cover, scale(56));
}

void MediaPreviewer::PaintAudioCover(HDC dc, const RECT& cover, int glyph_size)
{
    // A sound file without cover art shows a music glyph on a tinted square, so that the
    // card keeps its shape instead of collapsing to a blank area.
    const HBRUSH tile = CreateSolidBrush(RGB(240, 240, 244));
    if (tile)
    {
        FillRect(dc, &cover, tile);
        DeleteObject(tile);
    }

    if (m_cover && m_cover_width > 0 && m_cover_height > 0)
    {
        HDC cover_dc = CreateCompatibleDC(dc);
        if (cover_dc)
        {
            const HGDIOBJ previous = SelectObject(cover_dc, m_cover);

            // The art keeps its proportions and is centred in the square.
            const int side = cover.right - cover.left;
            const double scale = std::min(static_cast<double>(side) / m_cover_width,
                                          static_cast<double>(side) / m_cover_height);
            const int draw_width = std::max(1, static_cast<int>(std::lround(m_cover_width * scale)));
            const int draw_height = std::max(1, static_cast<int>(std::lround(m_cover_height * scale)));
            const int left = cover.left + (side - draw_width) / 2;
            const int top = cover.top + (side - draw_height) / 2;

            SetStretchBltMode(dc, HALFTONE);
            SetBrushOrgEx(dc, 0, 0, nullptr);
            StretchBlt(dc,
                       left,
                       top,
                       draw_width,
                       draw_height,
                       cover_dc,
                       0,
                       0,
                       m_cover_width,
                       m_cover_height,
                       SRCCOPY);

            SelectObject(cover_dc, previous);
            DeleteDC(cover_dc);
            return;
        }
    }

    const int dpi = static_cast<int>(m_dpi == 0 ? 96 : m_dpi);
    HFONT glyph_font = CreateFontW(-MulDiv(glyph_size, dpi, 96),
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
        const HGDIOBJ previous = SelectObject(dc, glyph_font);
        SetTextColor(dc, RGB(140, 140, 150));
        RECT area = cover;
        DrawTextW(dc, L"\xE8D6", 1, &area, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, previous);
        DeleteObject(glyph_font);
    }
}
