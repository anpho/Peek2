#include "pch.h"
#include "PeekWindow.h"
#include "Localization.h"

#include "Preview/FileInfoTip.h"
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

    // The floating toolbar follows the pointer: it appears on movement and goes away when
    // the pointer leaves the window or stops moving for a while.
    constexpr UINT_PTR kToolbarTimerId = 4;
    constexpr UINT kToolbarTimerIntervalMs = 200;
    constexpr ULONGLONG kToolbarIdleMs = 1600;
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
                             // The size mode is applied after the previewer is known:
                             // the plain information preview is fixed, rich previews
                             // keep the normal sizing border.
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
    m_preview.SetPreviewActionCallback([this](int action) {
        ActivateAction(static_cast<ActionToolbar::Part>(action));
    });

    // Created after the preview so it stays above it in the parent's z-order.
    if (!m_toolbar.Create(m_hWnd))
    {
        return -1;
    }
    m_toolbar.SetCallback([this](ActionToolbar::Part part) { ActivateAction(part); });
    m_toolbar.SetActivityCallback([this]() { OnToolbarActivity(); });
    SetTimer(kToolbarTimerId, kToolbarTimerIntervalMs, nullptr);
    m_toolbar.Show(false);
    UpdateToolbarState();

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
    UpdateToolbarState();
    InvalidateRect(nullptr, FALSE);
}

LRESULT PeekWindow::OnExitSizeMove(UINT, WPARAM, LPARAM, BOOL& handled)
{
    handled = FALSE;

    // A move without a resize is not a size preference. Compare the outer size with the
    // last size chosen by ResizeToPreview, so dragging the window alone keeps auto sizing.
    RECT rect{};
    if (!m_programmatic_resize && GetWindowRect(&rect))
    {
        const int width = rect.right - rect.left;
        const int height = rect.bottom - rect.top;
        m_user_sized = width != m_content_window_size.cx || height != m_content_window_size.cy;
    }

    return 0;
}

void PeekWindow::LayoutChildren()
{
    if (!m_preview.IsWindow())
    {
        return;
    }

    // The native caption is outside the client area now, so the preview can use all of it.
    RECT client{};
    GetClientRect(&client);

    m_preview.SetWindowPos(nullptr,
                           0,
                           0,
                           client.right,
                           client.bottom,
                           SWP_NOZORDER | SWP_NOACTIVATE);
    m_toolbar.Layout();
}

void PeekWindow::OnPaint(HDC)
{
    PAINTSTRUCT ps{};
    HDC dc = BeginPaint(&ps);
    if (!dc)
    {
        return;
    }

    // The preview covers the whole client area; this background shows only while the
    // preview is being created. The native caption is drawn by Windows.
    RECT client{};
    GetClientRect(&client);
    const COLORREF background = m_dark_mode ? RGB(32, 32, 32) : RGB(243, 243, 243);
    HBRUSH brush = CreateSolidBrush(background);
    if (brush)
    {
        FillRect(dc, &client, brush);
        DeleteObject(brush);
    }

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
    UpdateToolbarState();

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

void PeekWindow::OnToolbarActivity()
{
    // Repeated mouse messages with an unchanged position (hover tracking, media redraws)
    // must not keep the toolbar alive forever.
    POINT cursor{};
    if (GetCursorPos(&cursor))
    {
        if (m_pointer_inside && cursor.x == m_last_cursor.x && cursor.y == m_last_cursor.y)
        {
            return;
        }
        m_last_cursor = cursor;
    }

    m_pointer_inside = true;
    m_last_toolbar_activity = GetTickCount64();

    // Media controls are merged into the bottom bar; never show the top-right toolbar for them.
    if (!m_preview.HasMediaPreviewer())
    {
        m_toolbar.Show(true);
    }
}

void PeekWindow::UpdateToolbarVisibility()
{
    if (!m_toolbar.IsWindow())
    {
        return;
    }

    const ULONGLONG idle = GetTickCount64() - m_last_toolbar_activity;
    // A pointer resting on a button must keep the toolbar (and its tooltip) alive;
    // otherwise the info tip disappears before it can be read.
    if (!m_toolbar.IsPointerOver() && (!m_pointer_inside || idle > kToolbarIdleMs))
    {
        m_toolbar.Show(false);
    }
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
    case SC_SIZE:
    case SC_MAXIMIZE:
        // Sizing or maximizing is an explicit size choice.
        m_user_sized = true;
        handled = FALSE;
        return 0;
    case SC_RESTORE:
        // Restoring a maximized preview returns to the content-sized window.
        m_user_sized = false;
        handled = FALSE;
        return 0;
    default:
        handled = FALSE;
        return 0;
    }
}

LRESULT PeekWindow::OnTimer(UINT, WPARAM wparam, LPARAM, BOOL&)
{
    if (wparam == kToolbarTimerId)
    {
        UpdateToolbarVisibility();
        return 0;
    }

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
    UpdateToolbarState();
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
        UpdateToolbarState();
        InvalidateRect(nullptr, FALSE);
    }
    else if (area && wcscmp(area, L"Peek2Settings") == 0)
    {
        // The settings window runs in another process and broadcasts this when
        // a control changes; reload and re-render the current preview at once.
        ApplySettings();
        RefreshPreview();
    }

    return 0;
}

