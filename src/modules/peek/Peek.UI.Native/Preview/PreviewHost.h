#pragma once

#include "IPreviewer.h"

#include <functional>
#include <string>

class PreviewHost : public CWindowImpl<PreviewHost>
{
public:
    // Implemented by the owner of the preview host. It is told when the pointer enters or
    // leaves the preview, so that the floating toolbar can show itself.
    class Delegate
    {
    public:
        virtual ~Delegate() = default;

        virtual void OnPointerHover(bool hovered) = 0;

        // Actions that live inside a previewer's own controls (the media bar).
        virtual void OnPreviewAction(int action) = 0;

        // The previewer learned the size of its content after the window was shown
        // (for example a video whose metadata was read from the stream).
        virtual void OnPreviewSizeChanged() = 0;
    };

    DECLARE_WND_CLASS_EX(L"Peek.PreviewHost", CS_HREDRAW | CS_VREDRAW, COLOR_WINDOW)

    BOOL PreTranslateMessage(MSG*) { return FALSE; }

    void SetDelegate(Delegate* delegate) { m_delegate = delegate; }
    void SetItem(const FileItem& item);
    void Clear();
    void SetMediaAutoPlay(bool auto_play) { m_auto_play_media = auto_play; }

    // Lets the window update the action buttons hosted by a previewer.
    void SetPreviewActions(bool open_with,
                           bool pinned,
                           const std::wstring& open_with_text,
                           const std::wstring& info_text);
    void SetPreviewActionCallback(std::function<void(int)> callback);
    bool HasMediaPreviewer() const;
    bool WantsFixedSizeWindow() const { return m_previewer && m_previewer->WantsFixedSizeWindow(); }

    // The resolution the preview is rendered at.
    void SetDpi(UINT dpi);

    // Font used by the plain text previewer. An empty family selects the
    // system UI font.
    void SetTextFont(const std::wstring& family, int size);
    void SetHighlightTheme(int theme) { m_highlight_theme = theme; }

    const FileItem* CurrentItem() const { return m_item ? &*m_item : nullptr; }

    // The size of the client area the preview would like to have. The preview fits its
    // content into the given area, so that the content fills the area completely.
    SIZE FitToArea(SIZE available) const;

    // Posted by a previewer when the natural size of its content becomes known.
    static constexpr UINT SizeChangedMessage() { return WM_APP + 0x2C; }

    // Documents can be rotated in 90 degree steps.
    bool CanRotate() const { return m_previewer && m_previewer->CanRotate(); }
    int Rotation() const { return m_previewer ? m_previewer->Rotation() : 0; }
    bool Rotate(int steps)
    {
        if (!m_previewer || !m_previewer->Rotate(steps))
        {
            return false;
        }

        Invalidate(FALSE);
        return true;
    }

    BEGIN_MSG_MAP(PreviewHost)
        MSG_WM_CREATE(OnCreate)
        MSG_WM_DESTROY(OnDestroy)
        MSG_WM_ERASEBKGND(OnEraseBackground)
        MSG_WM_PAINT(OnPaint)
        MSG_WM_SIZE(OnSize)
        MSG_WM_KEYDOWN(OnKeyDown)
        MSG_WM_LBUTTONDOWN(OnLButtonDown)
        MSG_WM_LBUTTONUP(OnLButtonUp)
        MSG_WM_MOUSEMOVE(OnMouseMove)
        MSG_WM_MOUSELEAVE(OnMouseLeave)
        MSG_WM_CAPTURECHANGED(OnCaptureChanged)
        MSG_WM_MOUSEWHEEL(OnMouseWheel)
        MSG_WM_CONTEXTMENU(OnContextMenu)
        MSG_WM_TIMER(OnTimer)
        MESSAGE_HANDLER(WM_VSCROLL, OnVScroll)
        MESSAGE_HANDLER(SizeChangedMessage(), OnSizeChanged)
        MESSAGE_HANDLER(PreviewRenderCompletedMessage(), OnRenderCompleted)
    END_MSG_MAP()

private:
    // Drives video playback: the media previewer pulls a frame on every tick and asks
    // for a repaint when it has one.
    static constexpr UINT_PTR kAnimationTimerId = 2;
    static constexpr UINT kAnimationIntervalMs = 16;

    // Fades the overlay scroll bar out after the pointer leaves it.
    static constexpr UINT_PTR kScrollbarTimerId = 3;
    static constexpr UINT kScrollbarHideDelayMs = 900;

    Delegate* m_delegate = nullptr;
    std::optional<FileItem> m_item;
    std::unique_ptr<IPreviewer> m_previewer;
    HWND m_host = nullptr;
    bool m_auto_play_media = true;
    std::wstring m_text_font_family;
    int m_text_font_size = 16;
    int m_highlight_theme = 0;
    bool m_mouse_tracked = false;
    bool m_dragging = false;
    UINT m_dpi = 96;

    // Overlay scroll bar state (drawn by the host, styled like Windows 11).
    bool m_has_scrollbar = false;
    bool m_scrollbar_visible = false;
    bool m_scrollbar_hot = false;
    bool m_scrollbar_dragging = false;
    int m_scroll_pos = 0;
    int m_scroll_page = 0;
    int m_scroll_max = 0;
    RECT m_scrollbar_rect{};
    RECT m_scroll_thumb{};
    POINT m_scroll_drag_origin{};
    int m_scroll_drag_start = 0;

    // Offscreen surface the preview is drawn on. The finished frame is copied over the
    // window in one step, so that the window keeps showing the previous frame while a
    // page is rendered or a picture is scaled.
    HDC m_buffer_dc = nullptr;
    HBITMAP m_buffer = nullptr;
    HGDIOBJ m_buffer_old = nullptr;
    int m_buffer_width = 0;
    int m_buffer_height = 0;

    int OnCreate(LPCREATESTRUCT);
    void OnDestroy();
    BOOL OnEraseBackground(HDC);
    void OnPaint(HDC);
    void OnSize(UINT, CSize);
    void OnKeyDown(UINT, UINT, UINT);
    void OnLButtonDown(UINT, CPoint);
    void OnLButtonUp(UINT, CPoint);
    void OnMouseMove(UINT, CPoint);
    void OnMouseLeave();
    void OnCaptureChanged(HWND);
    BOOL OnMouseWheel(UINT, short, CPoint);
    void OnContextMenu(HWND, CPoint);
    void OnTimer(UINT_PTR);
    LRESULT OnSizeChanged(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnVScroll(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnRenderCompleted(UINT, WPARAM, LPARAM, BOOL&);

    void CreatePreviewer();
    void DestroyPreviewer();
    void SyncHostScrollbar();
    void DrawScrollbar(HDC dc, const RECT& client);
    bool HitScrollbarThumb(POINT point) const;
    bool InScrollbarTrack(POINT point) const;
    void ScrollbarTrackTo(POINT point);
    void ShowScrollbarOverlay();
    void ScheduleScrollbarHide();
    void SetPreviewer(std::unique_ptr<IPreviewer> previewer);
    void UpdateAnimationTimer();
    bool EnsureBuffer(int width, int height);
    void ReleaseBuffer();
};
