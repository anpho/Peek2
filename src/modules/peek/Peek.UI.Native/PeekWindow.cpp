#include "pch.h"
#include "PeekWindow.h"

#include "Shell/ShellSelection.h"

namespace
{
    constexpr int kMinWidth = 500;
    constexpr int kMinHeight = 320;

    SIZE ClampToMonitor(HWND reference, SIZE preferred)
    {
        const HMONITOR monitor = MonitorFromWindow(reference, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (!GetMonitorInfoW(monitor, &info))
        {
            return preferred;
        }

        const int max_width = static_cast<int>((info.rcWork.right - info.rcWork.left) * 0.80);
        const int max_height = static_cast<int>((info.rcWork.bottom - info.rcWork.top) * 0.80);

        SIZE result{};
        result.cx = std::clamp(static_cast<int>(preferred.cx), kMinWidth, std::max(kMinWidth, max_width));
        result.cy = std::clamp(static_cast<int>(preferred.cy), kMinHeight, std::max(kMinHeight, max_height));
        return result;
    }
}

bool PeekWindow::Create(const PeekSettings& settings)
{
    m_settings = settings;

    RECT initial{ 0, 0, 800, 600 };
    if (!CWindowImpl::Create(nullptr, initial, L"Peek", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, 0))
    {
        return false;
    }

    ApplySettings();
    return true;
}

int PeekWindow::OnCreate(LPCREATESTRUCT)
{
    RECT client{};
    GetClientRect(&client);
    if (!m_preview.Create(m_hWnd, client, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN))
    {
        return -1;
    }

    return 0;
}

void PeekWindow::OnDestroy()
{
    PostQuitMessage(0);
}

void PeekWindow::OnSize(UINT, CSize)
{
    if (m_preview.IsWindow())
    {
        RECT client{};
        GetClientRect(&client);
        m_preview.SetWindowPos(nullptr, 0, 0, client.right - client.left, client.bottom - client.top, SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

void PeekWindow::OnClose()
{
    if (m_exit_on_close)
    {
        DestroyWindow();
    }
    else
    {
        Hide();
    }
}

void PeekWindow::OnActivate(UINT state, BOOL, HWND)
{
    if (state == WA_INACTIVE && m_visible && m_settings.close_after_losing_focus)
    {
        Hide();
    }
}

void PeekWindow::OnKeyDown(UINT key, UINT, UINT)
{
    const bool control = (GetKeyState(VK_CONTROL) & 0x8000) != 0;

    if ((control && key == 'W') || key == VK_ESCAPE)
    {
        Hide();
        return;
    }

    if (key == VK_LEFT)
    {
        if (m_preview.Navigate(-1))
        {
            UpdateTitle();
            ResizeToPreview();
        }
    }
    else if (key == VK_RIGHT)
    {
        if (m_preview.Navigate(1))
        {
            UpdateTitle();
            ResizeToPreview();
        }
    }
}

void PeekWindow::OnGetMinMaxInfo(LPMINMAXINFO info)
{
    UINT dpi = IsWindow() ? GetDpiForWindow(m_hWnd) : 96;
    if (dpi == 0)
    {
        dpi = 96;
    }

    info->ptMinTrackSize.x = MulDiv(kMinWidth, dpi, 96);
    info->ptMinTrackSize.y = MulDiv(kMinHeight, dpi, 96);
}

void PeekWindow::ShowItems(std::vector<FileItem> items, size_t index, bool exit_on_close)
{
    m_exit_on_close = exit_on_close;
    m_items = std::move(items);
    m_index = m_items.empty() ? 0 : std::min(index, m_items.size() - 1);

    if (m_items.empty())
    {
        m_preview.Clear();
        SetWindowTextW(L"Peek");
    }
    else
    {
        m_preview.SetItems(m_items, m_index);
        UpdateTitle();
    }

    ResizeToPreview();
    ShowWindow(IsIconic() || IsZoomed() ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(m_hWnd);
    m_visible = true;
}

void PeekWindow::Hide()
{
    if (IsWindow())
    {
        ShowWindow(SW_HIDE);
    }

    m_visible = false;
    if (m_exit_on_close)
    {
        DestroyWindow();
    }
}

void PeekWindow::ApplySettings()
{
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

void PeekWindow::UpdateTitle()
{
    if (const auto* item = m_preview.CurrentItem())
    {
        const auto count = m_preview.ItemCount();
        if (count > 1)
        {
            wchar_t suffix[64]{};
            swprintf_s(suffix, L"  (%zu/%zu)", m_preview.CurrentIndex() + 1, count);
            SetWindowTextW((item->name + suffix).c_str());
        }
        else
        {
            SetWindowTextW(item->name.c_str());
        }
    }
    else
    {
        SetWindowTextW(L"Peek");
    }
}

void PeekWindow::ResizeToPreview()
{
    if (IsZoomed())
    {
        ShowWindow(SW_RESTORE);
    }

    SIZE preferred = m_preview.PreferredSize();
    preferred = ClampToMonitor(GetForegroundWindow(), preferred);

    UINT dpi = GetDpiForWindow(m_hWnd);
    if (dpi == 0)
    {
        dpi = 96;
    }

    RECT rect{ 0, 0, preferred.cx, preferred.cy };
    AdjustWindowRectExForDpi(&rect,
                             static_cast<DWORD>(GetWindowLongPtrW(GWL_STYLE)),
                             FALSE,
                             static_cast<DWORD>(GetWindowLongPtrW(GWL_EXSTYLE)),
                             dpi);

    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    CenterOnForegroundMonitor(width, height);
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

    size_t index = 0;
    if (!all.empty())
    {
        const auto found = std::find_if(all.begin(), all.end(), [&](const FileItem& item) {
            return _wcsicmp(item.path.c_str(), selected.front().path.c_str()) == 0;
        });
        if (found != all.end())
        {
            index = static_cast<size_t>(std::distance(all.begin(), found));
        }

        ShowItems(std::move(all), index, false);
        return;
    }

    ShowItems(std::move(selected), 0, false);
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
        const auto* current = m_preview.CurrentItem();
        if (selected.size() == 1 && current && _wcsicmp(selected.front().path.c_str(), current->path.c_str()) == 0)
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
