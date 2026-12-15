#include "pch.h"
#include "PreviewHost.h"
#include "Trace.h"

#include "EmlPreviewer.h"
#include "EpubPreviewer.h"
#include "FileTypeDetector.h"
#include "ImagePreviewer.h"
#include "InfoPreviewer.h"
#include "MediaPreviewer.h"
#include "PdfPreviewer.h"
#include "ShellPreviewHandlerPreviewer.h"
#include "ShellThumbnailPreviewer.h"
#include "HtmlPreviewer.h"
#include "WebViewMarkdownPreviewer.h"
#include "TextPreviewer.h"
#include "TiffPreviewer.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace
{
    // Windows "Always show scroll bars" (Accessibility > Visual effects):
    // DynamicScrollbars = 0 keeps them visible, 1 (or missing) auto-hides them.
    bool SystemAlwaysShowsScrollbars()
    {
        DWORD value = 1;
        DWORD size = sizeof(value);
        if (RegGetValueW(HKEY_CURRENT_USER,
                         L"Control Panel\\Accessibility",
                         L"DynamicScrollbars",
                         RRF_RT_REG_DWORD,
                         nullptr,
                         &value,
                         &size) != ERROR_SUCCESS)
        {
            return false;
        }
        return value == 0;
    }

    // Win11 overlay thumb: translucent gray, a little darker on hover/drag.
    constexpr COLORREF ThumbColor(bool hot)
    {
        return hot ? RGB(105, 105, 110) : RGB(166, 166, 172);
    }
}

void PreviewHost::SetPreviewActions(bool open_with,
                                    bool pinned,
                                    const std::wstring& open_with_text,
                                    const std::wstring& info_text)
{
    if (auto* media = dynamic_cast<MediaPreviewer*>(m_previewer.get()))
    {
        media->SetActions(open_with, pinned, open_with_text, info_text);
    }
}

bool PreviewHost::HasMediaPreviewer() const
{
    return dynamic_cast<const MediaPreviewer*>(m_previewer.get()) != nullptr;
}

void PreviewHost::SetPreviewActionCallback(std::function<void(int)> callback)
{
    if (auto* media = dynamic_cast<MediaPreviewer*>(m_previewer.get()))
    {
        media->SetActionCallback(std::move(callback));
    }
}

int PreviewHost::OnCreate(LPCREATESTRUCT)
{
    return 0;
}

