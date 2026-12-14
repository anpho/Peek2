#include "pch.h"
#include "ActionToolbar.h"
#include "Localization.h"

namespace
{
    constexpr int kButtonSize = 32;
    constexpr int kGap = 2;
    constexpr int kPadding = 5;
    constexpr int kMargin = 12;
    constexpr int kGlyphSize = 10;

    // Same palette and rounded shape as MediaControlBar, so both floating controls
    // look like parts of one UI.
    constexpr COLORREF kBarColor = RGB(26, 26, 30);
    constexpr COLORREF kBorderColor = RGB(72, 72, 82);
    constexpr COLORREF kTextColor = RGB(238, 238, 242);
    constexpr COLORREF kHoverColor = RGB(64, 64, 72);

    int CALLBACK CollectFont(const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM lparam)
    {
        *reinterpret_cast<bool*>(lparam) = true;
        return 0;
    }

    bool HasFontFace(const wchar_t* face)
    {
        HDC dc = GetDC(nullptr);
        if (!dc)
        {
            return false;
        }

        LOGFONTW query{};
        query.lfCharSet = DEFAULT_CHARSET;
        wcscpy_s(query.lfFaceName, face);

        bool found = false;
        EnumFontFamiliesExW(dc, &query, CollectFont, reinterpret_cast<LPARAM>(&found), 0);
        ReleaseDC(nullptr, dc);
        return found;
    }

    const wchar_t* GlyphFace()
    {
        static const wchar_t* face =
            HasFontFace(L"Segoe Fluent Icons") ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets";
        return face;
    }

    wchar_t GlyphFor(ActionToolbar::Part part, bool pinned)
    {
        switch (part)
        {
        case ActionToolbar::Part::OpenWith:
            return L'\xE8E5';
        case ActionToolbar::Part::Pin:
            return pinned ? L'\xE77A' : L'\xE718';
        // The Segoe glyphs render opposite to their names, so they are swapped here.
        case ActionToolbar::Part::RotateLeft:
            return L'\xE80C';
        case ActionToolbar::Part::RotateRight:
            return L'\xE80D';
        default:
            return L' ';
        }
    }
}

ActionToolbar::~ActionToolbar()
{
    if (m_tooltip.IsWindow())
    {
        m_tooltip.DestroyWindow();
    }
    if (m_glyph_font)
    {
        DeleteObject(m_glyph_font);
    }
    if (m_info_font)
    {
        DeleteObject(m_info_font);
    }
}

bool ActionToolbar::Create(HWND parent)
{
    RECT initial{ 0, 0, 0, 0 };
    if (!CWindowImpl<ActionToolbar>::Create(parent,
                                            initial,
                                            nullptr,
                                            WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
                                            0))
    {
        return false;
    }

    const UINT dpi = GetDpiForWindow(m_hWnd);
    m_dpi = dpi == 0 ? 96 : dpi;

    m_tooltip.Create(m_hWnd,
                     nullptr,
                     nullptr,
                     TTS_NOPREFIX | TTS_ALWAYSTIP,
                     WS_EX_TOPMOST);
    m_tooltip.SetDelayTime(TTDT_INITIAL, 350);
    // The info tip holds a path and several property lines; a narrow limit would wrap
    // every value onto its own line and make the tip unreasonably tall.
    m_tooltip.SetMaxTipWidth(Scale(460));
    return true;
}

void ActionToolbar::SetCallback(std::function<void(Part)> callback)
{
    m_callback = std::move(callback);
}

void ActionToolbar::SetActivityCallback(std::function<void()> callback)
{
    m_activity_callback = std::move(callback);
}

void ActionToolbar::Show(bool show)
{
    if (IsWindow())
    {
        ShowWindow(show ? SW_SHOWNOACTIVATE : SW_HIDE);
    }
    if (!show)
    {
        m_pointer_over = false;
    }
}

int ActionToolbar::Scale(int value) const
{
    return MulDiv(value, static_cast<int>(m_dpi), 96);
}

