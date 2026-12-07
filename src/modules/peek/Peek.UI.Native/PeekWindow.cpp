#include "pch.h"
#include "PeekWindow.h"
#include "Localization.h"

#include "Preview/ShellPreviewHandlerPreviewer.h"
#include "Shell/ShellSelection.h"
#include "resource.h"

namespace
{
    constexpr int kMinWidth = 480;
    constexpr int kMinHeight = 320;
    constexpr ULONGLONG kNavigationThrottleMs = 100;

    // The stack is re-checked for a short while after the window appears: the shell raises
    // the window the preview was opened from 100-300 ms later, which pushes the preview
    // behind it again.
    constexpr UINT_PTR kRaiseTimerId = 3;
    constexpr UINT kRaiseIntervalMs = 150;
    constexpr int kRaiseAttempts = 10;
    constexpr DWORD kDwmwaUseImmersiveDarkMode = 20;

    // Commands added to the system menu of the preview window.
    constexpr UINT kMenuOpenWith = 0x1001;
    constexpr UINT kMenuPin = 0x1002;
    constexpr UINT kMenuRotateLeft = 0x1003;
    constexpr UINT kMenuRotateRight = 0x1004;

    SIZE WorkAreaOf(HWND reference)
    {
        const HMONITOR monitor = MonitorFromWindow(reference, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (GetMonitorInfoW(monitor, &info))
        {
            return { info.rcWork.right - info.rcWork.left, info.rcWork.bottom - info.rcWork.top };
        }

        return { GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    }

    bool IsDarkModeEnabled()
    {
        DWORD value = 1;
        DWORD size = sizeof(value);
        const LSTATUS status = RegGetValueW(HKEY_CURRENT_USER,
                                            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                                            L"AppsUseLightTheme",
                                            RRF_RT_REG_DWORD,
                                            nullptr,
                                            &value,
                                            &size);
        return status == ERROR_SUCCESS && value == 0;
    }

    void ApplyDarkModeAttribute(HWND window, bool dark)
    {
        const BOOL value = dark ? TRUE : FALSE;
        DwmSetWindowAttribute(window, kDwmwaUseImmersiveDarkMode, &value, sizeof(value));
    }

    UINT WindowDpi(HWND window)
    {
        const UINT dpi = window ? GetDpiForWindow(window) : 0;
        return dpi == 0 ? 96 : dpi;
    }

    // The name of the application that opens the files with the given extension.
    std::wstring QueryFriendlyAppName(const std::wstring& extension)
    {
        if (extension.empty())
        {
            return {};
        }

        DWORD length = 0;
        if (FAILED(AssocQueryStringW(ASSOCF_VERIFY,
                                     ASSOCSTR_FRIENDLYAPPNAME,
                                     extension.c_str(),
                                     nullptr,
                                     nullptr,
                                     &length)) ||
            length == 0)
        {
            return {};
        }

        std::wstring name(length, L'\0');
        if (FAILED(AssocQueryStringW(ASSOCF_VERIFY,
                                     ASSOCSTR_FRIENDLYAPPNAME,
                                     extension.c_str(),
                                     nullptr,
                                     name.data(),
                                     &length)))
        {
            return {};
        }

        name.resize(wcslen(name.c_str()));
        return name;
    }

    // Stacking
    //
    // The preview is deliberately not a topmost window: a topmost preview would also cover
    // Peek's own settings dialog and every topmost window of other applications. Instead it
    // is placed directly above the highest visible window of the monitor it appears on,
    // which is what "one level above everything that is visible" means in the normal band.

    struct MonitorStackProbe
    {
        HWND self = nullptr;
        HMONITOR monitor = nullptr;
        DWORD process_id = 0;
        HWND highest = nullptr;      // highest visible window of the monitor, excluding Peek
        bool preview_on_top = false; // no visible window is stacked above the preview
    };

    bool IsCloaked(HWND window)
    {
        BOOL cloaked = FALSE;
        return SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
               cloaked;
    }

    BOOL CALLBACK FindHighestVisibleWindow(HWND window, LPARAM param)
    {
        auto* probe = reinterpret_cast<MonitorStackProbe*>(param);

        if (window == probe->self)
        {
            // EnumWindows walks the stack from the top down, so reaching the preview before
            // any other window means nothing visible is stacked above it.
            probe->preview_on_top = probe->highest == nullptr;
            return TRUE;
        }

        if (!IsWindowVisible(window) || IsIconic(window) || GetAncestor(window, GA_ROOT) != window)
        {
            return TRUE;
        }

        // Peek's own popups (the media bar) belong above the preview, not below it.
        DWORD process_id = 0;
        GetWindowThreadProcessId(window, &process_id);
        if (process_id == probe->process_id)
        {
            return TRUE;
        }

        // Topmost windows live in a band above every normal window and are left untouched.
        if ((GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0 || IsCloaked(window))
        {
            return TRUE;
        }

        if (MonitorFromWindow(window, MONITOR_DEFAULTTONULL) != probe->monitor)
        {
            return TRUE;
        }

        probe->highest = window;
        return FALSE;
    }

}

bool PeekWindow::Create(const PeekSettings& settings)
{
    m_settings = settings;
    m_dark_mode = IsDarkModeEnabled();

    RECT initial{ 0, 0, 800, 600 };
    if (!CWindowImpl::Create(nullptr,
                             initial,
                             L"Peek",
                             WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                             WS_EX_APPWINDOW))
    {
        return false;
    }

    ApplySettings();
    return true;
}

int PeekWindow::OnCreate(LPCREATESTRUCT)
{
    ApplyDarkModeAttribute(m_hWnd, m_dark_mode);

    HICON icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr),
                                               MAKEINTRESOURCEW(IDI_PEEK_ICON),
                                               IMAGE_ICON,
                                               0,
                                               0,
                                               LR_DEFAULTSIZE | LR_SHARED));
    if (icon)
    {
        SendMessageW(WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
        SendMessageW(WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon));
    }