void PreviewHost::OnDestroy()
{
    KillTimer(kAnimationTimerId);
    if (m_previewer)
    {
        // A render worker may still finish after the window is gone. Do not let it post
        // into a handle that Windows could reuse for another window.
        m_previewer->SetHostWindow(nullptr);
    }

    DestroyPreviewer();
    ReleaseBuffer();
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

SIZE PreviewHost::FitToArea(SIZE available) const
{
    if (m_previewer)
    {
        return m_previewer->FitToArea(available);
    }

    SIZE size{ 960, 600 };
    size.cx = std::min(size.cx, available.cx);
    size.cy = std::min(size.cy, available.cy);
    return size;
}

void PreviewHost::SetDpi(UINT dpi)
{
    m_dpi = dpi == 0 ? 96 : dpi;
    if (m_previewer)
    {
        m_previewer->SetDpi(m_dpi);
    }
}

void PreviewHost::SetTextFont(const std::wstring& family, int size)
{
    m_text_font_family = family;
    m_text_font_size = size;
    if (m_previewer)
    {
        m_previewer->SetFont(family, size);
        Invalidate(FALSE);
    }
}

void PreviewHost::DestroyPreviewer()
{
    KillTimer(kAnimationTimerId);

    if (m_previewer)
    {
        m_previewer->DestroyHost();
        m_previewer.reset();
    }

    m_host = nullptr;
}

void PreviewHost::UpdateAnimationTimer()
{
    if (m_previewer && m_previewer->WantsAnimation())
    {
        SetTimer(kAnimationTimerId, kAnimationIntervalMs);
    }
    else
    {
        KillTimer(kAnimationTimerId);
    }
}

void PreviewHost::OnTimer(UINT_PTR timer)
{
    if (timer == kScrollbarTimerId)
    {
        KillTimer(kScrollbarTimerId);
        if (!m_scrollbar_dragging && !m_scrollbar_hot && !SystemAlwaysShowsScrollbars())
        {
            m_scrollbar_visible = false;
            Invalidate(FALSE);
        }
        return;
    }

    if (timer != kAnimationTimerId)
    {
        return;
    }

    // The previewer fetches the next frame and asks for a repaint when it has one.
    if (m_previewer)
    {
        m_previewer->OnAnimationTick();
    }
}

void PreviewHost::SetPreviewer(std::unique_ptr<IPreviewer> previewer)
{
    m_previewer = std::move(previewer);
    if (m_previewer)
    {
        // The previewer needs the resolution before it can report the size of its
        // content, so it is set as soon as the previewer is known. The window handle
        // is needed by previewers that render on a worker thread.
        m_previewer->SetDpi(m_dpi);
        m_previewer->SetHostWindow(m_hWnd);
    }

    UpdateAnimationTimer();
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
            SetPreviewer(std::move(previewer));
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
                SetPreviewer(std::move(previewer));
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
            SetPreviewer(std::move(previewer));
            return;
        }

        PEEK_TRACE("CreatePreviewer: pdf preview failed");
    }

    if (TiffPreviewer::IsSupported(*m_item))
    {
        auto previewer = std::make_unique<TiffPreviewer>();
        if (previewer->Load(*m_item))
        {
            SetPreviewer(std::move(previewer));
            return;
        }

        PEEK_TRACE("CreatePreviewer: tiff preview failed");
    }

    // Epub books use WebView2 with a paged layout and PageUp/PageDown turns.
    if (EpubPreviewer::IsSupported(*m_item))
    {
        auto previewer = std::make_unique<EpubPreviewer>();
        previewer->SetFont(m_text_font_family, m_text_font_size);
        if (previewer->Load(*m_item))
        {
            RECT client{};
            GetClientRect(&client);
            const HWND host = previewer->CreateHost(m_hWnd, client);
            if (host)
            {
                m_host = host;
                SetPreviewer(std::move(previewer));
                return;
            }
            PEEK_TRACE("CreatePreviewer: Epub host creation failed");
        }
    }

    // Markdown and web pages use WebView2 when the runtime is available. If it
    // is missing or the view cannot be created, fall back to the built-in
    // renderer so the document is still shown.
    if (WebViewMarkdownPreviewer::IsSupported(*m_item))
    {
        auto previewer = std::make_unique<WebViewMarkdownPreviewer>();
        previewer->SetFont(m_text_font_family, m_text_font_size);
        previewer->SetHighlightTheme(m_highlight_theme);
        if (previewer->Load(*m_item))
        {
            RECT client{};
            GetClientRect(&client);
            const HWND host = previewer->CreateHost(m_hWnd, client);
            if (host)
            {
                m_host = host;
                SetPreviewer(std::move(previewer));
                return;
            }
            PEEK_TRACE("CreatePreviewer: WebView2 host creation failed, using built-in renderer");
        }
    }

    if (HtmlPreviewer::IsSupported(*m_item))
    {
        auto previewer = std::make_unique<HtmlPreviewer>();
        previewer->SetFont(m_text_font_family, m_text_font_size);
        if (previewer->Load(*m_item))
        {
            SetPreviewer(std::move(previewer));
            return;
        }
    }

    // Mail is rendered by its own previewer so headers and attachments are
    // visible even when no mail client is installed.
    if (EmlPreviewer::IsSupported(*m_item))
    {
        auto previewer = std::make_unique<EmlPreviewer>();
        previewer->SetFont(m_text_font_family, m_text_font_size);
        if (previewer->Load(*m_item))
        {
            SetPreviewer(std::move(previewer));
            return;
        }

        PEEK_TRACE("CreatePreviewer: eml preview failed");
    }

    // A registered preview handler renders the actual document (.rtf, ...),
    // so it must get the first chance for formats that are not plain text. Raw
    // text stays with the in-process previewer, which is faster and more useful.
    if (!preview::IsTextByPath(m_item->path) && ShellPreviewHandlerPreviewer::IsSupported(*m_item))
    {
        auto previewer = std::make_unique<ShellPreviewHandlerPreviewer>();
        if (previewer->Load(*m_item))
        {
            RECT client{};
            GetClientRect(&client);
            if (HWND host = previewer->CreateHost(m_hWnd, client))
            {
                m_host = host;
                SetPreviewer(std::move(previewer));
                return;
            }
        }

        PEEK_TRACE("CreatePreviewer: shell preview handler failed");
    }

    if (TextPreviewer::IsSupported(*m_item))
    {
        auto previewer = std::make_unique<TextPreviewer>();
        previewer->SetFont(m_text_font_family, m_text_font_size);
        if (previewer->Load(*m_item))
        {
            SetPreviewer(std::move(previewer));
            return;
        }
    }

    // Text extensions can still have a shell handler (for example .txt). Use it
    // only when the built-in text preview could not show the file.
    if (preview::IsTextByPath(m_item->path) && ShellPreviewHandlerPreviewer::IsSupported(*m_item))
    {
        auto previewer = std::make_unique<ShellPreviewHandlerPreviewer>();
        if (previewer->Load(*m_item))
        {
            RECT client{};
            GetClientRect(&client);
            if (HWND host = previewer->CreateHost(m_hWnd, client))
            {
                m_host = host;
                SetPreviewer(std::move(previewer));
                return;
            }
        }
    }

    if (!m_item->is_folder)
    {
        auto previewer = std::make_unique<ShellThumbnailPreviewer>();
        if (previewer->Load(*m_item))
        {
            SetPreviewer(std::move(previewer));
            return;
        }
    }

    auto info = std::make_unique<InfoPreviewer>(m_item->is_folder ? StringId::FolderPreview
                                                                  : StringId::PreviewUnavailable);
    info->Load(*m_item);
    SetPreviewer(std::move(info));
}