void ActionToolbar::EnsureFont()
{
    const UINT dpi = GetDpiForWindow(m_hWnd);
    m_dpi = dpi == 0 ? 96 : dpi;
    if (m_glyph_font)
    {
        return;
    }

    m_glyph_font = CreateFontW(-Scale(kGlyphSize),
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
                               ANTIALIASED_QUALITY,
                               DEFAULT_PITCH | FF_DONTCARE,
                               GlyphFace());

    // A literal "i" is used for the info button: the icon font has no guarantee that a
    // given code point stays the same across the Segoe MDL2/Fluent generations.
    m_info_font = CreateFontW(-Scale(13),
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
}

void ActionToolbar::SetState(const State& state)
{
    const bool changed = state.open_with != m_state.open_with ||
                         state.can_rotate != m_state.can_rotate ||
                         state.pinned != m_state.pinned ||
                         state.dark != m_state.dark ||
                         state.open_with_text != m_state.open_with_text ||
                         state.info_text != m_state.info_text;
    m_state = state;
    if (!IsWindow() || !changed)
    {
        return;
    }

    Layout();
    InvalidateRect(nullptr, FALSE);
}

void ActionToolbar::Layout()
{
    if (!IsWindow())
    {
        return;
    }

    EnsureFont();

    HWND parent = GetParent();
    RECT parent_client{};
    if (!parent || !::GetClientRect(parent, &parent_client))
    {
        parent_client = { 0, 0, 800, 600 };
    }

    m_slots.clear();
    auto add = [&](Part part) { m_slots.push_back({ part, {} }); };
    if (m_state.open_with)
    {
        add(Part::OpenWith);
    }
    add(Part::Pin);
    if (m_state.can_rotate)
    {
        add(Part::RotateLeft);
        add(Part::RotateRight);
    }
    // The info button is always the rightmost slot, as requested by the toolbar layout.
    if (!m_state.info_text.empty())
    {
        add(Part::Info);
    }

    const int button = Scale(kButtonSize);
    const int gap = Scale(kGap);
    const int padding = Scale(kPadding);
    const int width = padding * 2 + static_cast<int>(m_slots.size()) * button +
                      std::max(0, static_cast<int>(m_slots.size()) - 1) * gap;
    const int height = button + padding * 2;
    const int margin = Scale(kMargin);
    const int left = std::max(0L, parent_client.right - margin - width);
    const int top = parent_client.top + margin;

    // The window is placed at (left, top) in the parent's client coordinates, but its
    // own paint and hit-test use client coordinates starting at zero.
    int x = padding;
    for (auto& slot : m_slots)
    {
        slot.rect = { x, padding, x + button, padding + button };
        x += button + gap;
    }

    if (m_hot != Part::None &&
        std::none_of(m_slots.begin(), m_slots.end(), [this](const Slot& slot) { return slot.part == m_hot; }))
    {
        m_hot = Part::None;
    }

    // The preview host is a sibling child and must stay below the toolbar. SWP_NOZORDER
    // would keep whatever order the two happened to get at creation time.
    // Layout never changes visibility: PeekWindow decides when the pointer is active.
    // HWND_TOP keeps the toolbar above the preview host; no SWP_SHOWWINDOW here.
    SetWindowPos(HWND_TOP, left, top, width, height, SWP_NOACTIVATE);

    // A region gives real rounded corners: the pixels outside the panel belong to the
    // preview again instead of keeping a square child-window background.
    const int radius = Scale(8);
    HRGN region = ::CreateRoundRectRgn(0, 0, width + 1, height + 1, radius, radius);
    if (region)
    {
        ::SetWindowRgn(m_hWnd, region, TRUE); // the window takes ownership of the region
    }

    InvalidateRect(nullptr, FALSE);
    RebuildTooltips();
}

void ActionToolbar::RebuildTooltips()
{
    if (!m_tooltip.IsWindow())
    {
        return;
    }

    // Keep the old buffers alive until every tool has been replaced.
    std::vector<std::vector<wchar_t>> new_texts;
    for (const auto& slot : m_slots)
    {
        const UINT_PTR id = static_cast<UINT_PTR>(slot.part) + 1;
        m_tooltip.DelTool(m_hWnd, id);

        TOOLINFOW info{};
        info.cbSize = sizeof(info);
        info.uFlags = TTF_SUBCLASS;
        info.hwnd = m_hWnd;
        info.uId = id;
        info.rect = slot.rect;
        const std::wstring value = TooltipText(slot.part);
        std::vector<wchar_t> text(value.begin(), value.end());
        text.push_back(L'\0');
        new_texts.push_back(std::move(text));
        info.lpszText = new_texts.back().data();
        m_tooltip.AddTool(&info);
    }
    m_tooltip_texts = std::move(new_texts);
}

std::wstring ActionToolbar::TooltipText(Part part) const
{
    switch (part)
    {
    case Part::OpenWith:
        return m_state.open_with_text.empty() ? i18n::Get(StringId::MenuOpenWith)
                                              : m_state.open_with_text;
    case Part::Pin:
        return i18n::Get(m_state.pinned ? StringId::TooltipUnpin : StringId::TooltipPin);
    case Part::RotateLeft:
        return i18n::Get(StringId::TooltipRotateLeft);
    case Part::RotateRight:
        return i18n::Get(StringId::TooltipRotateRight);
    case Part::Info:
        return m_state.info_text;
    default:
        return {};
    }
}

ActionToolbar::Part ActionToolbar::HitTest(POINT point) const
{
    for (const auto& slot : m_slots)
    {
        if (::PtInRect(&slot.rect, point))
        {
            return slot.part;
        }
    }

    return Part::None;
}

void ActionToolbar::OnPaint(HDC)
{
    PAINTSTRUCT ps{};
    HDC dc = BeginPaint(&ps);
    if (!dc)
    {
        return;
    }

    RECT client{};
    GetClientRect(&client);
    EnsureFont();
    SetBkMode(dc, TRANSPARENT);

    const COLORREF background = kBarColor;
    const COLORREF border = kBorderColor;
    const COLORREF text = kTextColor;
    const COLORREF hover = kHoverColor;

    HBRUSH background_brush = CreateSolidBrush(background);
    HGDIOBJ previous_brush = background_brush ? SelectObject(dc, background_brush) : nullptr;
    RoundRect(dc, client.left, client.top, client.right, client.bottom,
              Scale(8), Scale(8));
    if (previous_brush)
    {
        SelectObject(dc, previous_brush);
    }
    if (background_brush)
    {
        DeleteObject(background_brush);
    }

    HPEN border_pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ previous_pen = SelectObject(dc, border_pen);
    HGDIOBJ previous_null_brush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    RoundRect(dc, client.left, client.top, client.right - 1, client.bottom - 1,
              Scale(8), Scale(8));
    SelectObject(dc, previous_null_brush);
    SelectObject(dc, previous_pen);
    DeleteObject(border_pen);

    if (m_glyph_font)
    {
        HGDIOBJ previous_font = SelectObject(dc, m_glyph_font);

        for (const auto& slot : m_slots)
        {
            if (slot.part == m_hot)
            {
                HBRUSH hover_brush = CreateSolidBrush(hover);
                if (hover_brush)
                {
                    FillRect(dc, &slot.rect, hover_brush);
                    DeleteObject(hover_brush);
                }
            }

            SetTextColor(dc, text);
            RECT glyph_rect = slot.rect;

            if (slot.part == Part::Info && m_info_font)
            {
                // A circled lowercase "i" keeps the button readable regardless of which
                // icon font generation is installed.
                HPEN circle_pen = CreatePen(PS_SOLID, 1, border);
                const HGDIOBJ circle_old_pen = SelectObject(dc, circle_pen);
                const HGDIOBJ circle_old_brush = SelectObject(dc, GetStockObject(NULL_BRUSH));
                const int inset = Scale(8);
                Ellipse(dc,
                        glyph_rect.left + inset,
                        glyph_rect.top + inset,
                        glyph_rect.right - inset,
                        glyph_rect.bottom - inset);
                SelectObject(dc, circle_old_brush);
                SelectObject(dc, circle_old_pen);
                DeleteObject(circle_pen);

                const HGDIOBJ info_old_font = SelectObject(dc, m_info_font);
                const wchar_t letter = L'i';
                DrawTextW(dc, &letter, 1, &glyph_rect,
                          DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                SelectObject(dc, info_old_font);
            }
            else
            {
                // The icon font carries its own bearings; DrawText with DT_VCENTER keeps the
                // glyph inside the button without per-glyph metric calculations.
                const wchar_t code = GlyphFor(slot.part, m_state.pinned);
                DrawTextW(dc, &code, 1, &glyph_rect,
                          DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            }
        }

        SelectObject(dc, previous_font);
    }

    EndPaint(&ps);
}

BOOL ActionToolbar::OnEraseBackground(HDC)
{
    return TRUE;
}

void ActionToolbar::OnLButtonDown(UINT, CPoint point)
{
    if (m_activity_callback)
    {
        m_activity_callback();
    }

    const Part part = HitTest(POINT{ point.x, point.y });
    // Info is a hover affordance; clicking it must not trigger a window action.
    if (part == Part::None || part == Part::Info)
    {
        return;
    }

    if (m_callback)
    {
        m_callback(part);
    }
}

void ActionToolbar::OnMouseMove(UINT, CPoint point)
{
    m_pointer_over = true;
    if (m_activity_callback)
    {
        m_activity_callback();
    }

    const Part part = HitTest(POINT{ point.x, point.y });
    if (part != m_hot)
    {
        m_hot = part;
        InvalidateRect(nullptr, FALSE);
    }

    if (!m_tracking_mouse)
    {
        TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE, m_hWnd, 0 };
        TrackMouseEvent(&track);
        m_tracking_mouse = true;
    }
}

void ActionToolbar::OnMouseLeave()
{
    // Leaving the toolbar is not new activity; reporting it would re-show the toolbar
    // right after the host decided to hide it on idle.
    m_pointer_over = false;
    m_tracking_mouse = false;
    if (m_hot != Part::None)
    {
        m_hot = Part::None;
        InvalidateRect(nullptr, FALSE);
    }
}
