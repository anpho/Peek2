#pragma once

#include <atlbase.h>
#include <atlwin.h>

#include <atlctrls.h>

#include <functional>
#include <string>
#include <vector>

// Floating strip of actions that a standard Windows title bar cannot host.
//
// The preview window keeps the native caption for the file name, drag, snap and the
// system buttons. Open-with, pin and rotate live in this child window instead, just
// below the caption in the top-right corner of the preview area.
class ActionToolbar : public CWindowImpl<ActionToolbar>
{
public:
    enum class Part
    {
        None,
        OpenWith,
        Pin,
        RotateLeft,
        RotateRight,
    };

    struct State
    {
        bool open_with = false;
        bool can_rotate = false;
        bool pinned = false;
        bool dark = false;
        std::wstring open_with_text;
    };

    DECLARE_WND_CLASS_EX(L"Peek.ActionToolbar", 0, NULL_BRUSH)

    BEGIN_MSG_MAP(ActionToolbar)
        MSG_WM_PAINT(OnPaint)
        MSG_WM_ERASEBKGND(OnEraseBackground)
        MSG_WM_LBUTTONDOWN(OnLButtonDown)
        MSG_WM_MOUSEMOVE(OnMouseMove)
        MSG_WM_MOUSELEAVE(OnMouseLeave)
    END_MSG_MAP()

    ~ActionToolbar();

    bool Create(HWND parent);
    void SetCallback(std::function<void(Part)> callback);
    void SetActivityCallback(std::function<void()> callback);
    void SetState(const State& state);
    void Layout();
    void Show(bool show);

private:
    struct Slot
    {
        Part part = Part::None;
        RECT rect{};
    };

    void EnsureFont();
    void OnPaint(HDC dc);
    BOOL OnEraseBackground(HDC);
    void OnLButtonDown(UINT flags, CPoint point);
    void OnMouseMove(UINT flags, CPoint point);
    void OnMouseLeave();
    void RebuildTooltips();
    std::wstring TooltipText(Part part) const;

    Part HitTest(POINT point) const;
    int Scale(int value) const;

    State m_state;
    std::function<void(Part)> m_callback;
    std::function<void()> m_activity_callback;
    std::vector<Slot> m_slots;
    CToolTipCtrl m_tooltip;
    HFONT m_glyph_font = nullptr;
    UINT m_dpi = 96;
    Part m_hot = Part::None;
    bool m_tracking_mouse = false;
};
