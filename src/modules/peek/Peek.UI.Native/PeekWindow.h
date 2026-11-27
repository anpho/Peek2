#pragma once

#include "AppMessages.h"
#include "Preview/PreviewHost.h"
#include "Settings/PeekSettings.h"

class PeekWindow : public CWindowImpl<PeekWindow>
{
public:
    DECLARE_WND_CLASS(L"Peek.MainWindow")

    BOOL PreTranslateMessage(MSG*) { return FALSE; }

    bool Create(const PeekSettings& settings);
    void ShowItems(std::vector<FileItem> items, size_t index, bool exit_on_close);
    void Hide();

    BEGIN_MSG_MAP(PeekWindow)
        MSG_WM_CREATE(OnCreate)
        MSG_WM_DESTROY(OnDestroy)
        MSG_WM_SIZE(OnSize)
        MSG_WM_CLOSE(OnClose)
        MSG_WM_ACTIVATE(OnActivate)
        MSG_WM_KEYDOWN(OnKeyDown)
        MSG_WM_GETMINMAXINFO(OnGetMinMaxInfo)
        MESSAGE_HANDLER(WM_APP_SHOW_PEEK, OnAppShow)
        MESSAGE_HANDLER(WM_APP_TERMINATE_PEEK, OnAppTerminate)
        MESSAGE_HANDLER(WM_APP_RUNNER_EXIT, OnRunnerExit)
    END_MSG_MAP()

private:
    PeekSettings m_settings;
    PreviewHost m_preview;
    std::vector<FileItem> m_items;
    size_t m_index = 0;
    bool m_exit_on_close = false;
    bool m_visible = false;

    int OnCreate(LPCREATESTRUCT);
    void OnDestroy();
    void OnSize(UINT, CSize);
    void OnClose();
    void OnActivate(UINT, BOOL, HWND);
    void OnKeyDown(UINT, UINT, UINT);
    void OnGetMinMaxInfo(LPMINMAXINFO);

    LRESULT OnAppShow(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnAppTerminate(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnRunnerExit(UINT, WPARAM, LPARAM, BOOL&);

    void ApplySettings();
    void UpdateTitle();
    void ResizeToPreview();
    void CenterOnForegroundMonitor(int width, int height);
    void ShowCurrentSelection(HWND foreground_window);
};
