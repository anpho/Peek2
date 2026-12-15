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

    int CALLBACK EnumFontCallback(const LOGFONTW* font,
                                  const TEXTMETRICW*,
                                  DWORD type,
                                  LPARAM lparam)
    {
        // Skip symbol fonts (Wingdings, Webdings, ...) and vertical variants:
        // their glyphs do not map to normal text.
        if (font->lfCharSet == SYMBOL_CHARSET || font->lfFaceName[0] == L'@')
        {
            return 1;
        }
        (void)type;

        HWND combo = reinterpret_cast<HWND>(lparam);
        const std::wstring name = font->lfFaceName;
        if (name.empty() || name.front() == L'@')
        {
            return 1;
        }
        if (SendMessageW(combo, CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1),
                         reinterpret_cast<LPARAM>(name.c_str())) == CB_ERR)
        {
            SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str()));
        }
        return 1;
    }

    void FillFontList(HWND combo)
    {
        SendMessageW(combo, CB_RESETCONTENT, 0, 0);
        SendMessageW(combo, CB_ADDSTRING, 0,
                     reinterpret_cast<LPARAM>(i18n::Get(StringId::SettingSystemFont).c_str()));

        LOGFONTW log_font{};
        log_font.lfCharSet = DEFAULT_CHARSET;
        HDC dc = GetDC(nullptr);
        if (dc)
        {
            EnumFontFamiliesExW(dc, &log_font, EnumFontCallback,
                                reinterpret_cast<LPARAM>(combo), 0);
            ReleaseDC(nullptr, dc);
        }
    }

    void FillFontSizeList(HWND combo)
    {
        SendMessageW(combo, CB_RESETCONTENT, 0, 0);
        // Font height in pixels at 96 dpi, matching the previewer's unit.
        constexpr int sizes[] = { 8, 9, 10, 11, 12, 14, 16, 18, 20, 24, 28, 32, 40, 48, 56, 72 };
        for (const int size : sizes)
        {
            SendMessageW(combo, CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(std::to_wstring(size).c_str()));
        }
    }

    void FillHighlightThemeList(HWND combo)
    {
        SendMessageW(combo, CB_RESETCONTENT, 0, 0);
        // Order must match markdown::HighlightTheme and PeekSettings.highlight_theme.
        constexpr StringId themes[] = {
            StringId::ThemeGithubLight, StringId::ThemeAtomLight,
            StringId::ThemeGoogleLight, StringId::ThemeGithubDark,
            StringId::ThemeAtomDark, StringId::ThemeVscodeDark,
        };
        for (const StringId theme : themes)
        {
            SendMessageW(combo, CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(i18n::Get(theme).c_str()));
        }
    }

    // Text of a drop-down (non-editable) combo's selected item, or empty.
    std::wstring SelectedComboText(HWND combo)
    {
        const LRESULT index = SendMessageW(combo, CB_GETCURSEL, 0, 0);
        if (index == CB_ERR)
        {
            return {};
        }

        const LRESULT length = SendMessageW(combo, CB_GETLBTEXTLEN, index, 0);
        if (length == CB_ERR || length <= 0)
        {
            return {};
        }

        std::wstring text(static_cast<size_t>(length), L'\0');
        SendMessageW(combo, CB_GETLBTEXT, index, reinterpret_cast<LPARAM>(text.data()));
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
    SetDlgItemTextW(IDC_PEEK_HEADING, i18n::Get(StringId::SettingsHeading).c_str());
    SetDlgItemTextW(IDC_PEEK_ALWAYS_ON_TOP, i18n::Get(StringId::SettingAlwaysOnTop).c_str());
    SetDlgItemTextW(IDC_PEEK_TASKBAR_ICON, i18n::Get(StringId::SettingTaskbarIcon).c_str());
    SetDlgItemTextW(IDC_PEEK_CLOSE_ON_FOCUS_LOSS, i18n::Get(StringId::SettingCloseOnFocusLoss).c_str());
    SetDlgItemTextW(IDC_PEEK_CONFIRM_DELETE, i18n::Get(StringId::SettingConfirmDelete).c_str());
    SetDlgItemTextW(IDC_PEEK_AUTOPLAY, i18n::Get(StringId::SettingAutoPlay).c_str());
    SetDlgItemTextW(IDC_PEEK_START_AT_LOGIN, i18n::Get(StringId::SettingStartAtLogin).c_str());
    SetDlgItemTextW(IDC_PEEK_LOG_ENABLED, i18n::Get(StringId::SettingLogEnabled).c_str());
    SetDlgItemTextW(IDC_PEEK_FONT_FAMILY_LABEL, i18n::Get(StringId::SettingTextFontLabel).c_str());
    SetDlgItemTextW(IDC_PEEK_FONT_SIZE_LABEL, i18n::Get(StringId::SettingTextSizeLabel).c_str());
    SetDlgItemTextW(IDC_PEEK_HIGHLIGHT_THEME_LABEL, i18n::Get(StringId::SettingHighlightThemeLabel).c_str());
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
    Check(m_hWnd, IDC_PEEK_LOG_ENABLED, m_settings.log_enabled);

    HWND font_combo = GetDlgItem(IDC_PEEK_FONT_FAMILY);
    FillFontList(font_combo);
    if (m_settings.text_font_family.empty())
    {
        SendMessageW(font_combo, CB_SETCURSEL, 0, 0);
    }
    else
    {
        const LRESULT found = SendMessageW(font_combo, CB_FINDSTRINGEXACT,
                                           static_cast<WPARAM>(-1),
                                           reinterpret_cast<LPARAM>(m_settings.text_font_family.c_str()));
        SendMessageW(font_combo, CB_SETCURSEL,
                     found == CB_ERR ? 0 : found, 0);
    }
    HWND size_combo = GetDlgItem(IDC_PEEK_FONT_SIZE);
    FillFontSizeList(size_combo);
    const std::wstring size_text = std::to_wstring(m_settings.text_font_size);
    const LRESULT size_found = SendMessageW(size_combo, CB_FINDSTRINGEXACT,
                                            static_cast<WPARAM>(-1),
                                            reinterpret_cast<LPARAM>(size_text.c_str()));
    SendMessageW(size_combo, CB_SETCURSEL, size_found == CB_ERR ? 0 : size_found, 0);

    HWND theme_combo = GetDlgItem(IDC_PEEK_HIGHLIGHT_THEME);
    FillHighlightThemeList(theme_combo);
    SendMessageW(theme_combo, CB_SETCURSEL,
                 static_cast<WPARAM>(std::clamp(m_settings.highlight_theme, 0, 5)), 0);
    UpdateFontPreview();

    m_start_at_login = autostart::IsEnabled();
    Check(m_hWnd, IDC_PEEK_START_AT_LOGIN, m_start_at_login);

    const std::wstring version = ExecutableVersion();
    SetDlgItemTextW(IDC_PEEK_VERSION, version.empty() ? i18n::Get(StringId::AppName).c_str()
                                                      : (i18n::Get(StringId::AppName) + L" " + version).c_str());

    const std::wstring path = PeekSettings::FilePath();
    SetDlgItemTextW(IDC_PEEK_SETTINGS_PATH, path.c_str());
    // Clicking the settings path opens its containing folder in Explorer.
    m_settingsLink.SubclassWindow(GetDlgItem(IDC_PEEK_SETTINGS_PATH));
    std::wstring folder = path;
    const size_t separator = folder.find_last_of(L"\\/");
    if (separator != std::wstring::npos)
    {
        folder.resize(separator);
    }
    m_settingsLink.SetHyperLink(folder.c_str());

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

LRESULT SettingsWindow::OnSettingChanged(WORD, WORD, HWND, BOOL&)
{
    UpdateFontPreview();
    // Settings live in a separate process from the preview window. Save
    // immediately and broadcast a setting-change notification so the running
    // preview applies the new font/theme without waiting for the Close button.
    Persist();
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0,
                        reinterpret_cast<LPARAM>(L"Peek2Settings"),
                        SMTO_ABORTIFHUNG, 500, nullptr);
    return 0;
}

