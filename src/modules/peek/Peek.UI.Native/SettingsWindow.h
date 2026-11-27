#pragma once

#include "Settings/PeekSettings.h"
#include "resource.h"

// Small native settings surface for the Peek-only build. It replaces the removed WinUI
// settings application and edits %LOCALAPPDATA%\Microsoft\PowerToys\Peek\settings.json.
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
        MSG_WM_CLOSE(OnClose)
    END_MSG_MAP()

    void ShowModal(HWND parent);

private:
    PeekSettings m_settings;

    LRESULT OnInitDialog(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnCloseCommand(WORD, WORD, HWND, BOOL&);
    void OnClose();
    void Persist();
};
