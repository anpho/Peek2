#include "pch.h"
#include "ShellThumbnailPreviewer.h"

ShellThumbnailPreviewer::~ShellThumbnailPreviewer()
{
    if (m_bitmap)
    {
        DeleteObject(m_bitmap);
    }
}

bool ShellThumbnailPreviewer::Load(const FileItem& item)
{
    if (m_bitmap)
    {
        DeleteObject(m_bitmap);
        m_bitmap = nullptr;
    }

    CComPtr<IShellItem> shell_item;
    if (FAILED(SHCreateItemFromParsingName(item.path.c_str(), nullptr, IID_PPV_ARGS(&shell_item))) || !shell_item)
    {
        return false;
    }

    CComQIPtr<IShellItemImageFactory> factory(shell_item);
    if (!factory)
    {
        return false;
    }

    SIZE requested{ 1024, 1024 };
    HBITMAP bitmap = nullptr;
    if (FAILED(factory->GetImage(requested, SIIGBF_BIGGERSIZEOK | SIIGBF_THUMBNAILONLY, &bitmap)) || !bitmap)
    {
        return false;
    }

    BITMAP info{};
    if (!GetObjectW(bitmap, sizeof(info), &info))
    {
        DeleteObject(bitmap);
        return false;
    }

    m_bitmap = bitmap;
    m_size = { info.bmWidth, info.bmHeight };
    return true;
}

SIZE ShellThumbnailPreviewer::PreferredSize() const
{
    if (m_size.cx > 0 && m_size.cy > 0)
    {
        return m_size;
    }

    return { 680, 420 };
}

void ShellThumbnailPreviewer::Paint(HDC dc, const RECT& client)
{
    FillRect(dc, &client, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));

    if (!m_bitmap || m_size.cx <= 0 || m_size.cy <= 0)
    {
        return;
    }

    const int client_width = client.right - client.left;
    const int client_height = client.bottom - client.top;
    const double scale = std::min(
        static_cast<double>(client_width) / m_size.cx,
        static_cast<double>(client_height) / m_size.cy);
    const int width = std::max(1, static_cast<int>(m_size.cx * scale));
    const int height = std::max(1, static_cast<int>(m_size.cy * scale));
    const int x = client.left + (client_width - width) / 2;
    const int y = client.top + (client_height - height) / 2;

    HDC memory = CreateCompatibleDC(dc);
    if (!memory)
    {
        return;
    }

    HGDIOBJ old = SelectObject(memory, m_bitmap);
    BLENDFUNCTION blend{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    if (!AlphaBlend(dc, x, y, width, height, memory, 0, 0, m_size.cx, m_size.cy, blend))
    {
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
        StretchBlt(dc, x, y, width, height, memory, 0, 0, m_size.cx, m_size.cy, SRCCOPY);
    }

    SelectObject(memory, old);
    DeleteDC(memory);
}