void SettingsWindow::UpdateFontPreview()
{
    HWND preview = GetDlgItem(IDC_PEEK_FONT_PREVIEW);
    if (!preview)
    {
        return;
    }

    const std::wstring family = SelectedComboText(GetDlgItem(IDC_PEEK_FONT_FAMILY));
    const std::wstring size_text = SelectedComboText(GetDlgItem(IDC_PEEK_FONT_SIZE));
    wchar_t* end = nullptr;
    const long parsed = std::wcstol(size_text.c_str(), &end, 10);
    const int height_px = end != size_text.c_str() && (!end || *end == L'\0')
                              ? static_cast<int>(std::clamp(parsed, 8L, 72L))
                              : 16;
    const bool use_default = family.empty();
    HFONT font = CreateFontW(-std::max(8, height_px),
                             0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY,
                             use_default ? FF_DONTCARE : (FIXED_PITCH | FF_MODERN),
                             use_default ? L"" : family.c_str());
    if (font)
    {
        SendMessageW(preview, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        // The preview control does not own the font; replace and destroy the
        // previous one to avoid a GDI leak on every keystroke.
        if (m_preview_font && m_preview_font != font)
        {
            DeleteObject(m_preview_font);
        }
        m_preview_font = font;
    }
    ::InvalidateRect(preview, nullptr, TRUE);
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
    if (m_preview_font)
    {
        DeleteObject(m_preview_font);
        m_preview_font = nullptr;
    }

    m_settings.always_on_top = IsChecked(m_hWnd, IDC_PEEK_ALWAYS_ON_TOP);
    m_settings.show_taskbar_icon = IsChecked(m_hWnd, IDC_PEEK_TASKBAR_ICON);
    m_settings.close_after_losing_focus = IsChecked(m_hWnd, IDC_PEEK_CLOSE_ON_FOCUS_LOSS);
    m_settings.confirm_file_delete = IsChecked(m_hWnd, IDC_PEEK_CONFIRM_DELETE);
    m_settings.auto_play_media = IsChecked(m_hWnd, IDC_PEEK_AUTOPLAY);
    m_settings.log_enabled = IsChecked(m_hWnd, IDC_PEEK_LOG_ENABLED);

    m_settings.text_font_family = SelectedComboText(GetDlgItem(IDC_PEEK_FONT_FAMILY));

    const std::wstring size_text = SelectedComboText(GetDlgItem(IDC_PEEK_FONT_SIZE));
    wchar_t* end = nullptr;
    const long parsed = std::wcstol(size_text.c_str(), &end, 10);
    if (end != size_text.c_str() && (!end || *end == L'\0'))
    {
        m_settings.text_font_size = static_cast<int>(std::clamp(parsed, 8L, 72L));
    }

    const LRESULT theme_index = SendMessageW(GetDlgItem(IDC_PEEK_HIGHLIGHT_THEME), CB_GETCURSEL, 0, 0);
    m_settings.highlight_theme = theme_index == CB_ERR ? 0 : static_cast<int>(std::clamp<LRESULT>(theme_index, 0, 5));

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
