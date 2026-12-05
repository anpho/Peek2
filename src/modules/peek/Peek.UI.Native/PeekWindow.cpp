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
    constexpr DWORD kDwmwaUseImmersiveDarkMode = 20;

    // The pointer is checked in that interval, because the mouse messages do not reach the
    // window when the preview draws into a child window (video, shell preview handler).
    constexpr UINT_PTR kPointerTimerId = 1;
    constexpr UINT kPointerIntervalMs = 200;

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
}

bool PeekWindow::Create(const PeekSettings& settings)
{
    m_settings = settings;
    m_dark_mode = IsDarkModeEnabled();

    RECT initial{ 0, 0, 800, 600 };
    if (!CWindowImpl::Create(nullptr,
                             initial,
                             L"Peek",
                             WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_CLIPCHILDREN,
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

    // The desktop window manager draws a thin line along the top of every window with a
    // frame. The preview has no frame of its own, so the line is switched off. The drop
    // shadow is not touched: it is drawn by the window manager as the system settings ask
    // for it, so it disappears together with the shadow of every other window.
    const COLORREF no_border = DWMWA_COLOR_NONE;
    DwmSetWindowAttribute(m_hWnd, DWMWA_BORDER_COLOR, &no_border, sizeof(no_border));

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

    // The toolbar floats above the preview. It is owned by the window, so it always stays
    // above it and disappears together with it.
    if (!m_toolbar.Create(m_hWnd, m_hWnd, this))
    {
        return -1;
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
    m_toolbar.SetMaximized(IsZoomed() != FALSE);
    LayoutChildren();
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
    m_preview.SetWindowPos(nullptr,
                           0,
                           0,
                           client.right,
                           std::max(0L, client.bottom),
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

    // The preview covers the whole client area, so the window only paints the background
    // that shows while the preview is being created.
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

LRESULT PeekWindow::OnNcHitTest(UINT, WPARAM, LPARAM lparam, BOOL&)
{
    POINT screen{ GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
    const UINT dpi = WindowDpi(m_hWnd);
    const int border = GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);

    if (!IsZoomed())
    {
        RECT window{};
        GetWindowRect(&window);

        const bool left = screen.x < window.left + border;
        const bool right = screen.x >= window.right - border;
        const bool top = screen.y < window.top + border;
        const bool bottom = screen.y >= window.bottom - border;

        if (top && left)
        {
            return HTTOPLEFT;
        }

        if (top && right)
        {
            return HTTOPRIGHT;
        }

        if (bottom && left)
        {
            return HTBOTTOMLEFT;
        }

        if (bottom && right)
        {
            return HTBOTTOMRIGHT;
        }

        if (left)
        {
            return HTLEFT;
        }

        if (right)
        {
            return HTRIGHT;
        }

        if (top)
        {
            return HTTOP;
        }

        if (bottom)
        {
            return HTBOTTOM;
        }
    }

    // The window has no title bar, so the whole client area belongs to the preview. The
    // window is moved with the name in the floating toolbar.
    return HTCLIENT;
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
        InvalidateRect(nullptr, FALSE);
    }

    return 0;
}

void PeekWindow::ShowItems(std::vector<FileItem> items, size_t index, bool exit_on_close, bool space_mode)
{
    m_exit_on_close = exit_on_close;
    m_items = std::move(items);
    m_index = m_items.empty() ? 0 : std::min(index, m_items.size() - 1);

    RefreshPreview();
    LayoutChildren();
    ResizeToPreview();

    ShowWindow(IsIconic() || IsZoomed() ? SW_RESTORE : SW_SHOW);
    m_visible = true;
    SetTimer(kPointerTimerId, kPointerIntervalMs, nullptr);

    // Space-activated previews must sit above Explorer even when "Always on top" is off:
    // Explorer often keeps the foreground and would otherwise paint over Peek.
    if (space_mode || m_settings.always_on_top)
    {
        SetWindowPos(HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }

    ForceForeground();
    SetFocus();
}

void PeekWindow::Hide()
{
    m_keyboard_hook.SetBlocked(false);

    KillTimer(kPointerTimerId);
    m_pointer_inside = false;
    m_toolbar.Hide();

    if (m_exit_on_close)
    {
        m_visible = false;
        DestroyWindow();
        return;
    }

    if (IsWindow())
    {
        ShowWindow(SW_HIDE);
        // Drop the temporary topmost state from space-activated previews.
        ApplySettings();
    }

    m_visible = false;
    m_items.clear();
    m_index = 0;
    m_preview.Clear();
    m_pinned = false;
    m_toolbar.SetItem(nullptr, 0, 0);
    m_toolbar.SetPinned(false);
    m_toolbar.ResetHotPart();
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

    UpdateToolbar();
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

void PeekWindow::UpdateToolbar()
{
    const FileItem* item = m_items.empty() ? nullptr : &m_items[m_index];
    m_toolbar.SetItem(item, m_index, m_items.size());
    m_toolbar.SetMaximized(IsZoomed() != FALSE);
    ::SetWindowTextW(m_hWnd, item ? item->name.c_str() : i18n::Get(StringId::AppName).c_str());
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

    // Show the toolbar for a moment, so that the user sees which file is shown now.
    m_toolbar.Show();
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

    SIZE available{};
    available.cx = std::max<LONG>(1, work_area.cx - (frame.right - frame.left));
    available.cy = std::max<LONG>(1, work_area.cy - (frame.bottom - frame.top));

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
        ShowItems(std::move(selected), 0, false, true);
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

        ShowItems(std::move(all), index, false, true);
        return;
    }

    ShowItems(std::move(selected), 0, false, true);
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
    if (!foreground)
    {
        return;
    }

    const DWORD foreground_thread = GetWindowThreadProcessId(foreground, nullptr);
    const DWORD target_thread = GetWindowThreadProcessId(m_hWnd, nullptr);
    if (foreground_thread == 0 || target_thread == 0 || foreground_thread == target_thread)
    {
        return;
    }

    if (AttachThreadInput(foreground_thread, target_thread, TRUE))
    {
        SetForegroundWindow(m_hWnd);
        SetFocus();
        AttachThreadInput(foreground_thread, target_thread, FALSE);
    }
}

void PeekWindow::OnPointerHover(bool hovered)
{
    if (hovered)
    {
        m_toolbar.Show();
    }
    else
    {
        m_toolbar.ScheduleHide();
    }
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

void PeekWindow::OnTimer(UINT_PTR timer)
{
    if (timer == kPointerTimerId)
    {
        UpdatePointerState();
    }
}

void PeekWindow::UpdatePointerState()
{
    // The preview is drawn by child windows for videos and shell preview handlers, so the
    // mouse messages never reach this window. The position of the pointer is checked
    // instead, and the toolbar only reacts when the pointer enters or leaves the window.
    POINT cursor{};
    if (!GetCursorPos(&cursor))
    {
        return;
    }

    RECT client{};
    GetClientRect(&client);

    POINT origin{ client.left, client.top };
    ::ClientToScreen(m_hWnd, &origin);

    const RECT screen_rect{ origin.x, origin.y, origin.x + client.right, origin.y + client.bottom };
    const bool inside = PtInRect(&screen_rect, cursor);
    if (inside == m_pointer_inside)
    {
        return;
    }

    m_pointer_inside = inside;
    if (inside)
    {
        m_toolbar.Show();
    }
    else
    {
        m_toolbar.ScheduleHide();
    }
}

void PeekWindow::OnToolbarOpenWith()
{
    OpenWithDefaultApp();
}

void PeekWindow::OnToolbarTogglePin()
{
    m_pinned = !m_pinned;
    m_toolbar.SetPinned(m_pinned);
}

void PeekWindow::OnToolbarMinimize()
{
    ShowWindow(SW_MINIMIZE);
}

void PeekWindow::OnToolbarToggleMaximize()
{
    ShowWindow(IsZoomed() ? SW_RESTORE : SW_MAXIMIZE);
}

void PeekWindow::OnToolbarClose()
{
    Hide();
}

bool PeekWindow::CanRotate() const
{
    return m_preview.CanRotate();
}

void PeekWindow::OnToolbarRotate(int steps)
{
    if (m_preview.Rotate(steps))
    {
        ResizeToPreview();
    }
}

bool PeekWindow::IsPinned() const
{
    return m_pinned;
}

bool PeekWindow::IsWindowMaximized() const
{
    return IsZoomed() != FALSE;
}

std::wstring PeekWindow::OpenWithAppName() const
{
    const FileItem* item = m_preview.CurrentItem();
    if (!item || item->is_folder)
    {
        return {};
    }

    return QueryFriendlyAppName(item->path.extension().wstring());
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
