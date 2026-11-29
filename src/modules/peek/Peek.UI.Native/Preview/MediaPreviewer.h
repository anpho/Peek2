#pragma once

#include "IPreviewer.h"
#include "MediaControlBar.h"

#include <atomic>
#include <mutex>

class MediaHostWindow;
class VideoComposition;

struct IMFMediaEngine;
struct IMFMediaEngineClassFactory;
struct IMFMediaEngineNotify;

// Plays audio and video with the Media Foundation media engine (MFMediaEngine.dll), the renderer
// that the Windows media player, Photos and the Movies & TV app use. It therefore uses the
// system decoders - including the ones installed as media extensions (H.265/HEVC, AV1, VP9) -
// and the system audio and video renderers.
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

    bool Load(const FileItem& item) override;
    SIZE PreferredSize() const override;

    // The size of the video frame. The window follows it, so that the picture is not
    // shown with black bars around it.
    SIZE ContentSize() const override { return m_size; }

    void Paint(HDC dc, const RECT& client) override;
    COLORREF BackgroundColor() const override { return RGB(0, 0, 0); }
    bool RequiresHost() const override { return !m_audio_only; }
    HWND CreateHost(HWND parent, const RECT& bounds) override;
    void ResizeHost(const RECT& bounds) override;
    void DestroyHost() override;
    void SetFocusToPreview() override;
    void OnSurfaceClick() override;
    void OnPointerHover(bool hovered) override;

    // MediaControlBar::Delegate
    void OnTogglePlayPause() override;
    void OnSeek(double seconds) override;
    void OnSetPlaybackRate(double rate) override;
    double CurrentTime() const override;
    double Duration() const override;
    bool IsPlaying() const override;
    double PlaybackRate() const override;

    // Called by the engine notification object.
    void OnEngineEvent(DWORD event, DWORD_PTR param1);

    // Called on the main thread when the first frame was rendered.
    void OnFirstFrameReady();

    // Draws the picture of the video, which is shown until the engine has rendered
    // the first frame.
    void PaintPlaceholder(HDC dc, const RECT& client);

    // The message that tells the render window that the first frame is ready.
    static constexpr UINT FirstFrameMessage() { return WM_APP + 0x2A; }

    // Media engine events are delivered on the engine thread. They are posted to a
    // message-only window so that they are handled on the UI thread that owns the
    // previewer.
    static constexpr UINT EngineEventMessage() { return WM_APP + 0x2B; }

private:
    class EngineNotify;

    bool StartEngine(HWND video_window, IUnknown* playback_visual);
    void StopEngine();
    void Play();
    void Pause();
    void PaintAudioCard(HDC dc, const RECT& client);
    void CreateControlBar(HWND parent);
    bool ApplyVideoRect(const RECT& client);
    void UpdateVideoSizeFromEngine();

    std::filesystem::path m_path;
    std::wstring m_name;
    bool m_auto_play = true;
    bool m_audio_only = false;
    bool m_mf_started = false;
    std::atomic_bool m_playing{ false };
    bool m_failed = false;
    double m_rate = 1.0;
    SIZE m_size{ 560, 220 };

    // The bounds the render window should get. They are applied as soon as the engine has
    // rendered its first frame, because resizing the window while the engine creates its
    // surface leads to a crash.
    RECT m_pending_bounds{};
    bool m_has_pending_bounds = false;

    // The last bounds the playback surface was asked to use.
    RECT m_bounds{};

    // The icon of the file, shown while the engine starts.
    HICON m_icon = nullptr;

    std::unique_ptr<MediaHostWindow> m_host_window;
    std::unique_ptr<VideoComposition> m_composition;
    std::unique_ptr<MediaControlBar> m_control_bar;
    HWND m_host = nullptr;
    HWND m_parent = nullptr;

    CComPtr<IMFMediaEngine> m_engine;
    CComPtr<IMFMediaEngineClassFactory> m_factory;
    CComPtr<IMFMediaEngineNotify> m_notify;

    std::mutex m_state_mutex;
    std::atomic_bool m_first_frame{ false };
    bool m_using_composition = false;
};