void PreviewHost::SyncHostScrollbar()
{
    int position = 0;
    int page = 0;
    int maximum = 0;
    const bool needed = m_previewer && m_previewer->ScrollMetrics(position, page, maximum);
    if (!needed)
    {
        m_has_scrollbar = false;
        m_scrollbar_visible = false;
        m_scrollbar_dragging = false;
        return;
    }

    const bool had_scrollbar = m_has_scrollbar;
    m_has_scrollbar = true;
    m_scroll_pos = position;
    m_scroll_page = std::max(1, page);
    m_scroll_max = std::max(m_scroll_page, maximum);

    RECT client{};
    GetClientRect(&client);
    const int width = 8;
    const int margin = 2;
    m_scrollbar_rect = { client.right - width - margin,
                         client.top + margin,
                         client.right - margin,
                         client.bottom - margin };

    const int track = std::max<int>(1, static_cast<int>(m_scrollbar_rect.bottom - m_scrollbar_rect.top));
    const int thumb = std::max(24, track * m_scroll_page / m_scroll_max);
    const int room = std::max(0, track - thumb);
    // The reachable position range is [0, max - page]; map that onto the
    // free track so the thumb reaches the bottom exactly at the last line.
    const int reachable = std::max(1, m_scroll_max - m_scroll_page);
    const int offset = static_cast<int>(
        std::lround(static_cast<double>(m_scroll_pos) / reachable * room));
    m_scroll_thumb = { m_scrollbar_rect.left,
                       m_scrollbar_rect.top + offset,
                       m_scrollbar_rect.right,
                       m_scrollbar_rect.top + offset + thumb };

    if (m_scrollbar_dragging)
    {
        return;
    }
    // On content change, briefly reveal the bar; then follow the system
    // setting: always-on shows it permanently, otherwise fade it out.
    if (!had_scrollbar)
    {
        m_scrollbar_visible = true;
        ScheduleScrollbarHide();
    }
    else if (SystemAlwaysShowsScrollbars())
    {
        m_scrollbar_visible = true;
        KillTimer(kScrollbarTimerId);
    }
}

