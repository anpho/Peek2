#pragma once

#include "Settings/PeekSettings.h"
#include "resource.h"

// The settings of the preview. It replaces the removed WinUI settings application and edits
// %LOCALAPPDATA%\Microsoft\PowerToys\Peek\settings.json.
//
// The dialog has no title bar: its header carries the title and the close button and moves
// the dialog around.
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
        COMMAND_ID_HANDLER(IDC_PEEK_CLOSE_HEADER, OnCloseCommand)
        MSG_WM_CLOSE(OnClose)
        MSG_WM_LBUTTONDOWN(OnLButtonDown)
        MSG_WM_LBUTTONDBLCLK(OnLButtonDoubleClick)
    END_MSG_MAP()

    void ShowModal(HWND parent);

private:
    PeekSettings m_settings;
    bool m_start_at_login = false;

    LRESULT OnInitDialog(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnCloseCommand(WORD, WORD, HWND, BOOL&);
    void OnClose();
    void OnLButtonDown(UINT, CPoint);
    void OnLButtonDoubleClick(UINT, CPoint);
    void Persist();

    // Writes the texts of the dialog in the language of the user.
    void ApplyTexts();
};
