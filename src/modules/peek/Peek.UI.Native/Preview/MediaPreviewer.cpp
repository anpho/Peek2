#include "pch.h"
#include "MediaPreviewer.h"

#include <evr.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <propvarutil.h>

#include <atomic>

namespace
{
    constexpr const wchar_t* kMediaExtensions[] = {
        // Video
        L".mp4", L".m4v", L".mov", L".wmv", L".avi", L".mkv", L".webm", L".mpg", L".mpeg",
        L".3gp", L".3g2", L".ts", L".mts", L".m2ts", L".asf",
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

    HRESULT OpenMediaSource(const std::filesystem::path& path,
                            IMFMediaSource** source,
                            IMFPresentationDescriptor** descriptor)
    {
        CComPtr<IMFSourceResolver> resolver;
        HRESULT hr = MFCreateSourceResolver(&resolver);
        if (FAILED(hr))
        {
            return hr;
        }

        MF_OBJECT_TYPE object_type = MF_OBJECT_INVALID;
        CComPtr<IUnknown> unknown;
        hr = resolver->CreateObjectFromURL(path.c_str(),
                                           MF_RESOLUTION_MEDIASOURCE,
                                           nullptr,
                                           &object_type,
                                           &unknown);
        if (FAILED(hr) || object_type != MF_OBJECT_MEDIASOURCE || !unknown)
        {
            return FAILED(hr) ? hr : E_FAIL;
        }

        CComQIPtr<IMFMediaSource> media_source(unknown);
        if (!media_source)
        {
            return E_NOINTERFACE;
        }

        hr = media_source->CreatePresentationDescriptor(descriptor);
        if (FAILED(hr))
        {
            return hr;
        }

        *source = media_source.Detach();
        return S_OK;
    }

    // Finds the first video and audio stream and reads the frame size of the video one.
    HRESULT InspectStreams(IMFPresentationDescriptor* descriptor, int& video_index, int& audio_index, SIZE& video_size)
    {
        video_index = -1;
        audio_index = -1;
        video_size = kDefaultVideoSize;

        DWORD count = 0;
        HRESULT hr = descriptor->GetStreamDescriptorCount(&count);
        if (FAILED(hr))
        {
            return hr;
        }

        for (DWORD index = 0; index < count; ++index)
        {
            BOOL selected = FALSE;
            CComPtr<IMFStreamDescriptor> stream;
            hr = descriptor->GetStreamDescriptorByIndex(index, &selected, &stream);
            if (FAILED(hr) || !stream)
            {
                continue;
            }

            CComPtr<IMFMediaTypeHandler> handler;
            if (FAILED(stream->GetMediaTypeHandler(&handler)) || !handler)
            {
                continue;
            }

            GUID major{};
            if (FAILED(handler->GetMajorType(&major)))
            {
                continue;
            }

            if (major == MFMediaType_Video && video_index < 0)
            {
                video_index = static_cast<int>(index);

                CComPtr<IMFMediaType> type;
                if (SUCCEEDED(handler->GetCurrentMediaType(&type)) && type)
                {
                    UINT64 packed = 0;
                    if (SUCCEEDED(type->GetUINT64(MF_MT_FRAME_SIZE, &packed)) && packed != 0)
                    {
                        const UINT32 width = static_cast<UINT32>(packed >> 32);
                        const UINT32 height = static_cast<UINT32>(packed & 0xFFFFFFFFull);
                        if (width > 0 && height > 0)
                        {
                            video_size.cx = static_cast<LONG>(width);
                            video_size.cy = static_cast<LONG>(height);
                        }
                    }
                }
            }
            else if (major == MFMediaType_Audio && audio_index < 0)
            {
                audio_index = static_cast<int>(index);
            }
        }

        return (video_index >= 0 || audio_index >= 0) ? S_OK : MF_E_UNSUPPORTED_BYTESTREAM_TYPE;
    }

    HRESULT AddStreamNode(IMFTopology* topology,
                          IMFMediaSource* source,
                          IMFPresentationDescriptor* descriptor,
                          DWORD stream_index,
                          IMFActivate* renderer)
    {
        BOOL selected = FALSE;
        CComPtr<IMFStreamDescriptor> stream;
        HRESULT hr = descriptor->GetStreamDescriptorByIndex(stream_index, &selected, &stream);
        if (FAILED(hr))
        {
            return hr;
        }

        CComPtr<IMFTopologyNode> source_node;
        hr = MFCreateTopologyNode(MF_TOPOLOGY_SOURCESTREAM_NODE, &source_node);
        if (FAILED(hr))
        {
            return hr;
        }

        source_node->SetUnknown(MF_TOPONODE_SOURCE, source);
        source_node->SetUnknown(MF_TOPONODE_PRESENTATION_DESCRIPTOR, descriptor);
        source_node->SetUnknown(MF_TOPONODE_STREAM_DESCRIPTOR, stream);

        CComPtr<IMFTopologyNode> output_node;
        hr = MFCreateTopologyNode(MF_TOPOLOGY_OUTPUT_NODE, &output_node);
        if (FAILED(hr))
        {
            return hr;
        }

        hr = output_node->SetObject(renderer);
        if (FAILED(hr))
        {
            return hr;
        }

        hr = source_node->ConnectOutput(0, output_node, 0);
        if (FAILED(hr))
        {
            return hr;
        }

        hr = topology->AddNode(source_node);
        if (FAILED(hr))
        {
            return hr;
        }

        return topology->AddNode(output_node);
    }
}

// Child window the EVR renders into. The host itself never shows scrollbars.
class MediaHostWindow : public CWindowImpl<MediaHostWindow>
{
public:
    DECLARE_WND_CLASS_EX(L"Peek.MediaHost", CS_HREDRAW | CS_VREDRAW, COLOR_WINDOW)

