#include "pch.h"
#include "SettingsWindow.h"
#include "AutoStart.h"
#include "Localization.h"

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

void SettingsWindow::ApplyTexts()
{
    SetDlgItemTextW(IDC_PEEK_HEADER, i18n::Get(StringId::SettingsTitle).c_str());
    SetDlgItemTextW(IDC_PEEK_HEADING, i18n::Get(StringId::SettingsHeading).c_str());
    SetDlgItemTextW(IDC_PEEK_ALWAYS_ON_TOP, i18n::Get(StringId::SettingAlwaysOnTop).c_str());
    SetDlgItemTextW(IDC_PEEK_TASKBAR_ICON, i18n::Get(StringId::SettingTaskbarIcon).c_str());
    SetDlgItemTextW(IDC_PEEK_CLOSE_ON_FOCUS_LOSS, i18n::Get(StringId::SettingCloseOnFocusLoss).c_str());
    SetDlgItemTextW(IDC_PEEK_CONFIRM_DELETE, i18n::Get(StringId::SettingConfirmDelete).c_str());
    SetDlgItemTextW(IDC_PEEK_AUTOPLAY, i18n::Get(StringId::SettingAutoPlay).c_str());
    SetDlgItemTextW(IDC_PEEK_START_AT_LOGIN, i18n::Get(StringId::SettingStartAtLogin).c_str());
    SetDlgItemTextW(IDC_PEEK_VERSION_LABEL, i18n::Get(StringId::VersionLabel).c_str());
    SetDlgItemTextW(IDC_PEEK_SETTINGS_FILE_LABEL, i18n::Get(StringId::SettingsFileLabel).c_str());
    SetDlgItemTextW(IDC_PEEK_BASED_ON, i18n::Get(StringId::BasedOnLabel).c_str());
    SetDlgItemTextW(IDC_PEEK_HOTKEY, i18n::Get(StringId::HotkeyHint).c_str());
    SetDlgItemTextW(IDOK, i18n::Get(StringId::CloseButton).c_str());
    ::SetWindowTextW(m_hWnd, i18n::Get(StringId::SettingsTitle).c_str());
}

LRESULT SettingsWindow::OnInitDialog(UINT, WPARAM, LPARAM, BOOL&)
{
    ApplyTexts();

    Check(m_hWnd, IDC_PEEK_ALWAYS_ON_TOP, m_settings.always_on_top);
    Check(m_hWnd, IDC_PEEK_TASKBAR_ICON, m_settings.show_taskbar_icon);
    Check(m_hWnd, IDC_PEEK_CLOSE_ON_FOCUS_LOSS, m_settings.close_after_losing_focus);
    Check(m_hWnd, IDC_PEEK_CONFIRM_DELETE, m_settings.confirm_file_delete);
    Check(m_hWnd, IDC_PEEK_AUTOPLAY, m_settings.auto_play_media);

    m_start_at_login = autostart::IsEnabled();
    Check(m_hWnd, IDC_PEEK_START_AT_LOGIN, m_start_at_login);

    const std::wstring version = ExecutableVersion();
    SetDlgItemTextW(IDC_PEEK_VERSION, version.empty() ? i18n::Get(StringId::AppName).c_str()
                                                      : (i18n::Get(StringId::AppName) + L" " + version).c_str());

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

void SettingsWindow::OnLButtonDown(UINT, CPoint point)
{
    // The header of the dialog takes the place of the title bar: it moves the dialog.
    HWND header = GetDlgItem(IDC_PEEK_HEADER);
    if (header)
    {
        RECT rect{};
        ::GetWindowRect(header, &rect);

        POINT screen{ point.x, point.y };
        ::ClientToScreen(m_hWnd, &screen);

        if (PtInRect(&rect, screen))
        {
            ::SendMessageW(m_hWnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
            return;
        }
    }
}

void SettingsWindow::OnLButtonDoubleClick(UINT, CPoint point)
{
    OnLButtonDown(0, point);
}

void SettingsWindow::Persist()
{
    m_settings.always_on_top = IsChecked(m_hWnd, IDC_PEEK_ALWAYS_ON_TOP);
    m_settings.show_taskbar_icon = IsChecked(m_hWnd, IDC_PEEK_TASKBAR_ICON);
    m_settings.close_after_losing_focus = IsChecked(m_hWnd, IDC_PEEK_CLOSE_ON_FOCUS_LOSS);
    m_settings.confirm_file_delete = IsChecked(m_hWnd, IDC_PEEK_CONFIRM_DELETE);
    m_settings.auto_play_media = IsChecked(m_hWnd, IDC_PEEK_AUTOPLAY);
    m_settings.Save();

    // The entry is written to the registry of the current user, so it takes effect for this
    // user only and does not need any privileges.
    const bool start_at_login = IsChecked(m_hWnd, IDC_PEEK_START_AT_LOGIN);
    if (start_at_login != m_start_at_login)
    {
        if (autostart::SetEnabled(start_at_login))
        {
            m_start_at_login = start_at_login;
        }
        else
        {
            // The entry could not be written, so the checkbox goes back to its old state.
            Check(m_hWnd, IDC_PEEK_START_AT_LOGIN, m_start_at_login);
        }
    }
}
