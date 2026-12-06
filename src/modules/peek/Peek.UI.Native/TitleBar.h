#pragma once

#include <windows.h>

#include <string>
#include <vector>

// The title bar of the preview window, drawn by the window itself.
//
// The desktop window manager paints the caption of a standard window and ignores whatever
// an application draws into the non-client area, so the extra actions cannot live there.
// The window therefore keeps its frame - dragging, resizing, the snap layouts and the
// system menu keep working - but the caption is part of the client area and painted here.
class TitleBar
{
public:
    enum class Part
    {
        None,
        Title,
        OpenWith,
        Pin,
        RotateLeft,
        RotateRight,
        Minimize,
        Maximize,
        Close,
    };

    struct State
    {
        bool open_with = false;
        bool can_rotate = false;
        bool pinned = false;
        bool maximized = false;
        bool active = true;
    };

    TitleBar() = default;
    ~TitleBar();
    TitleBar(const TitleBar&) = delete;
    TitleBar& operator=(const TitleBar&) = delete;

    void SetState(HWND window, const State& state);
    void SetDarkMode(HWND window, bool dark);

    // Height of the strip, in pixels of the window's monitor.
    int Height(HWND window) const;

    void Layout(HWND window, int width);
    void Paint(HWND window, HDC dc, const std::wstring& title);

    Part HitTest(POINT client_point) const;
    void SetHot(HWND window, Part part);
    Part Hot() const { return m_hot; }

    const RECT& Strip() const { return m_strip; }

private:
    struct Slot
    {
        Part part = Part::None;
        RECT rect{};
    };

    void EnsureFonts(HWND window);
    int Scale(int value) const;

    HWND m_window = nullptr;
    UINT m_dpi = 96;
    State m_state;
    bool m_dark = false;
    Part m_hot = Part::None;
    RECT m_strip{};
    RECT m_title{};
    std::vector<Slot> m_slots;
    HFONT m_text_font = nullptr;
    HFONT m_glyph_font = nullptr;
};