void PreviewHost::ShowScrollbarOverlay()
{
    if (!m_has_scrollbar)
    {
        return;
    }
    m_scrollbar_visible = true;
    Invalidate(FALSE);
}

void PreviewHost::ScheduleScrollbarHide()
{
    KillTimer(kScrollbarTimerId);
    SetTimer(kScrollbarTimerId, kScrollbarHideDelayMs, nullptr);
}

bool PreviewHost::HitScrollbarThumb(POINT point) const
{
    return m_scrollbar_visible && point.x >= m_scroll_thumb.left &&
           point.x <= m_scroll_thumb.right && point.y >= m_scroll_thumb.top &&
           point.y <= m_scroll_thumb.bottom;
}

bool PreviewHost::InScrollbarTrack(POINT point) const
{
    return m_scrollbar_visible && point.x >= m_scrollbar_rect.left - 4 &&
           point.x <= m_scrollbar_rect.right && point.y >= m_scrollbar_rect.top &&
           point.y <= m_scrollbar_rect.bottom;
}

void PreviewHost::ScrollbarTrackTo(POINT point)
{
    if (!m_previewer)
    {
        return;
    }
    const int track = std::max<int>(1, static_cast<int>(m_scrollbar_rect.bottom - m_scrollbar_rect.top));
    const int thumb_h = std::max<int>(1, static_cast<int>(m_scroll_thumb.bottom - m_scroll_thumb.top));
    const int room = std::max(1, track - thumb_h);
    const int y = std::clamp<int>(static_cast<int>(point.y) - static_cast<int>(m_scrollbar_rect.top) - thumb_h / 2,
                             0,
                             room);
    const int reachable = std::max(1, m_scroll_max - m_scroll_page);
    const int wanted = static_cast<int>(
        std::lround(static_cast<double>(y) / room * reachable));
    m_previewer->OnVScroll(SB_THUMBTRACK, wanted);
    Invalidate(FALSE);
}

void PreviewHost::DrawScrollbar(HDC dc, const RECT&)
{
    if (!m_has_scrollbar || !m_scrollbar_visible || !m_previewer)
    {
        return;
    }

    // Rounded thumb on a transparent track, like the Windows 11 overlay bar
    // used by WebView and the system UI.
    HBRUSH brush = CreateSolidBrush(ThumbColor(m_scrollbar_hot || m_scrollbar_dragging));
    if (!brush)
    {
        return;
    }
    const HGDIOBJ old_pen = SelectObject(dc, GetStockObject(NULL_PEN));
    SelectObject(dc, brush);
    const RECT thumb = m_scroll_thumb;
    ::RoundRect(dc, thumb.left, thumb.top, thumb.right, thumb.bottom, 4, 4);
    SelectObject(dc, old_pen);
    DeleteObject(brush);
}