    RECT client{};
    GetClientRect(&client);
    if (!m_preview.Create(m_hWnd, client, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN))
    {
        return -1;
    }

    m_preview.SetDelegate(this);

    // The actions that a standard title bar does not provide live in the system menu,
    // reachable by right-clicking the title bar or clicking the window icon.
    HMENU menu = GetSystemMenu(FALSE);
    if (menu)
    {
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kMenuOpenWith, L"");
        AppendMenuW(menu, MF_STRING, kMenuPin, L"");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kMenuRotateLeft, L"");
        AppendMenuW(menu, MF_STRING, kMenuRotateRight, L"");
        UpdateSystemMenu();
    }

    m_keyboard_hook.Install(m_hWnd);
    return 0;
}

void PeekWindow::OnDestroy()
{
    m_keyboard_hook.Uninstall();

    // The media control bar is an owned popup. Clear the previewer here so it is
    // destroyed with the preview window instead of lingering until its hide timer.
    m_preview.Clear();

    ShellPreviewHandlerPreviewer::ReleaseCachedFactories();
    PostQuitMessage(0);
}

void PeekWindow::OnSize(UINT, CSize)
{
    LayoutChildren();
    UpdateTitleBarState();
    InvalidateRect(nullptr, FALSE);
}

void PeekWindow::LayoutChildren()
{
    if (!m_preview.IsWindow())
    {
        return;
    }

    RECT client{};
    GetClientRect(&client);

    // The title bar is drawn by the window itself and owns the top strip of the client
    // area, so the preview starts below it and never runs under it.
    m_titlebar.Layout(m_hWnd, client.right);
    const int bar = m_titlebar.Height(m_hWnd);

    m_preview.SetWindowPos(nullptr,
                           0,
                           bar,
                           client.right,
                           std::max(0L, client.bottom - bar),
                           SWP_NOZORDER | SWP_NOACTIVATE);
}

void PeekWindow::OnPaint(HDC)
{
    PAINTSTRUCT ps{};
    HDC dc = BeginPaint(&ps);
    if (!dc)
    {
        return;
    }

    // The preview covers the rest of the client area, so the window paints the background
    // that shows while the preview is being created and the title bar on top of it.
    RECT client{};
    GetClientRect(&client);
    const COLORREF background = m_dark_mode ? RGB(32, 32, 32) : RGB(243, 243, 243);
    HBRUSH brush = CreateSolidBrush(background);
    if (brush)
    {
        FillRect(dc, &client, brush);
        DeleteObject(brush);
    }

    PaintTitleBar(dc);

    EndPaint(&ps);
}

BOOL PeekWindow::OnEraseBackground(HDC)
{
    return TRUE;
}

void PeekWindow::OnClose()
{
    Hide();
}

void PeekWindow::OnActivate(UINT state, BOOL, HWND)
{
    UpdateTitleBarState();

    if (state == WA_INACTIVE && m_visible && !m_delete_dialog_open && m_settings.close_after_losing_focus)
    {
        Hide();
    }
}

void PeekWindow::OnKeyDown(UINT key, UINT repeat, UINT flags)
{
    const bool control = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    if ((control && key == 'W') || key == VK_ESCAPE || key == VK_SPACE)
    {
        Hide();
        return;
    }

    if (control && key == '0')
    {
        // Ctrl + 0 restores the default zoom level of the preview.
        m_preview.SendMessage(WM_KEYDOWN, key, MAKELPARAM(repeat, flags));
        return;
    }

    switch (key)
    {
    case VK_LEFT:
    case VK_UP:
        Navigate(-1);
        break;
    case VK_RIGHT:
    case VK_DOWN:
        Navigate(1);
        break;
    case VK_DELETE:
        DeleteCurrentItem();
        break;
    default:
        break;
    }
}

