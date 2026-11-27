#pragma once

#include "IPreviewer.h"

class PreviewHost : public CWindowImpl<PreviewHost>
{
public:
    DECLARE_WND_CLASS(L"Peek.PreviewHost")

    BOOL PreTranslateMessage(MSG*) { return FALSE; }

    void SetItems(std::vector<FileItem> items, size_t index);
    void Clear();
    bool Navigate(int delta);

    const FileItem* CurrentItem() const;
    size_t CurrentIndex() const { return m_index; }
    size_t ItemCount() const { return m_items.size(); }
    SIZE PreferredSize() const;

    BEGIN_MSG_MAP(PreviewHost)
        MSG_WM_CREATE(OnCreate)
        MSG_WM_ERASEBKGND(OnEraseBackground)
        MSG_WM_PAINT(OnPaint)
        MSG_WM_SIZE(OnSize)
        MSG_WM_KEYDOWN(OnKeyDown)
        MSG_WM_LBUTTONDOWN(OnLButtonDown)
    END_MSG_MAP()

private:
    std::vector<FileItem> m_items;
    size_t m_index = 0;
    std::unique_ptr<IPreviewer> m_previewer;

    int OnCreate(LPCREATESTRUCT);
    BOOL OnEraseBackground(HDC);
    void OnPaint(HDC);
    void OnSize(UINT, CSize);
    void OnKeyDown(UINT, UINT, UINT);
    void OnLButtonDown(UINT, CPoint);

    void CreatePreviewer();
};
