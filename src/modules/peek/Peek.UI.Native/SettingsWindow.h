#pragma once

#include "Settings/PeekSettings.h"
#include "resource.h"

#include <atlctrlx.h>

// The settings of the preview. It replaces the removed WinUI settings application and edits
// %LOCALAPPDATA%\anpho\Peek2\settings.json.
//
// Uses the standard Windows title bar (including its close button).
class SettingsWindow : public CDialogImpl<SettingsWindow>
{
public:
    enum
    {
        IDD = IDD_PEEK_SETTINGS
    };

    BEGIN_MSG_MAP(SettingsWindow)
        MESSAGE_HANDLER(WM_INITDIALOG, OnInitDialog)
        COMMAND_ID_HANDLER(IDOK, OnCloseCommand)
        COMMAND_ID_HANDLER(IDCANCEL, OnCloseCommand)
        COMMAND_HANDLER(IDC_PEEK_FONT_FAMILY, CBN_SELCHANGE, OnSettingChanged)
        COMMAND_HANDLER(IDC_PEEK_FONT_SIZE, CBN_SELCHANGE, OnSettingChanged)
        COMMAND_HANDLER(IDC_PEEK_HIGHLIGHT_THEME, CBN_SELCHANGE, OnSettingChanged)
        COMMAND_HANDLER(IDC_PEEK_ALWAYS_ON_TOP, BN_CLICKED, OnSettingChanged)
        COMMAND_HANDLER(IDC_PEEK_TASKBAR_ICON, BN_CLICKED, OnSettingChanged)
        COMMAND_HANDLER(IDC_PEEK_CLOSE_ON_FOCUS_LOSS, BN_CLICKED, OnSettingChanged)
        COMMAND_HANDLER(IDC_PEEK_CONFIRM_DELETE, BN_CLICKED, OnSettingChanged)
        COMMAND_HANDLER(IDC_PEEK_AUTOPLAY, BN_CLICKED, OnSettingChanged)
        COMMAND_HANDLER(IDC_PEEK_LOG_ENABLED, BN_CLICKED, OnSettingChanged)
        COMMAND_HANDLER(IDC_PEEK_START_AT_LOGIN, BN_CLICKED, OnSettingChanged)
        MSG_WM_CLOSE(OnClose)
    END_MSG_MAP()

    void ShowModal(HWND parent);

private:
    PeekSettings m_settings;
    bool m_start_at_login = false;
    WTL::CHyperLink m_settingsLink;
    HFONT m_preview_font = nullptr;

    LRESULT OnInitDialog(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnCloseCommand(WORD, WORD, HWND, BOOL&);
    LRESULT OnSettingChanged(WORD, WORD, HWND, BOOL&);
    void OnClose();
    void UpdateFontPreview();
    void Persist();

    // Writes the texts of the dialog in the language of the user.
    void ApplyTexts();
};
