#include "pch.h"
#include "PreviewHost.h"

#include "ImagePreviewer.h"
#include "InfoPreviewer.h"
#include "ShellPreviewHandlerPreviewer.h"
#include "ShellThumbnailPreviewer.h"
#include "TextPreviewer.h"

int PreviewHost::OnCreate(LPCREATESTRUCT)
{
    return 0;
}

void PreviewHost::OnDestroy()
{
    DestroyPreviewer();
}

BOOL PreviewHost::OnEraseBackground(HDC)
{
    return TRUE;
}

void PreviewHost::SetItem(const FileItem& item)
{
    m_item = item;
    CreatePreviewer();
    Invalidate(FALSE);
}

void PreviewHost::Clear()
{
    m_item.reset();
    DestroyPreviewer();
    Invalidate(FALSE);
}

SIZE PreviewHost::PreferredSize() const
{
    if (m_previewer)
    {
        return m_previewer->PreferredSize();
    }

    return { 680, 420 };
}

void PreviewHost::DestroyPreviewer()
{
    if (m_previewer)
    {
        m_previewer->DestroyHost();
        m_previewer.reset();
    }

    m_host = nullptr;
}

void PreviewHost::CreatePreviewer()
{
    DestroyPreviewer();
    if (!m_item || !m_item->IsValid())
    {
        return;
    }

    if (ImagePreviewer::IsSupported(*m_item))
    {
        auto previewer = std::make_unique<ImagePreviewer>();
        if (previewer->Load(*m_item))
        {
            m_previewer = std::move(previewer);
            return;
        }
    }

    if (TextPreviewer::IsSupported(*m_item))
    {
        auto previewer = std::make_unique<TextPreviewer>();
        if (previewer->Load(*m_item))
        {
            m_previewer = std::move(previewer);
            return;
        }
    }

    // Fall back to the same shell preview handler Explorer would use for this type.
    if (ShellPreviewHandlerPreviewer::IsSupported(*m_item))
    {
        auto previewer = std::make_unique<ShellPreviewHandlerPreviewer>();
        if (previewer->Load(*m_item))
        {
            RECT client{};
            GetClientRect(&client);
            if (HWND host = previewer->CreateHost(m_hWnd, client))
            {
                m_host = host;
                m_previewer = std::move(previewer);
                return;
            }
        }
    }

    if (!m_item->is_folder)
    {
        auto previewer = std::make_unique<ShellThumbnailPreviewer>();
        if (previewer->Load(*m_item))
        {
            m_previewer = std::move(previewer);
            return;
        }
    }

    auto info = std::make_unique<InfoPreviewer>(m_item->is_folder ? L"Folder preview" : L"Preview not available");
    info->Load(*m_item);
    m_previewer = std::move(info);
}

void PreviewHost::OnPaint(HDC)
{
    PAINTSTRUCT ps{};
    HDC dc = BeginPaint(&ps);
    if (!dc)
    {
        return;
    }

    if (!m_host)
    {
        RECT client{};
        GetClientRect(&client);
        if (m_previewer)
        {
            m_previewer->Paint(dc, client);
        }
        else
        {
            FillRect(dc, &client, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
        }
    }

    EndPaint(&ps);
}

void PreviewHost::OnSize(UINT, CSize)
{
    if (m_host && m_previewer)
    {
        RECT client{};
        GetClientRect(&client);
        m_previewer->ResizeHost(client);
    }

    Invalidate(FALSE);
}

void PreviewHost::OnKeyDown(UINT key, UINT repeat, UINT flags)
{
    GetParent().SendMessage(WM_KEYDOWN, key, MAKELPARAM(repeat, flags));
}

void PreviewHost::OnLButtonDown(UINT, CPoint)
{
    if (m_host && m_previewer)
    {
        m_previewer->SetFocusToPreview();
    }

    SetFocus();
}
