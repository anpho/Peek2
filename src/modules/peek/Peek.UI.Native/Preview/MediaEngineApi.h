#pragma once

// The Media Foundation media engine (MFMediaEngine.dll) is the renderer behind the Windows
// media player, Photos and the Movies & TV app: it uses the system decoders - including the
// ones installed as media extensions (H.265/HEVC, AV1, VP9) - and the system audio and video
// renderers.
//
// Its headers live in the WinAPI "app" partition, which desktop (Win32) applications do not
// compile in, so the small slice of the interface we use is declared here. The virtual layout
// mirrors mfmediaengine.h exactly and must not be reordered.

#include <windows.h>

#include <mfobjects.h> // IMFAttributes

struct IMFMediaError;
struct IMFMediaTimeRange;
struct IMFMediaEngineSrcElements;
struct IMFByteStream;

#ifndef _MFVideoNormalizedRect_
#define _MFVideoNormalizedRect_
struct MFVideoNormalizedRect
{
    float left;
    float top;
    float right;
    float bottom;
};
#endif

// Events reported through IMFMediaEngineNotify::EventNotify (values from MF_MEDIA_ENGINE_EVENT).
constexpr DWORD MF_MEDIA_ENGINE_EVENT_LOADEDMETADATA = 10;
constexpr DWORD MF_MEDIA_ENGINE_EVENT_LOADEDDATA = 11;
constexpr DWORD MF_MEDIA_ENGINE_EVENT_ERROR = 5;
constexpr DWORD MF_MEDIA_ENGINE_EVENT_PLAY = 8;
constexpr DWORD MF_MEDIA_ENGINE_EVENT_PAUSE = 9;
constexpr DWORD MF_MEDIA_ENGINE_EVENT_CANPLAY = 14;
constexpr DWORD MF_MEDIA_ENGINE_EVENT_PLAYING = 13;
constexpr DWORD MF_MEDIA_ENGINE_EVENT_ENDED = 19;
constexpr DWORD MF_MEDIA_ENGINE_EVENT_DURATIONCHANGE = 21;
constexpr DWORD MF_MEDIA_ENGINE_EVENT_FIRSTFRAMEREADY = 1009;

struct __declspec(uuid("fee7c112-e776-42b5-9bbf-0048524e2bd5")) IMFMediaEngineNotify : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE EventNotify(DWORD event, DWORD_PTR param1, DWORD param2) = 0;
};

struct __declspec(uuid("98a1b0bb-03eb-4935-ae7c-93c1fa0e1c93")) IMFMediaEngine : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetError(IMFMediaError** ppError) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetErrorCode(int error) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetSourceElements(IMFMediaEngineSrcElements* pSrcElements) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetSource(BSTR pUrl) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentSource(BSTR* ppUrl) = 0;
    virtual USHORT STDMETHODCALLTYPE GetNetworkState() = 0;
    virtual int STDMETHODCALLTYPE GetPreload() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPreload(int preload) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetBuffered(IMFMediaTimeRange** ppBuffered) = 0;
    virtual HRESULT STDMETHODCALLTYPE Load() = 0;
    virtual HRESULT STDMETHODCALLTYPE CanPlayType(BSTR type, int* pAnswer) = 0;
    virtual USHORT STDMETHODCALLTYPE GetReadyState() = 0;
    virtual BOOL STDMETHODCALLTYPE IsSeeking() = 0;
    virtual double STDMETHODCALLTYPE GetCurrentTime() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetCurrentTime(double seekTime) = 0;
    virtual double STDMETHODCALLTYPE GetStartTime() = 0;
    virtual double STDMETHODCALLTYPE GetDuration() = 0;
    virtual BOOL STDMETHODCALLTYPE IsPaused() = 0;
    virtual double STDMETHODCALLTYPE GetDefaultPlaybackRate() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultPlaybackRate(double rate) = 0;
    virtual double STDMETHODCALLTYPE GetPlaybackRate() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPlaybackRate(double rate) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPlayed(IMFMediaTimeRange** ppPlayed) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetSeekable(IMFMediaTimeRange** ppSeekable) = 0;
    virtual BOOL STDMETHODCALLTYPE IsEnded() = 0;
    virtual BOOL STDMETHODCALLTYPE GetAutoPlay() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetAutoPlay(BOOL autoPlay) = 0;
    virtual BOOL STDMETHODCALLTYPE GetLoop() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetLoop(BOOL loop) = 0;
    virtual HRESULT STDMETHODCALLTYPE Play() = 0;
    virtual HRESULT STDMETHODCALLTYPE Pause() = 0;
    virtual BOOL STDMETHODCALLTYPE GetMuted() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetMuted(BOOL muted) = 0;
    virtual double STDMETHODCALLTYPE GetVolume() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetVolume(double volume) = 0;
    virtual BOOL STDMETHODCALLTYPE HasVideo() = 0;
    virtual BOOL STDMETHODCALLTYPE HasAudio() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetNativeVideoSize(DWORD* cx, DWORD* cy) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetVideoAspectRatio(DWORD* cx, DWORD* cy) = 0;
    virtual HRESULT STDMETHODCALLTYPE Shutdown() = 0;
    virtual HRESULT STDMETHODCALLTYPE TransferVideoFrame(IUnknown* destination_surface,
                                                         const MFVideoNormalizedRect* source,
                                                         const RECT* destination,
                                                         const MFARGB* border_color) = 0;
    virtual HRESULT STDMETHODCALLTYPE OnVideoStreamTick(LONGLONG* pts) = 0;
};

