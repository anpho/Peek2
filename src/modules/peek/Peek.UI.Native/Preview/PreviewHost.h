#pragma once

#include "IPreviewer.h"

class PreviewHost : public CWindowImpl<PreviewHost>
{
public:
    DECLARE_WND_CLASS_EX(L"Peek.PreviewHost", CS_HREDRAW | CS_VREDRAW, COLOR_WINDOW)

    BOOL PreTranslateMessage(MSG*) { return FALSE; }

    void SetItem(const FileItem& item);
    void Clear();
    void SetMediaAutoPlay(bool auto_play) { m_auto_play_media = auto_play; }

    const FileItem* CurrentItem() const { return m_item ? &*m_item : nullptr; }
    SIZE PreferredSize() const;

    BEGIN_MSG_MAP(PreviewHost)
        MSG_WM_CREATE(OnCreate)
        MSG_WM_DESTROY(OnDestroy)
        MSG_WM_ERASEBKGND(OnEraseBackground)
        MSG_WM_PAINT(OnPaint)
        MSG_WM_SIZE(OnSize)
        MSG_WM_KEYDOWN(OnKeyDown)
        MSG_WM_LBUTTONDOWN(OnLButtonDown)
        MSG_WM_LBUTTONUP(OnLButtonUp)
        MSG_WM_MOUSEMOVE(OnMouseMove)
        MSG_WM_MOUSELEAVE(OnMouseLeave)
        MSG_WM_CAPTURECHANGED(OnCaptureChanged)
        MSG_WM_MOUSEWHEEL(OnMouseWheel)
    END_MSG_MAP()

private:
    std::optional<FileItem> m_item;
    std::unique_ptr<IPreviewer> m_previewer;
    HWND m_host = nullptr;
    bool m_auto_play_media = true;
    bool m_mouse_tracked = false;
    bool m_dragging = false;

    int OnCreate(LPCREATESTRUCT);
    void OnDestroy();
    BOOL OnEraseBackground(HDC);
    void OnPaint(HDC);
    void OnSize(UINT, CSize);
    void OnKeyDown(UINT, UINT, UINT);
    void OnLButtonDown(UINT, CPoint);
    void OnLButtonUp(UINT, CPoint);
    void OnMouseMove(UINT, CPoint);
    void OnMouseLeave();
    void OnCaptureChanged(HWND);
    BOOL OnMouseWheel(UINT, short, CPoint);

    void CreatePreviewer();
    void DestroyPreviewer();
};
