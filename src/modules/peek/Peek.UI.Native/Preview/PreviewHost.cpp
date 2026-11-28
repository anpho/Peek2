#include "pch.h"
#include "PreviewHost.h"
#include "Trace.h"

#include "ImagePreviewer.h"
#include "InfoPreviewer.h"
#include "MediaPreviewer.h"
#include "PdfPreviewer.h"
#include "ShellPreviewHandlerPreviewer.h"
#include "ShellThumbnailPreviewer.h"
#include "TextPreviewer.h"
#include "TiffPreviewer.h"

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
        PEEK_TRACE("CreatePreviewer: no item");
        return;
    }

    RECT initial_client{};
    GetClientRect(&initial_client);
    PEEK_TRACE("CreatePreviewer %ls client=%ldx%ld",
               m_item->path.c_str(),
               initial_client.right - initial_client.left,
               initial_client.bottom - initial_client.top);

    if (ImagePreviewer::IsSupported(*m_item))
    {
        auto previewer = std::make_unique<ImagePreviewer>();
        if (previewer->Load(*m_item))
        {
            m_previewer = std::move(previewer);
            return;
        }
    }

    if (MediaPreviewer::IsSupported(*m_item))
    {
        auto previewer = std::make_unique<MediaPreviewer>();
        previewer->SetAutoPlay(m_auto_play_media);
        if (previewer->Load(*m_item))
        {
            RECT client{};
            GetClientRect(&client);
            const HWND host = previewer->CreateHost(m_hWnd, client);
            if (!previewer->RequiresHost() || host)
            {
                m_host = host;
                m_previewer = std::move(previewer);
                return;
            }

            PEEK_TRACE("CreatePreviewer: media host creation failed");
        }
        else
        {
            PEEK_TRACE("CreatePreviewer: media load failed");
        }
    }

    // Documents with pages are shown with a thumbnail strip, so they come before the shell
    // preview handler fallback.
    if (PdfPreviewer::IsSupported(*m_item))
    {
        auto previewer = std::make_unique<PdfPreviewer>();
        if (previewer->Load(*m_item))
        {
            m_previewer = std::move(previewer);
            return;
        }

        PEEK_TRACE("CreatePreviewer: pdf preview failed");
    }

    if (TiffPreviewer::IsSupported(*m_item))
    {
        auto previewer = std::make_unique<TiffPreviewer>();
        if (previewer->Load(*m_item))
        {
            m_previewer = std::move(previewer);
            return;
        }

        PEEK_TRACE("CreatePreviewer: tiff preview failed");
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

    auto info = std::make_unique<InfoPreviewer>(m_item->is_folder ? StringId::FolderPreview
                                                                  : StringId::PreviewUnavailable);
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
    RECT client{};
    GetClientRect(&client);

    if (m_previewer)
    {
        // The media previewer keeps its floating control bar in place as well.
        m_previewer->ResizeHost(client);
    }

    Invalidate(FALSE);
}

void PreviewHost::OnKeyDown(UINT key, UINT repeat, UINT flags)
{
    const bool control = (GetKeyState(VK_CONTROL) & 0x8000) != 0;

    if (control && key == '0')
    {
        // Ctrl + 0 restores the default zoom level.
        if (m_previewer && m_previewer->ResetZoom())
        {
            Invalidate(FALSE);
            return;
        }
    }

    if (key == VK_PRIOR || key == VK_NEXT)
    {
        // PageUp/PageDown scroll text previews; the arrow keys keep navigating files.
        POINT cursor{ 0, 0 };
        if (m_previewer && m_previewer->Scroll(key == VK_PRIOR ? -1 : 1, cursor))
        {
            Invalidate(FALSE);
            return;
        }
    }

    GetParent().SendMessage(WM_KEYDOWN, key, MAKELPARAM(repeat, flags));
}

void PreviewHost::OnLButtonDown(UINT, CPoint point)
{
    if (m_previewer && m_previewer->OnPointerDown(point))
    {
        // The preview pans a zoomed picture or selects a page, so the pointer stays captured
        // until the button is released again.
        SetCapture();
        m_dragging = true;
        Invalidate(FALSE);
        return;
    }

    if (m_previewer)
    {
        m_previewer->OnSurfaceClick();
    }

    if (m_host && m_previewer)
    {
        m_previewer->SetFocusToPreview();
    }

    SetFocus();
}

void PreviewHost::OnLButtonUp(UINT, CPoint)
{
    if (!m_dragging)
    {
        return;
    }

    m_dragging = false;
    if (GetCapture() == m_hWnd)
    {
        ReleaseCapture();
    }

    if (m_previewer)
    {
        m_previewer->OnPointerUp();
    }

    Invalidate(FALSE);
    SetFocus();
}

void PreviewHost::OnCaptureChanged(HWND)
{
    m_dragging = false;

    if (m_previewer)
    {
        m_previewer->OnPointerUp();
    }
}

BOOL PreviewHost::OnMouseWheel(UINT flags, short delta, CPoint point)
{
    if (!m_previewer || delta == 0)
    {
        return FALSE;
    }

    const int steps = -delta / WHEEL_DELTA;
    if (steps == 0)
    {
        return FALSE;
    }

    // Ctrl + wheel zooms the preview, the plain wheel scrolls it. Turning the wheel away from
    // the user zooms in.
    if ((flags & MK_CONTROL) != 0)
    {
        POINT cursor{ point.x, point.y };
        ScreenToClient(&cursor);

        if (!m_previewer->Zoom(-steps, cursor))
        {
            return FALSE;
        }

        Invalidate(FALSE);
        return TRUE;
    }

    POINT cursor{ point.x, point.y };
    ScreenToClient(&cursor);

    if (!m_previewer->Scroll(steps, cursor))
    {
        return FALSE;
    }

    Invalidate(FALSE);
    return TRUE;
}

void PreviewHost::OnMouseMove(UINT, CPoint)
{
    if (!m_mouse_tracked)
    {
        TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE, m_hWnd, 0 };
        TrackMouseEvent(&track);
        m_mouse_tracked = true;
    }

    if (m_previewer)
    {
        m_previewer->OnPointerHover(true);
    }

    if (m_delegate)
    {
        m_delegate->OnPointerHover(true);
    }
}

void PreviewHost::OnMouseLeave()
{
    m_mouse_tracked = false;

    if (m_previewer)
    {
        m_previewer->OnPointerHover(false);
    }

    if (m_delegate)
    {
        m_delegate->OnPointerHover(false);
    }
}
