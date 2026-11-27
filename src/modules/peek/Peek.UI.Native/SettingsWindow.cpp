#include "pch.h"
#include "SettingsWindow.h"

#include "resource.h"

#include <winver.h>

namespace
{
    std::wstring ExecutableVersion()
    {
        wchar_t path[MAX_PATH]{};
        if (GetModuleFileNameW(nullptr, path, ARRAYSIZE(path)) == 0)
        {
            return {};
        }

        DWORD ignored = 0;
        const DWORD size = GetFileVersionInfoSizeW(path, &ignored);
        if (size == 0)
        {
            return {};
        }

        std::vector<BYTE> data(size);
        if (!GetFileVersionInfoW(path, 0, size, data.data()))
        {
            return {};
        }

        VS_FIXEDFILEINFO* info = nullptr;
        UINT length = 0;
        if (!VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &length) || !info)
        {
            return {};
        }

        wchar_t text[64]{};
        swprintf_s(text,
                   L"%u.%u.%u",
                   HIWORD(info->dwFileVersionMS),
                   LOWORD(info->dwFileVersionMS),
                   HIWORD(info->dwFileVersionLS));
        return text;
    }

    void Check(HWND dialog, int id, bool value)
    {
        CheckDlgButton(dialog, id, value ? BST_CHECKED : BST_UNCHECKED);
    }

    bool IsChecked(HWND dialog, int id)
    {
        return IsDlgButtonChecked(dialog, id) == BST_CHECKED;
    }
}

void SettingsWindow::ShowModal(HWND parent)
{
    m_settings = PeekSettings::Load();
    DoModal(parent);
}

LRESULT SettingsWindow::OnInitDialog(UINT, WPARAM, LPARAM, BOOL&)
{
    Check(m_hWnd, IDC_PEEK_ALWAYS_ON_TOP, m_settings.always_on_top);
    Check(m_hWnd, IDC_PEEK_TASKBAR_ICON, m_settings.show_taskbar_icon);
    Check(m_hWnd, IDC_PEEK_CLOSE_ON_FOCUS_LOSS, m_settings.close_after_losing_focus);
    Check(m_hWnd, IDC_PEEK_CONFIRM_DELETE, m_settings.confirm_file_delete);
    Check(m_hWnd, IDC_PEEK_AUTOPLAY, m_settings.auto_play_media);

    const std::wstring version = ExecutableVersion();
    SetDlgItemTextW(IDC_PEEK_VERSION, version.empty() ? L"Peek" : (L"Peek " + version).c_str());

    const std::wstring path = PeekSettings::FilePath();
    SetDlgItemTextW(IDC_PEEK_SETTINGS_PATH, path.c_str());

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

    CenterWindow(GetForegroundWindow());
    return TRUE;
}

LRESULT SettingsWindow::OnCloseCommand(WORD, WORD, HWND, BOOL&)
{
    Persist();
    EndDialog(IDOK);
    return 0;
}

void SettingsWindow::OnClose()
{
    Persist();
    EndDialog(IDCANCEL);
}

void SettingsWindow::Persist()
{
    m_settings.always_on_top = IsChecked(m_hWnd, IDC_PEEK_ALWAYS_ON_TOP);
    m_settings.show_taskbar_icon = IsChecked(m_hWnd, IDC_PEEK_TASKBAR_ICON);
    m_settings.close_after_losing_focus = IsChecked(m_hWnd, IDC_PEEK_CLOSE_ON_FOCUS_LOSS);
    m_settings.confirm_file_delete = IsChecked(m_hWnd, IDC_PEEK_CONFIRM_DELETE);
    m_settings.auto_play_media = IsChecked(m_hWnd, IDC_PEEK_AUTOPLAY);
    m_settings.Save();
}
