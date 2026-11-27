#pragma once

#include "IPreviewer.h"

#include <mfidl.h>

class MediaHostWindow;

// Plays audio and video through Media Foundation: a media session drives an EVR video
// renderer (or the SAR for audio-only files). No legacy Windows Media Player components
// are involved.
class MediaPreviewer : public IPreviewer
{
public:
    MediaPreviewer();
    ~MediaPreviewer() override;

    static bool IsSupported(const FileItem& item);

    void SetAutoPlay(bool auto_play) { m_auto_play = auto_play; }

    bool Load(const FileItem& item) override;
    SIZE PreferredSize() const override;
    void Paint(HDC dc, const RECT& client) override;
    bool RequiresHost() const override { return !m_audio_only; }
    HWND CreateHost(HWND parent, const RECT& bounds) override;
    void ResizeHost(const RECT& bounds) override;
    void DestroyHost() override;
    void SetFocusToPreview() override;
    void OnSurfaceClick() override;

private:
    bool StartSession(HWND video_window);
    void StopSession();
    void PumpEvents(std::stop_token token);
    void TogglePlayback();
    void PaintAudioCard(HDC dc, const RECT& client);

    std::filesystem::path m_path;
    std::wstring m_name;
    bool m_audio_only = false;
    bool m_auto_play = true;
    bool m_playing = false;
    bool m_mf_started = false;
    SIZE m_size{ 960, 540 };

    std::unique_ptr<MediaHostWindow> m_host_window;
    HWND m_host = nullptr;

    CComPtr<IMFMediaSession> m_session;
    CComPtr<IMFSimpleAudioVolume> m_volume;
    std::jthread m_event_thread;
};