void PeekWindow::OnGetMinMaxInfo(LPMINMAXINFO info)
{
    const UINT dpi = WindowDpi(m_hWnd);

    LONG min_width = MulDiv(kMinWidth, static_cast<int>(dpi), 96);
    LONG min_height = MulDiv(kMinHeight, static_cast<int>(dpi), 96);

    // The window follows the size of its content. When the content is smaller than the
    // smallest usable preview, the minimum follows the content, otherwise Windows would
    // make the window larger than the content and an empty border would show up.
    if (m_content_window_size.cx > 0)
    {
        min_width = std::min(min_width, m_content_window_size.cx);
    }

    if (m_content_window_size.cy > 0)
    {
        min_height = std::min(min_height, m_content_window_size.cy);
    }

    info->ptMinTrackSize.x = min_width;
    info->ptMinTrackSize.y = min_height;
}

LRESULT PeekWindow::OnMouseWheel(UINT, WPARAM wparam, LPARAM lparam, BOOL& handled)
{
    // The wheel is delivered to the window that owns the focus, which is the Peek window
    // itself most of the time. Pass it on so that scrolling and zooming work right away.
    m_preview.SendMessage(WM_MOUSEWHEEL, wparam, lparam);
    handled = TRUE;
    return 0;
}

LRESULT PeekWindow::OnSysCommand(UINT, WPARAM wparam, LPARAM, BOOL& handled)
{
    switch (wparam & 0xFFF0)
    {
    case kMenuOpenWith:
        OpenWithDefaultApp();
        handled = TRUE;
        return 0;
    case kMenuPin:
        TogglePin();
        handled = TRUE;
        return 0;
    case kMenuRotateLeft:
        Rotate(-1);
        handled = TRUE;
        return 0;
    case kMenuRotateRight:
        Rotate(1);
        handled = TRUE;
        return 0;
    default:
        handled = FALSE;
        return 0;
    }
}

LRESULT PeekWindow::OnTimer(UINT, WPARAM wparam, LPARAM, BOOL&)
{
    if (wparam != kRaiseTimerId)
    {
        return 0;
    }

    KillTimer(kRaiseTimerId);

    if (!m_visible)
    {
        return 0;
    }

    // Re-check the stack instead of raising unconditionally: the shell raises the window the
    // preview was opened from shortly after the preview appears, which puts the preview
    // behind it. RaiseAboveVisibleWindows() is a no-op while the preview is already the
    // highest visible window, so the repeated checks do not restack (and repaint) anything.
    RaiseAboveVisibleWindows();

    if (++m_raise_attempts < kRaiseAttempts)
    {
        SetTimer(kRaiseTimerId, kRaiseIntervalMs, nullptr);
    }

    return 0;
}

LRESULT PeekWindow::OnNcCalcSize(UINT, WPARAM wparam, LPARAM lparam, BOOL& handled)
{
    if (!wparam)
    {
        handled = FALSE;
        return 0;
    }

    auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lparam);

    // Let the system compute the frame, then take the caption back into the client area:
    // the window keeps its resizing border, the caption is drawn by the window instead of
    // the desktop window manager.
    ::DefWindowProcW(m_hWnd, WM_NCCALCSIZE, wparam, lparam);
    params->rgrc[0].top -= GetSystemMetricsForDpi(SM_CYCAPTION, WindowDpi(m_hWnd));

    handled = TRUE;
    return 0;
}