// The extended interface is used to scale the playback region without resizing the
// render window. Only the first three methods are needed; the layout up to
// UpdateVideoStream must match mfmediaengine.h.
struct __declspec(uuid("83015ead-b1e6-40d0-a98a-37145ffe1ad1")) IMFMediaEngineEx : public IMFMediaEngine
{
    virtual HRESULT STDMETHODCALLTYPE SetSourceFromByteStream(IMFByteStream* byte_stream, BSTR url) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetStatistics(int statistic_id, PROPVARIANT* value) = 0;
    virtual HRESULT STDMETHODCALLTYPE UpdateVideoStream(const MFVideoNormalizedRect* source,
                                                        const RECT* destination,
                                                        const MFARGB* border_color) = 0;
};

struct __declspec(uuid("4D645ACE-26AA-4688-9BE1-DF3516990B93")) IMFMediaEngineClassFactory : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE CreateInstance(DWORD dwFlags, IMFAttributes* pAttr, IMFMediaEngine** ppPlayer) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateTimeRange(IMFMediaTimeRange** ppTimeRange) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateError(IMFMediaError** ppError) = 0;
};

constexpr CLSID CLSID_MFMediaEngineClassFactory = { 0xb44392da, 0x499b, 0x446b, { 0xa4, 0xcb, 0x00, 0x5f, 0xea, 0xd0, 0xe6, 0xd5 } };

// Creation attributes.
constexpr GUID MF_MEDIA_ENGINE_CALLBACK = { 0xc60381b8, 0x83a4, 0x41f8, { 0xa3, 0xd0, 0xde, 0x05, 0x07, 0x68, 0x49, 0xa9 } };
constexpr GUID MF_MEDIA_ENGINE_PLAYBACK_HWND = { 0xd988879b, 0x67c9, 0x4d92, { 0xba, 0xa7, 0x6e, 0xad, 0xd4, 0x46, 0x03, 0x9d } };
constexpr GUID MF_MEDIA_ENGINE_PLAYBACK_VISUAL = { 0x6debd26f, 0x6ab9, 0x4d7e, { 0xb0, 0xee, 0xc6, 0x1a, 0x73, 0xff, 0xad, 0x15 } };
constexpr GUID MF_MEDIA_ENGINE_DXGI_MANAGER = { 0x065702da, 0x1094, 0x486d, { 0x86, 0x17, 0xee, 0x7c, 0xc4, 0xee, 0x46, 0x48 } };
constexpr GUID MF_MEDIA_ENGINE_VIDEO_OUTPUT_FORMAT = { 0x5066893c, 0x8cf9, 0x42bc, { 0x8b, 0x8a, 0x47, 0x22, 0x12, 0xe5, 0x27, 0x26 } };