    void SetOwner(MediaPreviewer* owner) { m_owner = owner; }

    BEGIN_MSG_MAP(MediaHostWindow)
        MSG_WM_LBUTTONDOWN(OnLButtonDown)
        MSG_WM_ERASEBKGND(OnEraseBackground)
    END_MSG_MAP()

private:
    MediaPreviewer* m_owner = nullptr;

    void OnLButtonDown(UINT, CPoint)
    {
        if (m_owner)
        {
            m_owner->OnSurfaceClick();
        }
    }

    BOOL OnEraseBackground(HDC)
    {
        return TRUE;
    }
};

MediaPreviewer::MediaPreviewer() = default;

MediaPreviewer::~MediaPreviewer()
{
    DestroyHost();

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

    if (!m_mf_started)
    {
        if (!AcquireMediaFoundation())
        {
            return false;
        }

        m_mf_started = true;
    }

    CComPtr<IMFMediaSource> source;
    CComPtr<IMFPresentationDescriptor> descriptor;
    if (FAILED(OpenMediaSource(m_path, &source, &descriptor)))
    {
        return false;
    }

    int video_index = -1;
    int audio_index = -1;
    SIZE video_size{};
    if (FAILED(InspectStreams(descriptor, video_index, audio_index, video_size)))
    {
        return false;
    }

    m_audio_only = video_index < 0;
    if (!m_audio_only)
    {
        m_size = video_size;
    }
    else
    {
        m_size = kAudioSize;
    }

    // Audio-only previews have no renderer window, so the session can start right away.
    if (m_audio_only && !StartSession(nullptr))
    {
        return false;
    }

    return true;
}

SIZE MediaPreviewer::PreferredSize() const
{
    return m_size;
}

HWND MediaPreviewer::CreateHost(HWND parent, const RECT& bounds)
{
    if (m_audio_only)
    {
        return nullptr;
    }

    if (m_host)
    {
        return m_host;
    }

    auto host = std::make_unique<MediaHostWindow>();
    host->SetOwner(this);

    RECT host_rect = bounds;
    if (!host->Create(parent, host_rect, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS))
    {
        return nullptr;
    }

    m_host_window = std::move(host);
    m_host = m_host_window->m_hWnd;

    if (!StartSession(m_host))
    {
        if (m_host_window->IsWindow())
        {
            m_host_window->DestroyWindow();
        }

        m_host_window.reset();
        m_host = nullptr;
        return nullptr;
    }

    return m_host;
}

void MediaPreviewer::ResizeHost(const RECT& bounds)
{
    if (m_host_window && m_host_window->IsWindow())
    {
        m_host_window->SetWindowPos(nullptr,
                                    bounds.left,
                                    bounds.top,
                                    bounds.right - bounds.left,
                                    bounds.bottom - bounds.top,
                                    SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

void MediaPreviewer::DestroyHost()
{
    StopSession();

    if (m_host_window)
    {
        if (m_host_window->IsWindow())
        {
            m_host_window->DestroyWindow();
        }

        m_host_window.reset();
    }

    m_host = nullptr;
}

void MediaPreviewer::SetFocusToPreview()
{
    if (m_host_window && m_host_window->IsWindow())
    {
        m_host_window->SetFocus();
    }
}

void MediaPreviewer::OnSurfaceClick()
{
    TogglePlayback();
}

bool MediaPreviewer::StartSession(HWND video_window)
{
    StopSession();

    CComPtr<IMFMediaSource> source;
    CComPtr<IMFPresentationDescriptor> descriptor;
    if (FAILED(OpenMediaSource(m_path, &source, &descriptor)))
    {
        return false;
    }

    int video_index = -1;
    int audio_index = -1;
    SIZE video_size{};
    if (FAILED(InspectStreams(descriptor, video_index, audio_index, video_size)))
    {
        return false;
    }

    CComPtr<IMFTopology> topology;
    if (FAILED(MFCreateTopology(&topology)))
    {
        return false;
    }

    bool has_renderer = false;

    if (video_window && video_index >= 0)
    {
        descriptor->SelectStream(static_cast<DWORD>(video_index));

        CComPtr<IMFActivate> renderer;
        if (SUCCEEDED(MFCreateVideoRendererActivate(video_window, &renderer)) && renderer &&
            SUCCEEDED(AddStreamNode(topology, source, descriptor, static_cast<DWORD>(video_index), renderer)))
        {
            has_renderer = true;
        }
    }

    if (audio_index >= 0)
    {
        descriptor->SelectStream(static_cast<DWORD>(audio_index));

        CComPtr<IMFActivate> renderer;
        if (SUCCEEDED(MFCreateAudioRendererActivate(&renderer)) && renderer &&
            SUCCEEDED(AddStreamNode(topology, source, descriptor, static_cast<DWORD>(audio_index), renderer)))
        {
            has_renderer = true;
        }
    }

    if (!has_renderer)
    {
        return false;
    }

    IMFMediaSession* session = nullptr;
    if (FAILED(MFCreateMediaSession(nullptr, &session)) || !session)
    {
        return false;
    }

    m_session.Attach(session);

    if (FAILED(m_session->SetTopology(0, topology)))
    {
        StopSession();
        return false;
    }

    IMFSimpleAudioVolume* volume = nullptr;
    if (SUCCEEDED(MFGetService(m_session.p, MR_POLICY_VOLUME_SERVICE, IID_PPV_ARGS(&volume))) && volume)
    {
        m_volume.Attach(volume);
        m_volume->SetMasterVolume(1.0f);
    }

    m_event_thread = std::jthread([this](std::stop_token token) { PumpEvents(token); });

    if (m_auto_play)
    {
        PROPVARIANT start{};
        PropVariantInit(&start);
        m_playing = SUCCEEDED(m_session->Start(nullptr, &start));
        PropVariantClear(&start);
    }
    else
    {
        // Paused from the stopped state prerolls the topology and shows the first frame.
        m_playing = false;
        m_session->Pause();
    }

    return true;
}

void MediaPreviewer::StopSession()
{
    if (m_session)
    {
        m_session->Shutdown();
    }

    if (m_event_thread.joinable())
    {
        m_event_thread.join();
    }

    m_event_thread = std::jthread{};
    m_volume.Release();
    m_session.Release();
    m_playing = false;
}

void MediaPreviewer::PumpEvents(std::stop_token token)
{
    while (!token.stop_requested())
    {
        CComPtr<IMFMediaEvent> event;
        if (FAILED(m_session->GetEvent(0, &event)) || !event)
        {
            break;
        }

        MediaEventType type = MEUnknown;
        if (FAILED(event->GetType(&type)))
        {
            continue;
        }

        if (type == MESessionClosed)
        {
            break;
        }

        if (type == MESessionEnded && m_session)
        {
            PROPVARIANT position{};
            PropVariantInit(&position);
            position.vt = VT_I8;
            position.hVal.QuadPart = 0;
            m_session->Start(nullptr, &position);
            PropVariantClear(&position);
        }
    }
}

void MediaPreviewer::TogglePlayback()
{
    if (!m_session)
    {
        return;
    }

    if (m_playing)
    {
        m_session->Pause();
        m_playing = false;
    }
    else
    {
        PROPVARIANT position{};
        PropVariantInit(&position);
        m_playing = SUCCEEDED(m_session->Start(nullptr, &position));
        PropVariantClear(&position);
    }
}

void MediaPreviewer::Paint(HDC dc, const RECT& client)
{
    if (!m_audio_only)
    {
        FillRect(dc, &client, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        return;
    }

    PaintAudioCard(dc, client);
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

    HFONT glyph_font = CreateFontW(-MulDiv(64, static_cast<int>(GetDeviceCaps(dc, LOGPIXELSY)), 96),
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
        RECT glyph_rect{ client.left, client.top + height / 4, client.right, client.top + height / 4 + MulDiv(80, static_cast<int>(GetDeviceCaps(dc, LOGPIXELSY)), 96) };
        DrawTextW(dc, L"\xE8D6", 1, &glyph_rect, DT_CENTER | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, previous);
        DeleteObject(glyph_font);
    }

    HFONT text_font = CreateFontW(-MulDiv(14, static_cast<int>(GetDeviceCaps(dc, LOGPIXELSY)), 96),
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
