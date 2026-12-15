#pragma once

#include "IPreviewer.h"
#include "MediaControlBar.h"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

class VideoFrameSurface;

struct IMFMediaEngine;
struct IMFMediaEngineClassFactory;
struct IMFMediaEngineNotify;

// Plays audio and video with the Media Foundation media engine (MFMediaEngine.dll), the renderer
// that the Windows media player, Photos and the Movies & TV app use. It therefore uses the
// system decoders - including the ones installed as media extensions (H.265/HEVC, AV1, VP9) -
// and the system audio and video renderers.
//
// The engine runs in frame-server mode: it decodes into a WIC bitmap that is drawn on the
// preview surface itself. The picture therefore always matches the client area - resizing,
// maximising and restoring the window scale the video with it.
//
// While the pointer rests on the preview a floating control bar shows up above the video with a
// play/pause button, the playback speed and a seek bar.
class MediaPreviewer : public IPreviewer, public MediaControlBar::Delegate
{
public:
    MediaPreviewer();
    ~MediaPreviewer() override;

    static bool IsSupported(const FileItem& item);

    void SetAutoPlay(bool auto_play) { m_auto_play = auto_play; }

    // Called by the host when the available window actions change.
    void SetActions(bool open_with,
                    bool pinned,
                    const std::wstring& open_with_text,
                    const std::wstring& info_text);

    // Set by the host so the media bar can invoke window actions.
    void SetActionCallback(std::function<void(int)> callback) { m_action_callback = std::move(callback); }

    bool Load(const FileItem& item) override;
    SIZE PreferredSize() const override;

    // The size of the video frame. The window follows it, so that the picture is not
    // shown with black bars around it.
    //
    // A sound file has no picture, so it reports no content size: the window then keeps
    // the size the preview asks for instead of being enlarged to the smallest usable
    // preview, which would turn a small card into a mostly empty window.
    SIZE ContentSize() const override { return m_audio_only ? SIZE{ 0, 0 } : m_size; }

    void Paint(HDC dc, const RECT& client) override;
    COLORREF BackgroundColor() const override { return m_audio_only ? RGB(255, 255, 255) : RGB(0, 0, 0); }
    HWND CreateHost(HWND parent, const RECT& bounds) override;
    void ResizeHost(const RECT& bounds) override;
    void DestroyHost() override;
    void OnSurfaceClick() override;
    void OnSurfaceClickAt(POINT point) override;
    void OnPointerHover(bool hovered) override;

    // Drives the playback: pulls a frame from the engine and updates the hosting surface.
    // Sound files tick as well, so that the cover art can be picked up from the worker
    // thread that asks the Shell for it.
    bool WantsAnimation() const override { return true; }
    void OnAnimationTick() override;

    // MediaControlBar::Delegate
    void OnTogglePlayPause() override;
    void OnSeek(double seconds) override;
    void OnSetPlaybackRate(double rate) override;
    void OnOpenWith() override;
    void OnTogglePin() override;
    double CurrentTime() const override;
    double Duration() const override;
    bool IsPlaying() const override;
    double PlaybackRate() const override;

    // Called by the engine notification object.
    void OnEngineEvent(DWORD event, DWORD_PTR param1);

    // Draws the picture of the video, which is shown until the engine has rendered
    // the first frame.
    void PaintPlaceholder(HDC dc, const RECT& client);

    // Media engine events are delivered on the engine thread. They are posted to a
    // message-only window so that they are handled on the UI thread that owns the
    // previewer.
    static constexpr UINT EngineEventMessage() { return WM_APP + 0x2B; }

private:
    class EngineNotify;

    std::function<void(int)> m_action_callback;

    bool StartEngine();
    void StopEngine();
    void Play();
    void Pause();
    void PaintAudioCard(HDC dc, const RECT& client);
    void PaintAudioCover(HDC dc, const RECT& cover, int glyph_size);
    void PaintLoading(HDC dc, const RECT& client);
    // Reads the video codec from the Shell property store as a FourCC string
    // (e.g. "HEVC", "AV01"). Empty when the Shell does not report one.
    std::wstring ReadCodecFourCC() const;
    // Maps a FourCC to a codec name and the Store URI of its decoder extension.
    // The returned URI is empty for codecs without a known extension.
    struct CodecHelp
    {
        std::wstring name;
        std::wstring store_uri;
    };
    static CodecHelp CodecHelpFor(const std::wstring& fourcc);
    void LoadCover(SIZE requested);
    void CollectCover();
    void ReleaseCover();
    void CreateControlBar(HWND parent);
    void UpdateVideoSizeFromEngine();
    void InvalidateSurface();

    std::filesystem::path m_path;
    std::wstring m_name;

    // The tags of a sound file. The title falls back to the file name, the artist and
    // the album stay empty when the file carries no tags.
    std::wstring m_title;
    std::wstring m_artist;
    std::wstring m_album;

    bool m_auto_play = true;
    bool m_audio_only = false;
    bool m_mf_started = false;
    std::atomic_bool m_playing{ false };
    bool m_failed = false;
    double m_rate = 1.0;
    SIZE m_size{ 960, 540 };

    // Codec of the loaded video, used to explain a decoder failure and to
    // offer the matching Microsoft Store extension.
    std::wstring m_codec_fourcc;
    CodecHelp m_codec_help;
    RECT m_link_rect{};      // client coordinates of the download link
    bool m_link_visible = false;

    // The client area the video is drawn into.
    RECT m_bounds{};
    bool m_force_redraw = true;

    // The Shell thumbnail of the file, shown while the engine starts. Kept as an
    // HBITMAP so it can be produced on a worker thread and drawn on the UI thread.
    HBITMAP m_cover = nullptr;
    int m_cover_width = 0;
    int m_cover_height = 0;
    ULONGLONG m_spinner_tick = 0;
    std::thread m_cover_thread;
    std::atomic_bool m_cover_done{ false };
    HBITMAP m_pending_cover = nullptr;
    int m_pending_width = 0;
    int m_pending_height = 0;

    std::unique_ptr<VideoFrameSurface> m_surface;
    std::unique_ptr<MediaControlBar> m_control_bar;
    HWND m_parent = nullptr;

    CComPtr<IMFMediaEngine> m_engine;
    CComPtr<IMFMediaEngineClassFactory> m_factory;
    CComPtr<IMFMediaEngineNotify> m_notify;

    std::atomic_bool m_first_frame{ false };

#ifdef _DEBUG
    // Timing origin for startup diagnostics (PEEK_TRACE_TIMING, Debug only).
    ULONGLONG m_start_tick = 0;
#endif
};