LRESULT PeekWindow::OnNcHitTest(UINT, WPARAM wparam, LPARAM lparam, BOOL&)
{
    // The frame still decides about resizing, so the default result is the starting point.
    const LRESULT fallback = ::DefWindowProcW(m_hWnd, WM_NCHITTEST, wparam, lparam);

    POINT point{ GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
    ::ScreenToClient(m_hWnd, &point);

    if (point.y < 0 || point.y >= m_titlebar.Height(m_hWnd))
    {
        return fallback;
    }

    switch (m_titlebar.HitTest(point))
    {
    case TitleBar::Part::Minimize:
        return HTMINBUTTON;
    case TitleBar::Part::Maximize:
        // Also what makes the snap layouts flyout appear over the button.
        return HTMAXBUTTON;
    case TitleBar::Part::Close:
        return HTCLOSE;
    case TitleBar::Part::None:
        return fallback;
    default:
        // The rest of the strip drags the window; the extra buttons are picked up by the
        // button down handler, which keeps them from starting a drag.
        return HTCAPTION;
    }
}

LRESULT PeekWindow::OnNcLButtonDown(UINT, WPARAM, LPARAM lparam, BOOL& handled)
{
    POINT point{ GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
    ::ScreenToClient(m_hWnd, &point);

    const TitleBar::Part part = m_titlebar.HitTest(point);
    switch (part)
    {
    case TitleBar::Part::OpenWith:
    case TitleBar::Part::Pin:
    case TitleBar::Part::RotateLeft:
    case TitleBar::Part::RotateRight:
        // Consumed, so the caption does not start moving the window.
        ActivateTitleBarAction(part);
        handled = TRUE;
        return 0;
    case TitleBar::Part::Minimize:
        ShowWindow(SW_MINIMIZE);
        handled = TRUE;
        return 0;
    case TitleBar::Part::Maximize:
        ShowWindow(IsZoomed() ? SW_RESTORE : SW_MAXIMIZE);
        handled = TRUE;
        return 0;
    case TitleBar::Part::Close:
        PostMessageW(WM_CLOSE, 0, 0);
        handled = TRUE;
        return 0;
    default:
        break;
    }

    handled = FALSE;
    return 0;
}

LRESULT PeekWindow::OnNcLButtonDblClk(UINT, WPARAM, LPARAM lparam, BOOL& handled)
{
    POINT point{ GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
    ::ScreenToClient(m_hWnd, &point);

    const TitleBar::Part part = m_titlebar.HitTest(point);
    if (part == TitleBar::Part::None)
    {
        handled = FALSE;
        return 0;
    }

    // A double click on a title bar button must not maximise the window, a double click on
    // the title itself must.
    if (part == TitleBar::Part::Title)
    {
        ShowWindow(IsZoomed() ? SW_RESTORE : SW_MAXIMIZE);
    }

    handled = TRUE;
    return 0;
}

LRESULT PeekWindow::OnNcMouseMove(UINT, WPARAM, LPARAM lparam, BOOL& handled)
{
    POINT point{ GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
    ::ScreenToClient(m_hWnd, &point);
    m_titlebar.SetHot(m_hWnd, m_titlebar.HitTest(point));

    if (!m_tracking_caption_mouse)
    {
        TRACKMOUSEEVENT track{ sizeof(track), TME_NONCLIENT, m_hWnd, 0 };
        TrackMouseEvent(&track);
        m_tracking_caption_mouse = true;
    }

    handled = FALSE;
    return 0;
}

LRESULT PeekWindow::OnNcMouseLeave(UINT, WPARAM, LPARAM, BOOL&)
{
    m_tracking_caption_mouse = false;
    m_titlebar.SetHot(m_hWnd, TitleBar::Part::None);
    return 0;
}

LRESULT PeekWindow::OnDpiChanged(UINT, WPARAM wparam, LPARAM lparam, BOOL&)
{
    const UINT dpi = LOWORD(wparam);
    if (dpi != 0)
    {
        // The content is drawn at the new resolution, so the preview has to know about it.
        m_preview.SetDpi(dpi);
    }

    const auto* suggested = reinterpret_cast<const RECT*>(lparam);
    if (suggested)
    {
        SetWindowPos(nullptr,
                     suggested->left,
                     suggested->top,
                     suggested->right - suggested->left,
                     suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }

    LayoutChildren();
    UpdateTitleBarState();
    InvalidateRect(nullptr, FALSE);
    return 0;
}

LRESULT PeekWindow::OnSettingChange(UINT, WPARAM, LPARAM lparam, BOOL& handled)
{
    handled = FALSE;
    const auto* area = reinterpret_cast<const wchar_t*>(lparam);
    if (area && wcscmp(area, L"ImmersiveColorSet") == 0)
    {
        m_dark_mode = IsDarkModeEnabled();
        ApplyDarkModeAttribute(m_hWnd, m_dark_mode);
        m_titlebar.SetDarkMode(m_hWnd, m_dark_mode);
        InvalidateRect(nullptr, FALSE);
    }

    return 0;
}

void PeekWindow::ShowItems(std::vector<FileItem> items, size_t index, bool exit_on_close)
{
    m_exit_on_close = exit_on_close;
    m_items = std::move(items);
    m_index = m_items.empty() ? 0 : std::min(index, m_items.size() - 1);

    RefreshPreview();
    LayoutChildren();
    ResizeToPreview();

    ShowWindow(IsIconic() || IsZoomed() ? SW_RESTORE : SW_SHOW);
    m_visible = true;

    // Raise the preview above every visible window of the monitor it is shown on, so the
    // window it was triggered from can never cover it. It stays a normal window: "Always on
    // top" remains an explicit opt-in handled by ApplySettings().
    RaiseAboveVisibleWindows();

    ForceForeground();
    SetFocus();

    m_raise_attempts = 0;
    SetTimer(kRaiseTimerId, kRaiseIntervalMs, nullptr);
}

void PeekWindow::Hide()
{
    m_keyboard_hook.SetBlocked(false);
    KillTimer(kRaiseTimerId);
    m_raise_attempts = 0;

    if (m_exit_on_close)
    {
        m_visible = false;
        DestroyWindow();
        return;
    }

    if (IsWindow())
    {
        m_tracking_caption_mouse = false;
        m_titlebar.SetHot(m_hWnd, TitleBar::Part::None);
        ShowWindow(SW_HIDE);
        // Drop the temporary topmost state from space-activated previews.
        ApplySettings();
    }

    m_visible = false;
    m_items.clear();
    m_index = 0;
    m_preview.Clear();
    m_pinned = false;
    UpdateSystemMenu();
}

void PeekWindow::RefreshPreview()
{
    // The resolution of the monitor the preview appears on decides the size of a
    // document page, so it is passed on before the preview is created.
    m_preview.SetDpi(TargetDpi());

    if (m_items.empty() || m_index >= m_items.size())
    {
        m_preview.Clear();
    }
    else
    {
        m_preview.SetItem(m_items[m_index]);
    }

    UpdateSystemMenu();
}

UINT PeekWindow::TargetDpi() const
{
    const HWND foreground = GetForegroundWindow();
    if (foreground)
    {
        const UINT dpi = GetDpiForWindow(foreground);
        if (dpi != 0)
        {
            return dpi;
        }
    }

    return WindowDpi(m_hWnd);
}

void PeekWindow::UpdateSystemMenu()
{
    HMENU menu = GetSystemMenu(FALSE);
    if (!menu)
    {
        return;
    }

    const FileItem* item = m_items.empty() ? nullptr : &m_items[m_index];

    m_open_with_app.clear();
    if (item && !item->is_folder)
    {
        m_open_with_app = QueryFriendlyAppName(item->path.extension().wstring());
    }

    const std::wstring open_with = m_open_with_app.empty()
                                       ? i18n::Get(StringId::MenuOpenWith)
                                       : i18n::Format(StringId::OpenWithFormat, m_open_with_app);

    ModifyMenuW(menu, kMenuOpenWith, MF_BYCOMMAND | MF_STRING, kMenuOpenWith, open_with.c_str());
    ModifyMenuW(menu,
                kMenuPin,
                MF_BYCOMMAND | MF_STRING,
                kMenuPin,
                i18n::Get(m_pinned ? StringId::MenuUnpin : StringId::MenuPin).c_str());
    CheckMenuItem(menu, kMenuPin, MF_BYCOMMAND | (m_pinned ? MF_CHECKED : MF_UNCHECKED));

    const UINT rotate_flags = MF_BYCOMMAND | (m_preview.CanRotate() ? MF_ENABLED : MF_GRAYED);
    EnableMenuItem(menu, kMenuRotateLeft, rotate_flags);
    EnableMenuItem(menu, kMenuRotateRight, rotate_flags);

    m_title = item ? item->name : i18n::Get(StringId::AppName);
    // The window text is what the taskbar and Alt+Tab show, the title bar draws its own.
    ::SetWindowTextW(m_hWnd, m_title.c_str());

    UpdateTitleBarState();

    RECT strip = m_titlebar.Strip();
    InvalidateRect(&strip, FALSE);
}

void PeekWindow::UpdateTitleBarState()
{
    TitleBar::State state;
    state.open_with = !m_open_with_app.empty();
    state.can_rotate = m_preview.CanRotate();
    state.pinned = m_pinned;
    state.maximized = IsZoomed() != FALSE;
    state.active = GetActiveWindow() == m_hWnd;
    m_titlebar.SetState(m_hWnd, state);
}

void PeekWindow::PaintTitleBar(HDC dc)
{
    RECT client{};
    GetClientRect(&client);
    m_titlebar.Layout(m_hWnd, client.right);
    m_titlebar.SetDarkMode(m_hWnd, m_dark_mode);
    m_titlebar.Paint(m_hWnd, dc, m_title);
}

void PeekWindow::ActivateTitleBarAction(TitleBar::Part part)
{
    switch (part)
    {
    case TitleBar::Part::OpenWith:
        OpenWithDefaultApp();
        break;
    case TitleBar::Part::Pin:
        TogglePin();
        break;
    case TitleBar::Part::RotateLeft:
        Rotate(-1);
        break;
    case TitleBar::Part::RotateRight:
        Rotate(1);
        break;
    default:
        break;
    }
}

void PeekWindow::TogglePin()
{
    m_pinned = !m_pinned;
    UpdateSystemMenu();
}

void PeekWindow::Rotate(int steps)
{
    if (m_preview.Rotate(steps))
    {
        ResizeToPreview();
    }
}

void PeekWindow::Navigate(int delta)
{
    if (m_items.size() < 2)
    {
        return;
    }

    const ULONGLONG now = GetTickCount64();
    if (now - m_last_navigation_tick < kNavigationThrottleMs)
    {
        return;
    }

    m_last_navigation_tick = now;

    const int count = static_cast<int>(m_items.size());
    int next = static_cast<int>(m_index) + delta;
    next = (next % count + count) % count;
    m_index = static_cast<size_t>(next);

    RefreshPreview();
    ResizeToPreview();
}

void PeekWindow::DeleteCurrentItem()
{
    if (m_items.empty() || m_index >= m_items.size() || m_delete_dialog_open)
    {
        return;
    }

    const FileItem item = m_items[m_index];
    if (item.is_folder)
    {
        return;
    }

    if (m_settings.confirm_file_delete && !ConfirmDelete(item))
    {
        return;
    }

    // Path arguments passed to SHFileOperation must be double null-terminated.
    std::wstring from = item.path.wstring();
    from.push_back(L'\0');
    from.push_back(L'\0');

    SHFILEOPSTRUCTW operation{};
    operation.hwnd = m_hWnd;
    operation.wFunc = FO_DELETE;
    operation.pFrom = from.c_str();
    operation.fFlags = static_cast<FILEOP_FLAGS>(FOF_ALLOWUNDO | FOF_WANTNUKEWARNING | FOF_NOCONFIRMMKDIR);

    const int result = SHFileOperationW(&operation);
    if (result != 0 || operation.fAnyOperationsAborted)
    {
        if (result != 0 && !operation.fAnyOperationsAborted)
        {
            ShowDeleteError(result);
        }

        return;
    }

    SHChangeNotify(SHCNE_DELETE, SHCNF_PATHW, item.path.c_str(), nullptr);

    m_items.erase(m_items.begin() + static_cast<std::ptrdiff_t>(m_index));
    if (m_items.empty())
    {
        Hide();
        return;
    }

    if (m_index >= m_items.size())
    {
        m_index = m_items.size() - 1;
    }

    RefreshPreview();
    ResizeToPreview();
}

bool PeekWindow::ConfirmDelete(const FileItem& item)
{
    const std::wstring content = i18n::Format(StringId::DeleteConfirmContent, item.name);
    const std::wstring title = i18n::Get(StringId::AppName);
    const std::wstring instruction = i18n::Get(StringId::DeleteConfirmTitle);
    const std::wstring delete_text = i18n::Get(StringId::DeleteButton);
    const std::wstring verification = i18n::Get(StringId::DontAskAgain);

    TASKDIALOG_BUTTON buttons[] = { { IDOK, delete_text.c_str() } };

    TASKDIALOGCONFIG config{};
    config.cbSize = sizeof(config);
    config.hwndParent = m_hWnd;
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    config.pszWindowTitle = title.c_str();
    config.pszMainIcon = TD_WARNING_ICON;
    config.pszMainInstruction = instruction.c_str();
    config.pszContent = content.c_str();
    config.pButtons = buttons;
    config.cButtons = ARRAYSIZE(buttons);
    config.nDefaultButton = IDOK;
    config.pszVerificationText = verification.c_str();

    int pressed = 0;
    BOOL verified = FALSE;

    m_delete_dialog_open = true;
    m_keyboard_hook.SetBlocked(true);
    const HRESULT dialog_result = TaskDialogIndirect(&config, &pressed, nullptr, &verified);
    m_keyboard_hook.SetBlocked(false);
    m_delete_dialog_open = false;

    if (FAILED(dialog_result) || pressed != IDOK)
    {
        return false;
    }

    if (verified)
    {
        m_settings.confirm_file_delete = false;
        m_settings.Save();
    }

    return true;
}

void PeekWindow::ShowDeleteError(int error_code)
{
    wchar_t* message = nullptr;
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS;
    if (FormatMessageW(flags,
                       nullptr,
                       static_cast<DWORD>(error_code),
                       0,
                       reinterpret_cast<LPWSTR>(&message),
                       0,
                       nullptr) != 0 &&
        message)
    {
        ::MessageBoxW(m_hWnd, message, i18n::Get(StringId::ErrorTitle).c_str(), MB_ICONERROR | MB_OK);
        LocalFree(message);
        return;
    }

    ::MessageBoxW(m_hWnd,
                  i18n::Get(StringId::DeleteFailed).c_str(),
                  i18n::Get(StringId::ErrorTitle).c_str(),
                  MB_ICONERROR | MB_OK);
}

void PeekWindow::OpenWithDefaultApp()
{
    const FileItem* item = m_preview.CurrentItem();
    if (!item)
    {
        return;
    }

    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_INVOKEIDLIST | SEE_MASK_FLAG_NO_UI;
    info.hwnd = m_hWnd;
    info.lpVerb = L"open";
    info.lpFile = item->path.c_str();
    info.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&info))
    {
        return;
    }

    // No association (or launching failed): fall back to the "Open with" picker.
    const std::wstring parameters = L"\"" + item->path.wstring() + L"\"";
    ShellExecuteW(m_hWnd, L"open", L"OpenWith.exe", parameters.c_str(), nullptr, SW_SHOWNORMAL);
}

void PeekWindow::ApplySettings()
{
    m_preview.SetMediaAutoPlay(m_settings.auto_play_media);

    LONG_PTR style = GetWindowLongPtrW(GWL_EXSTYLE);
    if (m_settings.show_taskbar_icon)
    {
        style &= ~WS_EX_TOOLWINDOW;
        style |= WS_EX_APPWINDOW;
    }
    else
    {
        style |= WS_EX_TOOLWINDOW;
        style &= ~WS_EX_APPWINDOW;
    }

    SetWindowLongPtrW(GWL_EXSTYLE, style);
    SetWindowPos(m_settings.always_on_top ? HWND_TOPMOST : HWND_NOTOPMOST,
                 0,
                 0,
                 0,
                 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void PeekWindow::ResizeToPreview()
{
    if (IsZoomed())
    {
        ShowWindow(SW_RESTORE);
    }

    const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(GWL_STYLE));
    const DWORD exstyle = static_cast<DWORD>(GetWindowLongPtrW(GWL_EXSTYLE));

    // The preview is shown on the monitor of the window that currently has the focus.
    // The resolution of that monitor decides the size of a document page, so it is
    // handed to the preview before the content is measured.
    const HWND foreground = GetForegroundWindow();
    const UINT dpi = TargetDpi();
    m_preview.SetDpi(dpi);

    // The area the content may use: the work area of the monitor without the frame of
    // the window. The content is scaled into it, so the window never reaches beyond the
    // screen.
    const SIZE work_area = WorkAreaOf(foreground ? foreground : m_hWnd);

    RECT frame{ 0, 0, 0, 0 };
    AdjustWindowRectExForDpi(&frame, style, FALSE, exstyle, dpi);

    // The caption is part of the client area (see OnNcCalcSize), so only the resize
    // borders are lost to the non-client area. Counting the caption as well would make
    // the window shorter than the content needs and leave a black bar around the picture.
    const int border_width = frame.right - frame.left;
    const int border_height =
        (frame.bottom - frame.top) - GetSystemMetricsForDpi(SM_CYCAPTION, dpi);
    const int bar = m_titlebar.Height(m_hWnd);

    SIZE available{};
    available.cx = std::max<LONG>(1, work_area.cx - border_width);
    available.cy = std::max<LONG>(1, work_area.cy - border_height - bar);

    const SIZE client = m_preview.FitToArea(available);

    // The client area holds the title bar as well, so it is asked for the content plus
    // the bar. AdjustWindowRectExForDpi adds the caption that the window does not have.
    RECT rect{ 0, 0, client.cx, client.cy + bar };
    AdjustWindowRectExForDpi(&rect, style, FALSE, exstyle, dpi);
    rect.bottom -= GetSystemMetricsForDpi(SM_CYCAPTION, dpi);

    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;

    // The window must not be made smaller than the content needs: an empty border would
    // show up around the content in that case.
    m_content_window_size = { width, height };

    if (m_pinned)
    {
        SetWindowPos(nullptr, 0, 0, width, height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    else
    {
        CenterOnForegroundMonitor(width, height);
    }
}

void PeekWindow::CenterOnForegroundMonitor(int width, int height)
{
    const HWND foreground = GetForegroundWindow();
    const HMONITOR monitor = MonitorFromWindow(foreground ? foreground : m_hWnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info))
    {
        SetWindowPos(nullptr, 0, 0, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
        return;
    }

    const int x = info.rcWork.left + ((info.rcWork.right - info.rcWork.left) - width) / 2;
    const int y = info.rcWork.top + ((info.rcWork.bottom - info.rcWork.top) - height) / 2;
    SetWindowPos(nullptr, x, y, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
}

void PeekWindow::ShowCurrentSelection(HWND foreground_window)
{
    if (!foreground_window)
    {
        return;
    }

    auto selected = shell_selection::GetSelectedItems(foreground_window);
    auto all = shell_selection::GetAllItems(foreground_window);

    if (selected.empty())
    {
        Hide();
        return;
    }

    if (selected.size() > 1)
    {
        ShowItems(std::move(selected), 0, false);
        return;
    }

    if (!all.empty())
    {
        size_t index = 0;
        for (size_t candidate = 0; candidate < all.size(); ++candidate)
        {
            if (ItemsMatch(all[candidate], selected.front()))
            {
                index = candidate;
                break;
            }
        }

        ShowItems(std::move(all), index, false);
        return;
    }

    ShowItems(std::move(selected), 0, false);
}

bool PeekWindow::ItemsMatch(const FileItem& left, const FileItem& right) const
{
    if (_wcsicmp(left.path.c_str(), right.path.c_str()) == 0)
    {
        return true;
    }

    // Shell items and command-line paths can differ in form (case, 8.3 names, junctions);
    // compare file identities so the (n/total) counter always finds the selected item.
    std::error_code ec;
    const bool equivalent = std::filesystem::equivalent(left.path, right.path, ec);
    return !ec && equivalent;
}

void PeekWindow::RaiseAboveVisibleWindows()
{
    if (!IsWindow())
    {
        return;
    }

    if (m_settings.always_on_top)
    {
        SetWindowPos(HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        return;
    }

    MonitorStackProbe probe;
    probe.self = m_hWnd;
    probe.monitor = MonitorFromWindow(m_hWnd, MONITOR_DEFAULTTONEAREST);
    probe.process_id = GetCurrentProcessId();
    EnumWindows(FindHighestVisibleWindow, reinterpret_cast<LPARAM>(&probe));

    // Nothing visible on this monitor is stacked above the preview: restacking would only
    // repaint the window for no reason.
    if (!probe.highest || probe.preview_on_top)
    {
        return;
    }

    // SetWindowPos puts a window *behind* hWndInsertAfter, so the insertion point is the
    // window currently sitting above the highest visible one; HWND_TOP when there is none.
    const HWND above_highest = ::GetWindow(probe.highest, GW_HWNDPREV);
    SetWindowPos(above_highest ? above_highest : HWND_TOP,
                 0,
                 0,
                 0,
                 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void PeekWindow::ForceForeground()
{
    if (GetForegroundWindow() == m_hWnd)
    {
        return;
    }

    if (SetForegroundWindow(m_hWnd))
    {
        return;
    }

    // Windows can refuse foreground changes requested by a background process; borrow the
    // input state of the thread that currently owns the foreground window.
    const HWND foreground = GetForegroundWindow();
    if (foreground)
    {
        const DWORD foreground_thread = GetWindowThreadProcessId(foreground, nullptr);
        const DWORD target_thread = GetWindowThreadProcessId(m_hWnd, nullptr);
        if (foreground_thread != 0 && target_thread != 0 && foreground_thread != target_thread &&
            AttachThreadInput(foreground_thread, target_thread, TRUE))
        {
            SetForegroundWindow(m_hWnd);
            SetFocus();
            AttachThreadInput(foreground_thread, target_thread, FALSE);

            if (GetForegroundWindow() == m_hWnd)
            {
                return;
            }
        }
    }

    // Last resort: the shell allows this for a window the user just asked for, and the
    // preview is useless without the focus because the keyboard drives it.
    SwitchToThisWindow(m_hWnd, TRUE);
}

void PeekWindow::OnPointerHover(bool)
{
    // The command bar is docked and always visible while the preview is open.
}

void PeekWindow::OnPreviewSizeChanged()
{
    if (!m_visible)
    {
        return;
    }

    // A video reports its dimensions only after its metadata has been read from the
    // stream. Resize the window as soon as they are known.
    if (!IsZoomed())
    {
        ResizeToPreview();
    }

    LayoutChildren();
}

LRESULT PeekWindow::OnAppShow(UINT, WPARAM, LPARAM, BOOL&)
{
    const HWND foreground = GetForegroundWindow();
    if (foreground == m_hWnd)
    {
        Hide();
        return 0;
    }

    m_settings = PeekSettings::Load();
    ApplySettings();

    if (m_visible)
    {
        const auto selected = shell_selection::GetSelectedItems(foreground);
        const FileItem* current = m_preview.CurrentItem();
        if (selected.size() == 1 && current && ItemsMatch(selected.front(), *current))
        {
            Hide();
            return 0;
        }
    }

    ShowCurrentSelection(foreground);
    return 0;
}

LRESULT PeekWindow::OnAppTerminate(UINT, WPARAM, LPARAM, BOOL&)
{
    DestroyWindow();
    return 0;
}

LRESULT PeekWindow::OnRunnerExit(UINT, WPARAM, LPARAM, BOOL&)
{
    DestroyWindow();
    return 0;
}

LRESULT PeekWindow::OnKeyCommand(UINT, WPARAM wparam, LPARAM, BOOL&)
{
    switch (wparam)
    {
    case KEY_COMMAND_CLOSE:
        Hide();
        break;
    case KEY_COMMAND_PREVIOUS:
        Navigate(-1);
        break;
    case KEY_COMMAND_NEXT:
        Navigate(1);
        break;
    case KEY_COMMAND_DELETE:
        DeleteCurrentItem();
        break;
    default:
        break;
    }

    return 0;
}
