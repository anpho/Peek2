#include "pch.h"
#include "PreviewHost.h"

#include "ImagePreviewer.h"
#include "InfoPreviewer.h"
#include "ShellThumbnailPreviewer.h"
#include "TextPreviewer.h"

int PreviewHost::OnCreate(LPCREATESTRUCT)
{
    return 0;
}

BOOL PreviewHost::OnEraseBackground(HDC)
{
    return TRUE;
}

void PreviewHost::SetItems(std::vector<FileItem> items, size_t index)
{
    m_items = std::move(items);
    m_index = m_items.empty() ? 0 : std::min(index, m_items.size() - 1);
    CreatePreviewer();
    Invalidate(FALSE);
}

void PreviewHost::Clear()
{
    m_items.clear();
    m_index = 0;
    m_previewer.reset();
    Invalidate(FALSE);
}

bool PreviewHost::Navigate(int delta)
{
    if (m_items.size() < 2)
    {
        return false;
    }

    const auto count = static_cast<int>(m_items.size());
    int next = static_cast<int>(m_index) + delta;
    next = (next % count + count) % count;
    m_index = static_cast<size_t>(next);
    CreatePreviewer();
    Invalidate(FALSE);
    return true;
}

const FileItem* PreviewHost::CurrentItem() const
{
    if (m_items.empty() || m_index >= m_items.size())
    {
        return nullptr;
    }

    return &m_items[m_index];
}

SIZE PreviewHost::PreferredSize() const
{
    if (m_previewer)
    {
        return m_previewer->PreferredSize();
    }

    return { 680, 420 };
}

void PreviewHost::CreatePreviewer()
{
    m_previewer.reset();
    const auto* item = CurrentItem();
    if (!item || !item->IsValid())
    {
        return;
    }

    if (ImagePreviewer::IsSupported(*item))
    {
        auto previewer = std::make_unique<ImagePreviewer>();
        if (previewer->Load(*item))
        {
            m_previewer = std::move(previewer);
            return;
        }
    }

    if (TextPreviewer::IsSupported(*item))
    {
        auto previewer = std::make_unique<TextPreviewer>();
        if (previewer->Load(*item))
        {
            m_previewer = std::move(previewer);
            return;
        }
    }

    if (!item->is_folder)
    {
        auto previewer = std::make_unique<ShellThumbnailPreviewer>();
        if (previewer->Load(*item))
        {
            m_previewer = std::move(previewer);
            return;
        }
    }

    auto info = std::make_unique<InfoPreviewer>(item->is_folder ? L"Folder preview" : L"Preview not available");
    info->Load(*item);
    m_previewer = std::move(info);
}

void PreviewHost::OnPaint(HDC)
{
    PAINTSTRUCT ps{};
    HDC dc = BeginPaint(&ps);
    if (dc)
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

        EndPaint(&ps);
    }
}

void PreviewHost::OnSize(UINT, CSize)
{
    Invalidate(FALSE);
}

void PreviewHost::OnKeyDown(UINT key, UINT repeat, UINT flags)
{
    GetParent().SendMessage(WM_KEYDOWN, key, MAKELPARAM(repeat, flags));
}

void PreviewHost::OnLButtonDown(UINT, CPoint)
{
    SetFocus();
}
