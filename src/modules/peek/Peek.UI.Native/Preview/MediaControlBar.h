#pragma once

#include <atlctrls.h>

#include <string>
#include <vector>

// Floating playback controls for the media preview.
//
// The bar is a separate top level window that floats above the preview: a play/pause button,
// the current position and the duration, a seek bar and a playback speed selector. It appears
// when the pointer enters the preview and hides again when the pointer leaves it.
//
// The video is rendered by the media engine through DirectComposition, so DWM always composites
// it on top of the GDI content of the preview window. A child window would therefore be hidden
// behind the picture, which is why the controls live in their own (owned, non activating) window.
class MediaControlBar : public CWindowImpl<MediaControlBar>
{
public:
    // Implemented by the owner of the bar (the media previewer). It reports the playback state
    // and receives the user actions.
    class Delegate
    {
    public:
        virtual ~Delegate() = default;

        virtual void OnTogglePlayPause() = 0;
        virtual void OnSeek(double seconds) = 0;
        virtual void OnSetPlaybackRate(double rate) = 0;
        virtual void OnOpenWith() = 0;
        virtual void OnTogglePin() = 0;

        virtual double CurrentTime() const = 0;
        virtual double Duration() const = 0;
        virtual bool IsPlaying() const = 0;
        virtual double PlaybackRate() const = 0;
    };

    DECLARE_WND_CLASS_EX(L"Peek.MediaControlBar", CS_HREDRAW | CS_VREDRAW, NULL_BRUSH)

    MediaControlBar() = default;
    ~MediaControlBar() override;

    // owner: the window the bar belongs to (it is kept above that window)
    // anchor: the window whose client area the bar floats over
    BOOL Create(HWND owner, HWND anchor, Delegate* delegate);

    // Moves the bar to the bottom of the anchor window and redraws it.
    void Layout();

    // Extra actions shown to the right of the playback controls. info_text is the
    // multi-line property description used by the rightmost "i" button tooltip.
    void SetActions(bool open_with,
                    bool pinned,
                    const std::wstring& open_with_text,
                    const std::wstring& info_text);

    void Show();
    void Hide();

    // Hides the bar shortly after the pointer left the preview, so that moving the pointer
    // from the video onto the bar does not make it flicker.
    void ScheduleHide();

    bool IsVisible() const { return m_visible; }

    BEGIN_MSG_MAP(MediaControlBar)
        MSG_WM_CREATE(OnCreate)
        MSG_WM_ERASEBKGND(OnEraseBackground)
        MSG_WM_LBUTTONDOWN(OnLButtonDown)
        MSG_WM_LBUTTONUP(OnLButtonUp)
        MSG_WM_MOUSEMOVE(OnMouseMove)
        MSG_WM_MOUSELEAVE(OnMouseLeave)
        MSG_WM_CAPTURECHANGED(OnCaptureChanged)
        MSG_WM_TIMER(OnTimer)
        MSG_WM_SETCURSOR(OnSetCursor)
        MSG_WM_MOUSEACTIVATE(OnMouseActivate)
    END_MSG_MAP()

private:
    enum class Part
    {
        None,
        PlayPause,
        Progress,
        Speed,
        OpenWith,
        Pin,
        Info,
    };

    int Scale(int value) const;

    Part HitTest(POINT point) const;
    void UpdateHotPart(POINT point);

    void PaintBackground(HDC dc);
    void PaintPlayPause(HDC dc);
    void PaintTime(HDC dc);
    void PaintProgress(HDC dc);
    void PaintSpeed(HDC dc);
    void PaintActions(HDC dc);

    void Render();
    void ApplyAlphaMask();
    bool EnsureSurface(int width, int height);
    void ReleaseSurface();

    void UpdateState();
    void ShowSpeedMenu();
    void SeekToPoint(POINT point);
    void RebuildTooltips();
    void UpdateTooltips();
    std::wstring TooltipText(Part part) const;

    int OnCreate(LPCREATESTRUCT);
    BOOL OnEraseBackground(HDC);
    void OnLButtonDown(UINT, CPoint);
    void OnLButtonUp(UINT, CPoint);
    void OnMouseMove(UINT, CPoint);
    void OnMouseLeave();
    void OnCaptureChanged(HWND);
    void OnTimer(UINT_PTR);
    BOOL OnSetCursor(HWND, UINT, UINT);
    LRESULT OnMouseActivate(HWND, UINT, UINT);

    Delegate* m_delegate = nullptr;
    HWND m_owner = nullptr;
    HWND m_anchor = nullptr;
    bool m_visible = false;
    bool m_dragging = false;
    bool m_mouse_tracked = false;
    Part m_hot = Part::None;
    Part m_pressed = Part::None;

    double m_position = 0.0;
    double m_duration = 0.0;
    double m_rate = 1.0;
    bool m_playing = false;
    bool m_open_with = false;
    bool m_pinned = false;
    std::wstring m_open_with_text;
    std::wstring m_info_text;
    CToolTipCtrl m_tooltip;
    // Owns the buffers handed to TTM_ADDTOOL until the tools are rebuilt.
    std::vector<std::vector<wchar_t>> m_tooltip_texts;
    UINT m_dpi = 96;

    // Off screen surface the bar is drawn into. It is handed to UpdateLayeredWindow, which
    // gives the bar a per pixel alpha and rounded corners.
    HDC m_surface_dc = nullptr;
    HBITMAP m_surface_bitmap = nullptr;
    HGDIOBJ m_surface_old_bitmap = nullptr;
    void* m_surface_bits = nullptr;
    int m_surface_width = 0;
    int m_surface_height = 0;
    int m_tooltip_width = 0;
    int m_tooltip_height = 0;

    RECT m_play_rect{};
    RECT m_time_rect{};
    RECT m_progress_rect{};
    RECT m_speed_rect{};
    RECT m_open_with_rect{};
    RECT m_pin_rect{};
    RECT m_info_rect{};
};
