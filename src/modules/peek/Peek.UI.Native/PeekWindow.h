#pragma once

#include "AppMessages.h"
#include "TitleBar.h"
#include "KeyboardHook.h"
#include "Preview/PreviewHost.h"
#include "Settings/PeekSettings.h"

// The preview window.
//
// The window keeps its resizing frame, but the caption is drawn by the window itself: the
// desktop window manager ignores non-client drawing, so a title bar painted there would
// never show up. That gives the file name, the system buttons and the extra actions (open
// with, pin, rotate) in one strip, and nothing covers the preview.
class PeekWindow : public CWindowImpl<PeekWindow>,
                   public PreviewHost::Delegate
{
public:
    DECLARE_WND_CLASS_EX(L"Peek.MainWindow", CS_HREDRAW | CS_VREDRAW, COLOR_WINDOW)

    BOOL PreTranslateMessage(MSG*) { return FALSE; }

    bool Create(const PeekSettings& settings);
    void ShowItems(std::vector<FileItem> items, size_t index, bool exit_on_close);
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
        MESSAGE_HANDLER(WM_SYSCOMMAND, OnSysCommand)
        MESSAGE_HANDLER(WM_NCCALCSIZE, OnNcCalcSize)
        MESSAGE_HANDLER(WM_NCHITTEST, OnNcHitTest)
        MESSAGE_HANDLER(WM_NCLBUTTONDOWN, OnNcLButtonDown)
        MESSAGE_HANDLER(WM_NCLBUTTONDBLCLK, OnNcLButtonDblClk)
        MESSAGE_HANDLER(WM_TIMER, OnTimer)
        MESSAGE_HANDLER(WM_NCMOUSEMOVE, OnNcMouseMove)
        MESSAGE_HANDLER(WM_NCMOUSELEAVE, OnNcMouseLeave)
        MESSAGE_HANDLER(WM_MOUSEWHEEL, OnMouseWheel)
        MESSAGE_HANDLER(WM_DPICHANGED, OnDpiChanged)
        MESSAGE_HANDLER(WM_SETTINGCHANGE, OnSettingChange)
        MESSAGE_HANDLER(WM_APP_SHOW_PEEK, OnAppShow)
        MESSAGE_HANDLER(WM_APP_TERMINATE_PEEK, OnAppTerminate)
        MESSAGE_HANDLER(WM_APP_RUNNER_EXIT, OnRunnerExit)
        MESSAGE_HANDLER(WM_APP_KEY_COMMAND, OnKeyCommand)
    END_MSG_MAP()

    // PreviewHost::Delegate
    void OnPointerHover(bool hovered) override;
    void OnPreviewSizeChanged() override;

private:
    PeekSettings m_settings;
    PreviewHost m_preview;
    LowLevelKeyboardHook m_keyboard_hook;
    TitleBar m_titlebar;

    std::vector<FileItem> m_items;
    size_t m_index = 0;
    ULONGLONG m_last_navigation_tick = 0;
    bool m_exit_on_close = false;
    bool m_visible = false;
    bool m_delete_dialog_open = false;
    bool m_dark_mode = false;
    bool m_pinned = false;
    bool m_tracking_caption_mouse = false;
    int m_raise_attempts = 0;
    std::wstring m_open_with_app;
    std::wstring m_title;

    // The size of the window the current content needs. The window must not become
    // smaller than this, otherwise an empty border would show up around the content.
    SIZE m_content_window_size{};

    int OnCreate(LPCREATESTRUCT);
    void OnDestroy();
    void OnSize(UINT, CSize);
    void OnPaint(HDC);
    BOOL OnEraseBackground(HDC);
    void OnClose();
    void OnActivate(UINT, BOOL, HWND);
    void OnKeyDown(UINT, UINT, UINT);
    void OnGetMinMaxInfo(LPMINMAXINFO);

    LRESULT OnSysCommand(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnTimer(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnNcCalcSize(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnNcHitTest(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnNcLButtonDown(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnNcLButtonDblClk(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnNcMouseMove(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnNcMouseLeave(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnMouseWheel(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnDpiChanged(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnSettingChange(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnAppShow(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnAppTerminate(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnRunnerExit(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnKeyCommand(UINT, WPARAM, LPARAM, BOOL&);

    void ApplySettings();
    void UpdateSystemMenu();
    void TogglePin();
    void Rotate(int steps);
    void ActivateTitleBarAction(TitleBar::Part part);
    void PaintTitleBar(HDC dc);
    void UpdateTitleBarState();
    void RefreshPreview();
    UINT TargetDpi() const;
    void Navigate(int delta);
    void DeleteCurrentItem();
    bool ConfirmDelete(const FileItem& item);
    void ShowDeleteError(int error_code);
    void OpenWithDefaultApp();
    void LayoutChildren();
    void ResizeToPreview();
    void CenterOnForegroundMonitor(int width, int height);
    void RaiseAboveVisibleWindows();
    void ForceForeground();
    bool ItemsMatch(const FileItem& left, const FileItem& right) const;
    void ShowCurrentSelection(HWND foreground_window);
};
