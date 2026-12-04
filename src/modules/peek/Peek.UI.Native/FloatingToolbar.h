#pragma once

#include "Model/FileItem.h"

#include <string>
#include <vector>

// The floating toolbar of the preview window.
//
// The preview window has no title bar: the actions that used to live in the title bar (open
// with, pin, minimize, maximize and close) are shown in this bar instead. The bar floats above
// the preview, shows up when the pointer moves and hides itself again when the pointer rests.
//
// The name of the previewed file is shown next to the buttons and doubles as the drag handle
// of the window, because a window without a title bar cannot be moved otherwise.
//
// The preview is rendered by the media engine through DirectComposition, which DWM always
// composites on top of the GDI content of the preview window. A child window would therefore
// be hidden behind the picture, which is why the toolbar lives in its own (owned, non
// activating) window.
class FloatingToolbar : public CWindowImpl<FloatingToolbar>
{
public:
    // Implemented by the owner of the toolbar (the preview window). It reports the state of
    // the window and receives the user actions.
    class Delegate
    {
    public:
        virtual ~Delegate() = default;

        virtual void OnToolbarOpenWith() = 0;
        virtual void OnToolbarTogglePin() = 0;
        virtual void OnToolbarMinimize() = 0;
        virtual void OnToolbarToggleMaximize() = 0;
        virtual void OnToolbarClose() = 0;

        // Documents made of pages can be rotated; other previews hide the buttons.
        virtual bool CanRotate() const = 0;
        virtual void OnToolbarRotate(int steps) = 0;

        virtual bool IsPinned() const = 0;
        virtual bool IsWindowMaximized() const = 0;

        // The name of the application that opens the file, empty when there is none.
        virtual std::wstring OpenWithAppName() const = 0;
    };

    DECLARE_WND_CLASS_EX(L"Peek.FloatingToolbar", CS_HREDRAW | CS_VREDRAW, NULL_BRUSH)

    FloatingToolbar() = default;
    ~FloatingToolbar() override;

    // owner: the window the toolbar belongs to (it is kept above that window)
    // anchor: the window whose client area the toolbar floats over
    BOOL Create(HWND owner, HWND anchor, Delegate* delegate);

    void SetItem(const FileItem* item, size_t index, size_t count);
    void SetPinned(bool pinned);
    void SetMaximized(bool maximized);

    // Shows the toolbar and restarts the idle timer.
    void Show();

    // Hides the toolbar.
    void Hide();

    // Hides the toolbar shortly after the pointer left the preview, so that moving the
    // pointer from the preview onto the toolbar does not make it flicker.
    void ScheduleHide();

    bool IsVisible() const { return m_visible; }

    // Forgets the part the pointer is on, for example after the toolbar was hidden.
    void ResetHotPart();

    // Recomputes the size and the position of the toolbar.
    void Layout();

    BEGIN_MSG_MAP(FloatingToolbar)
        MSG_WM_CREATE(OnCreate)
        MSG_WM_DESTROY(OnDestroy)
        MSG_WM_ERASEBKGND(OnEraseBackground)
        MSG_WM_TIMER(OnTimer)
        MSG_WM_MOUSEMOVE(OnMouseMove)
        MSG_WM_MOUSELEAVE(OnMouseLeave)
        MSG_WM_LBUTTONDOWN(OnLButtonDown)
        MSG_WM_LBUTTONDBLCLK(OnLButtonDoubleClick)
        MSG_WM_LBUTTONUP(OnLButtonUp)
        MSG_WM_SETCURSOR(OnSetCursor)
        MSG_WM_MOUSEACTIVATE(OnMouseActivate)
    END_MSG_MAP()

private:
    enum class Part
    {
        None,
        Caption,
        OpenWith,
        Pin,
        Minimize,
        Maximize,
        RotateLeft,
        RotateRight,
        Close,
    };

    int Scale(int value) const;

    Part HitTest(POINT point) const;
    void UpdateHotPart(POINT point);
    void UpdateTooltips();
    void ShowTooltip(Part part);
    RECT PartRect(Part part) const;

    void PaintBackground(HDC dc);
    void PaintCaption(HDC dc);
    void PaintButtons(HDC dc);
    void PaintButton(HDC dc, const RECT& rect, wchar_t glyph, COLORREF color, bool hot, COLORREF hover_color);

    void Render();
    void ApplyAlphaMask();
    bool EnsureSurface(int width, int height);
    void ReleaseSurface();

    int OnCreate(LPCREATESTRUCT);
    void OnDestroy();
    BOOL OnEraseBackground(HDC);
    void OnTimer(UINT_PTR);
    void OnMouseMove(UINT, CPoint);
    void OnMouseLeave();
    void OnLButtonDown(UINT, CPoint);
    void OnLButtonDoubleClick(UINT, CPoint);
    void OnLButtonUp(UINT, CPoint);
    BOOL OnSetCursor(HWND, UINT, UINT);
    LRESULT OnMouseActivate(HWND, UINT, UINT);

    Delegate* m_delegate = nullptr;
    HWND m_owner = nullptr;
    HWND m_anchor = nullptr;
    HWND m_tooltip = nullptr;
    bool m_visible = false;
    bool m_mouse_tracked = false;
    Part m_hot = Part::None;

    std::wstring m_name;
    std::wstring m_app_name;
    std::wstring m_tooltip_text;
    std::vector<std::wstring> m_tooltips;
    size_t m_index = 0;
    size_t m_count = 0;
    bool m_pinned = false;
    bool m_maximized = false;
    UINT m_dpi = 96;

    // Off screen surface the toolbar is drawn into. It is handed to UpdateLayeredWindow,
    // which gives the toolbar a per pixel alpha and rounded corners.
    HDC m_surface_dc = nullptr;
    HBITMAP m_surface_bitmap = nullptr;
    HGDIOBJ m_surface_old_bitmap = nullptr;
    void* m_surface_bits = nullptr;
    int m_surface_width = 0;
    int m_surface_height = 0;

    RECT m_caption{};
    RECT m_open_with{};
    RECT m_pin{};
    RECT m_minimize{};
    RECT m_maximize{};
    RECT m_rotate_left{};
    RECT m_rotate_right{};
    RECT m_close{};
};