void PeekWindow::ShowItems(std::vector<FileItem> items, size_t index, bool exit_on_close)
{
    m_exit_on_close = exit_on_close;
    // A new preview gets the default size again. Manual sizing only survives within the
    // current preview, for example while stepping through pages or files.
    m_user_sized = false;
    m_items = std::move(items);
    m_index = m_items.empty() ? 0 : std::min(index, m_items.size() - 1);

    RefreshPreview();
    LayoutChildren();
    ResizeToPreview();

    ShowWindow(IsIconic() || IsZoomed() ? SW_RESTORE : SW_SHOW);
    m_visible = true;
    m_pointer_inside = false;
    m_last_cursor = {};
    m_last_toolbar_activity = 0;
    m_toolbar.Show(false);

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
        m_toolbar.Show(false);
        m_pointer_inside = false;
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

void PeekWindow::ApplyWindowSizeMode()
{
    if (!IsWindow())
    {
        return;
    }

    const LONG_PTR style = GetWindowLongPtrW(GWL_STYLE);
    const bool fixed = m_preview.WantsFixedSizeWindow();
    const LONG_PTR wanted = fixed
                                ? (style & ~static_cast<LONG_PTR>(WS_THICKFRAME))
                                : (style | static_cast<LONG_PTR>(WS_THICKFRAME));

    if (fixed && (style & static_cast<LONG_PTR>(WS_THICKFRAME)))
    {
        // A size chosen for a rich preview must not leak into the fixed default preview.
        m_user_sized = false;
    }

    if (wanted == style)
    {
        return;
    }

    SetWindowLongPtrW(GWL_STYLE, wanted);
    SetWindowPos(nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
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

    ApplyWindowSizeMode();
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
    // The native title bar shows the same text, so the taskbar, Alt+Tab and the caption agree.
    ::SetWindowTextW(m_hWnd, m_title.c_str());

    UpdateToolbarState();
}

void PeekWindow::UpdateToolbarState()
{
    const FileItem* current = m_items.empty() ? nullptr : &m_items[m_index];
    if (current)
    {
        const std::wstring path = current->path.wstring();
        if (path != m_info_path)
        {
            m_info_path = path;
            m_info_text = file_info_tip::Build(*current);
        }
    }
    else
    {
        m_info_path.clear();
        m_info_text.clear();
    }

    const bool open_with = !m_open_with_app.empty();
    const bool can_rotate = m_preview.CanRotate();
    const std::wstring open_with_text = open_with
                                           ? i18n::Format(StringId::TooltipOpenWith, m_open_with_app)
                                           : i18n::Get(StringId::MenuOpenWith);

    // Media already has a bottom control bar. Its extra actions are merged into that bar,
    // so the top-right floating toolbar must not appear at all.
    const bool media = m_preview.HasMediaPreviewer();
    if (media)
    {
        m_preview.SetPreviewActions(open_with, m_pinned, open_with_text, m_info_text);
        m_toolbar.Show(false);
        return;
    }

    ActionToolbar::State state;
    state.open_with = open_with;
    state.can_rotate = can_rotate;
    state.pinned = m_pinned;
    state.dark = m_dark_mode;
    state.open_with_text = open_with_text;
    state.info_text = m_info_text;
    m_toolbar.SetState(state);
}

void PeekWindow::ActivateAction(ActionToolbar::Part part)
{
    switch (part)
    {
    case ActionToolbar::Part::OpenWith:
        OpenWithDefaultApp();
        break;
    case ActionToolbar::Part::Pin:
        TogglePin();
        break;
    case ActionToolbar::Part::RotateLeft:
        Rotate(-1);
        break;
    case ActionToolbar::Part::RotateRight:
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
    UpdateToolbarState();
}

void PeekWindow::Rotate(int steps)
{
    if (m_preview.Rotate(steps))
    {
        UpdateToolbarState();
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

    // Release the previewer before deleting: it may hold an open handle to
    // the file (streams, WebView2 documents), which makes SHFileOperation
    // report "file in use" and blocks on a retry dialog that cannot succeed
    // while we keep the handle. Recreate the preview afterwards, or restore
    // it when the delete fails.
    m_preview.Clear();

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

        // The delete did not happen; put the preview back.
        RefreshPreview();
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
    m_preview.SetTextFont(m_settings.text_font_family, m_settings.text_font_size);
    m_preview.SetHighlightTheme(m_settings.highlight_theme);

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
    // A size chosen by the user is not overwritten by content changes.
    if (IsWindow() && m_user_sized)
    {
        return;
    }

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

    // The whole frame, caption included, is outside the client area now. Counting the
    // caption as part of the content would leave a black bar around the picture.
    const int border_width = frame.right - frame.left;
    const int border_height = frame.bottom - frame.top;

    // A freshly opened preview uses the configured share of the monitor's work area.
    // The window frame is part of that limit, so subtract it after applying the fraction.
    const int percent = std::clamp(m_settings.default_window_size_percent, 10, 100);
    const SIZE default_max{ MulDiv(work_area.cx, percent, 100),
                            MulDiv(work_area.cy, percent, 100) };

    SIZE available{};
    available.cx = std::max<LONG>(1, default_max.cx - border_width);
    available.cy = std::max<LONG>(1, default_max.cy - border_height);

    const SIZE client = m_preview.FitToArea(available);

    RECT rect{ 0, 0, client.cx, client.cy };
    AdjustWindowRectExForDpi(&rect, style, FALSE, exstyle, dpi);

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

void PeekWindow::OnPointerHover(bool hovered)
{
    // The preview host covers the whole client area, so this delegate is the reliable
    // source of pointer activity over the content.
    if (hovered)
    {
        OnToolbarActivity();
    }
    else
    {
        m_pointer_inside = false;
    }
}

void PeekWindow::OnPreviewAction(int action)
{
    ActivateAction(static_cast<ActionToolbar::Part>(action));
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