void PreviewHost::OnPaint(HDC)
{
    PAINTSTRUCT ps{};
    HDC dc = BeginPaint(&ps);
    if (!dc)
    {
        return;
    }

    RECT client{};
    GetClientRect(&client);

    // A hosted preview may not cover the whole client area. Clear only that background;
    // drawn previews are double buffered and must not be cleared here, otherwise a wheel
    // scroll can show one black frame while the next page is being rendered.
    if (m_host && ::IsWindowVisible(m_host))
    {
        const COLORREF color = m_previewer ? m_previewer->BackgroundColor() : RGB(255, 255, 255);
        HBRUSH brush = CreateSolidBrush(color);
        if (brush)
        {
            FillRect(dc, &client, brush);
            DeleteObject(brush);
        }

        EndPaint(&ps);
        return;
    }

    // When the preview has a window of its own, it is only drawn when that window
    // is not shown yet.
    if (!m_host || !::IsWindowVisible(m_host))
    {
        const int width = client.right - client.left;
        const int height = client.bottom - client.top;

        // The preview is drawn onto an offscreen surface and copied over the window in a
        // single step. Rendering a document page or scaling a picture takes a moment, and
        // the window would show an empty frame while that happens.
        if (EnsureBuffer(width, height))
        {
            HDC target = m_buffer_dc;

            if (m_previewer)
            {
                m_previewer->Paint(target, client);
            }
            else
            {
                FillRect(target, &client, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
            }

            BitBlt(dc,
                   0,
                   0,
                   width,
                   height,
                   m_buffer_dc,
                   0,
                   0,
                   SRCCOPY);
        }
        else if (m_previewer)
        {
            m_previewer->Paint(dc, client);
        }
    }

    // The previewer computed its scroll state during Paint, so sync the bar now.
    SyncHostScrollbar();
    DrawScrollbar(dc, client);
    EndPaint(&ps);
}

bool PreviewHost::EnsureBuffer(int width, int height)
{
    if (width <= 0 || height <= 0)
    {
        return false;
    }

    if (m_buffer && m_buffer_width == width && m_buffer_height == height)
    {
        return true;
    }

    ReleaseBuffer();

    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;

    void* pixels = nullptr;
    m_buffer = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (!m_buffer)
    {
        return false;
    }

    // A DIB section starts with undefined contents. Clear it to opaque white, the normal
    // document background, so an unpainted pixel can never leave colored noise.
    std::memset(pixels, 0xFF, static_cast<size_t>(width) * height * 4);

    m_buffer_dc = CreateCompatibleDC(nullptr);
    if (!m_buffer_dc)
    {
        DeleteObject(m_buffer);
        m_buffer = nullptr;
        return false;
    }

    m_buffer_old = SelectObject(m_buffer_dc, m_buffer);
    m_buffer_width = width;
    m_buffer_height = height;
    return true;
}

void PreviewHost::ReleaseBuffer()
{
    if (m_buffer_dc)
    {
        if (m_buffer_old)
        {
            SelectObject(m_buffer_dc, m_buffer_old);
            m_buffer_old = nullptr;
        }

        DeleteDC(m_buffer_dc);
        m_buffer_dc = nullptr;
    }

    if (m_buffer)
    {
        DeleteObject(m_buffer);
        m_buffer = nullptr;
    }

    m_buffer_width = 0;
    m_buffer_height = 0;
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

    if (control && key == 'C')
    {
        if (m_previewer && m_previewer->CopySelection())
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
    if (InScrollbarTrack(point))
    {
        ShowScrollbarOverlay();
        SetCapture();
        m_scrollbar_dragging = true;
        m_scroll_drag_origin = point;
        ScrollbarTrackTo(point);
        return;
    }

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

void PreviewHost::OnLButtonUp(UINT, CPoint point)
{
    if (m_scrollbar_dragging)
    {
        m_scrollbar_dragging = false;
        if (GetCapture() == m_hWnd)
        {
            ReleaseCapture();
        }
        if (!SystemAlwaysShowsScrollbars())
        {
            ScheduleScrollbarHide();
        }
        return;
    }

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
        m_previewer->OnSurfaceClickAt(point);
    }

    Invalidate(FALSE);
    SetFocus();
}

void PreviewHost::OnCaptureChanged(HWND)
{
    m_dragging = false;
    if (m_scrollbar_dragging)
    {
        m_scrollbar_dragging = false;
        if (!SystemAlwaysShowsScrollbars())
        {
            ScheduleScrollbarHide();
        }
    }

    if (m_previewer)
    {
        m_previewer->OnPointerUp();
    }
}

BOOL PreviewHost::OnMouseWheel(UINT flags, short delta, CPoint point)
{
    const bool tracing = peek_trace::Enabled();
    const ULONGLONG started = tracing ? GetTickCount64() : 0;
    const auto finish = [&](BOOL result) {
        if (tracing)
        {
            PEEK_TRACE("wheel delta=%d ctrl=%d handled=%d ui_elapsed=%llums",
                       delta,
                       (flags & MK_CONTROL) != 0 ? 1 : 0,
                       result ? 1 : 0,
                       GetTickCount64() - started);
        }

        return result;
    };

    if (!m_previewer || delta == 0)
    {
        return finish(FALSE);
    }

    const int steps = -delta / WHEEL_DELTA;
    if (steps == 0)
    {
        return finish(FALSE);
    }

    // Ctrl + wheel zooms the preview, the plain wheel scrolls it. Turning the wheel away from
    // the user zooms in.
    if ((flags & MK_CONTROL) != 0)
    {
        POINT cursor{ point.x, point.y };
        ScreenToClient(&cursor);

        if (!m_previewer->Zoom(-steps, cursor))
        {
            return finish(FALSE);
        }

        Invalidate(FALSE);
        return finish(TRUE);
    }

    POINT cursor{ point.x, point.y };
    ScreenToClient(&cursor);

    if (!m_previewer->Scroll(steps, cursor))
    {
        return finish(FALSE);
    }

    ShowScrollbarOverlay();
    if (!SystemAlwaysShowsScrollbars())
    {
        ScheduleScrollbarHide();
    }
    Invalidate(FALSE);
    return finish(TRUE);
}

void PreviewHost::OnContextMenu(HWND, CPoint point)
{
    if (!m_previewer)
    {
        return;
    }

    POINT client{ point.x, point.y };
    ::ScreenToClient(m_hWnd, &client);
    if (m_previewer->OnContextMenu(client))
    {
        Invalidate(FALSE);
    }
}

void PreviewHost::OnMouseMove(UINT, CPoint point)
{
    if (m_scrollbar_dragging)
    {
        ScrollbarTrackTo(point);
        return;
    }

    if (m_has_scrollbar)
    {
        const bool hot = InScrollbarTrack(point);
        if (hot != m_scrollbar_hot)
        {
            m_scrollbar_hot = hot;
            Invalidate(FALSE);
        }
        if (hot)
        {
            ShowScrollbarOverlay();
            KillTimer(kScrollbarTimerId);
        }
        else if (m_scrollbar_visible && !SystemAlwaysShowsScrollbars())
        {
            ScheduleScrollbarHide();
        }
    }

    // A drag that started on the preview must be forwarded to the previewer: this is what
    // pans a zoomed page or picture. The previewer checks its own dragging state.
    if (m_dragging && m_previewer)
    {
        m_previewer->OnPointerMove(point);
        Invalidate(FALSE);
    }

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

    if (m_scrollbar_visible && !m_scrollbar_dragging && !SystemAlwaysShowsScrollbars())
    {
        m_scrollbar_hot = false;
        ScheduleScrollbarHide();
    }

    if (m_previewer)
    {
        m_previewer->OnPointerHover(false);
    }

    if (m_delegate)
    {
        m_delegate->OnPointerHover(false);
    }
}

LRESULT PreviewHost::OnSizeChanged(UINT, WPARAM, LPARAM, BOOL&)
{
    if (m_delegate)
    {
        m_delegate->OnPreviewSizeChanged();
    }

    return 0;
}

LRESULT PreviewHost::OnVScroll(UINT, WPARAM wparam, LPARAM, BOOL& handled)
{
    if (!m_previewer || !m_previewer->OnVScroll(LOWORD(wparam), HIWORD(wparam)))
    {
        handled = FALSE;
        return 0;
    }

    Invalidate(FALSE);
    handled = TRUE;
    return 0;
}

LRESULT PreviewHost::OnRenderCompleted(UINT, WPARAM, LPARAM, BOOL&)
{
    if (m_previewer)
    {
        m_previewer->OnRenderCompleted();
        Invalidate(FALSE);
    }

    return 0;
}
