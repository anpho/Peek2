#pragma once

#include "AppMessages.h"
#include "KeyboardHook.h"
#include "Preview/PreviewHost.h"
#include "Settings/PeekSettings.h"
#include "TitleBar.h"

class PeekWindow : public CWindowImpl<PeekWindow>
{
public:
    DECLARE_WND_CLASS_EX(L"Peek.MainWindow", CS_HREDRAW | CS_VREDRAW, COLOR_WINDOW)

    BOOL PreTranslateMessage(MSG*) { return FALSE; }

    bool Create(const PeekSettings& settings);
    void ShowItems(std::vector<FileItem> items, size_t index, bool exit_on_close, bool space_mode = false);
    void Hide();

    BEGIN_MSG_MAP(PeekWindow)
        MSG_WM_CREATE(OnCreate)
        MSG_WM_DESTROY(OnDestroy)
        MSG_WM_SIZE(OnSize)
        MSG_WM_PAINT(OnPaint)
        MSG_WM_ERASEBKGND(OnEraseBackground)
        MSG_WM_CLOSE(OnClose)
        MSG_WM_ACTIVATE(OnActivate)
        MSG_WM_KEYDOWN(OnKeyDown)
        MSG_WM_GETMINMAXINFO(OnGetMinMaxInfo)
        MSG_WM_MOUSEMOVE(OnMouseMove)
        MSG_WM_MOUSELEAVE(OnMouseLeave)
        MSG_WM_LBUTTONUP(OnLButtonUp)
        MESSAGE_HANDLER(WM_NCHITTEST, OnNcHitTest)
        MESSAGE_HANDLER(WM_SETCURSOR, OnSetCursor)
        MESSAGE_HANDLER(WM_MOUSEWHEEL, OnMouseWheel)
        MESSAGE_HANDLER(WM_DPICHANGED, OnDpiChanged)
        MESSAGE_HANDLER(WM_SETTINGCHANGE, OnSettingChange)
        MESSAGE_HANDLER(WM_APP_SHOW_PEEK, OnAppShow)
        MESSAGE_HANDLER(WM_APP_TERMINATE_PEEK, OnAppTerminate)
        MESSAGE_HANDLER(WM_APP_RUNNER_EXIT, OnRunnerExit)
        MESSAGE_HANDLER(WM_APP_KEY_COMMAND, OnKeyCommand)
    END_MSG_MAP()

private:
    PeekSettings m_settings;
    PreviewHost m_preview;
    TitleBar m_titlebar;
    LowLevelKeyboardHook m_keyboard_hook;

    std::vector<FileItem> m_items;
    size_t m_index = 0;
    ULONGLONG m_last_navigation_tick = 0;
    bool m_exit_on_close = false;
    bool m_visible = false;
    bool m_delete_dialog_open = false;
    bool m_dark_mode = false;
    bool m_tracking_leave = false;

    int OnCreate(LPCREATESTRUCT);
    void OnDestroy();
    void OnSize(UINT, CSize);
    void OnPaint(HDC);
    BOOL OnEraseBackground(HDC);
    void OnClose();
    void OnActivate(UINT, BOOL, HWND);
    void OnKeyDown(UINT, UINT, UINT);
    void OnGetMinMaxInfo(LPMINMAXINFO);
    void OnMouseMove(UINT, CPoint);
    void OnMouseLeave();
    void OnLButtonUp(UINT, CPoint);

    LRESULT OnNcHitTest(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnSetCursor(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnMouseWheel(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnDpiChanged(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnSettingChange(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnAppShow(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnAppTerminate(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnRunnerExit(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnKeyCommand(UINT, WPARAM, LPARAM, BOOL&);

    void ApplySettings();
    void UpdateTitleBar();
    void RefreshPreview();
    void Navigate(int delta);
    void DeleteCurrentItem();
    bool ConfirmDelete(const FileItem& item);
    void ShowDeleteError(int error_code);
    void OpenWithDefaultApp();
    void LayoutChildren();
    void ResizeToPreview();
    void CenterOnForegroundMonitor(int width, int height);
    void ForceForeground();
    bool ItemsMatch(const FileItem& left, const FileItem& right) const;
    void ShowCurrentSelection(HWND foreground_window);
    void UpdateHotPart(POINT client_point);
    void ResetHotPart();
    void TogglePinned();
};
