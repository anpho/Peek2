#pragma once

#include "AppMessages.h"
#include "KeyboardHook.h"
#include "Preview/ActionToolbar.h"
#include "Preview/PreviewHost.h"
#include "Settings/PeekSettings.h"

// The preview window.
//
// The standard Windows title bar is always used: the file name, dragging, snapping and
// the system buttons all belong to the native caption. Actions the caption cannot host
// (open with, pin, rotate) live in a small floating toolbar in the preview area.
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
        MESSAGE_HANDLER(WM_EXITSIZEMOVE, OnExitSizeMove)
        MSG_WM_PAINT(OnPaint)
        MSG_WM_ERASEBKGND(OnEraseBackground)
        MSG_WM_CLOSE(OnClose)
        MSG_WM_ACTIVATE(OnActivate)
        MSG_WM_KEYDOWN(OnKeyDown)
        MSG_WM_GETMINMAXINFO(OnGetMinMaxInfo)
        MESSAGE_HANDLER(WM_SYSCOMMAND, OnSysCommand)
        MESSAGE_HANDLER(WM_TIMER, OnTimer)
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
    void OnPreviewAction(int action) override;
    void OnPreviewSizeChanged() override;

private:
    void ApplyWindowSizeMode();
    PeekSettings m_settings;
    PreviewHost m_preview;
    LowLevelKeyboardHook m_keyboard_hook;
    ActionToolbar m_toolbar;

    std::vector<FileItem> m_items;
    size_t m_index = 0;
    ULONGLONG m_last_navigation_tick = 0;
    bool m_exit_on_close = false;
    bool m_visible = false;
    bool m_delete_dialog_open = false;
    bool m_dark_mode = false;
    bool m_pinned = false;
    bool m_user_sized = false;
    bool m_programmatic_resize = false;
    bool m_pointer_inside = false;
    POINT m_last_cursor{};
    ULONGLONG m_last_toolbar_activity = 0;
    int m_raise_attempts = 0;
    std::wstring m_open_with_app;
    std::wstring m_title;
    // Building the info tip reads the file, the Shell property store and the authenticode
    // signature. Cache it per file so resizes and hover activity do not repeat that work.
    std::wstring m_info_path;
    std::wstring m_info_text;

    // The size of the window the current content needs. The window must not become
    // smaller than this, otherwise an empty border would show up around the content.
    SIZE m_content_window_size{};

    int OnCreate(LPCREATESTRUCT);
    void OnDestroy();
    void OnSize(UINT, CSize);
    LRESULT OnExitSizeMove(UINT, WPARAM, LPARAM, BOOL&);
    void OnPaint(HDC);
    BOOL OnEraseBackground(HDC);
    void OnClose();
    void OnActivate(UINT, BOOL, HWND);
    void OnKeyDown(UINT, UINT, UINT);
    void OnGetMinMaxInfo(LPMINMAXINFO);

    LRESULT OnSysCommand(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnTimer(UINT, WPARAM, LPARAM, BOOL&);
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
    void ActivateAction(ActionToolbar::Part part);
    void UpdateToolbarState();
    void OnToolbarActivity();
    void UpdateToolbarVisibility();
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
