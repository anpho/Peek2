#include "pch.h"
#include "InfoPreviewer.h"

#include <sstream>

namespace
{
    std::wstring FormatBytes(unsigned long long bytes)
    {
        const wchar_t* units[] = { L"B", L"KB", L"MB", L"GB", L"TB" };
        double value = static_cast<double>(bytes);
        size_t unit = 0;
        while (value >= 1024.0 && unit + 1 < std::size(units))
        {
            value /= 1024.0;
            ++unit;
        }

        wchar_t buffer[64]{};
        swprintf_s(buffer, L"%.1f %s", value, units[unit]);
        return buffer;
    }

    std::wstring FormatFileTime(const FILETIME& file_time)
    {
        FILETIME local{};
        if (!FileTimeToLocalFileTime(&file_time, &local))
        {
            return {};
        }

        SYSTEMTIME system_time{};
        if (!FileTimeToSystemTime(&local, &system_time))
        {
            return {};
        }

        wchar_t buffer[128]{};
        swprintf_s(buffer,
                   L"%04u-%02u-%02u %02u:%02u",
                   system_time.wYear,
                   system_time.wMonth,
                   system_time.wDay,
                   system_time.wHour,
                   system_time.wMinute);
        return buffer;
    }
}

InfoPreviewer::InfoPreviewer(StringId message) :
    m_message(message)
{
}

bool InfoPreviewer::Load(const FileItem& item)
{
    ReleaseIcon();
    m_item = item;
    m_size_text.clear();
    m_modified_text.clear();

    if (item.is_folder)
    {
        if (m_message == StringId::PreviewUnavailable)
        {
            m_message = StringId::FolderPreview;
        }
    }
    else
    {
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (GetFileAttributesExW(item.path.c_str(), GetFileExInfoStandard, &data))
        {
            const unsigned long long size =
                (static_cast<unsigned long long>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
            m_size_text = FormatBytes(size);
            m_modified_text = FormatFileTime(data.ftLastWriteTime);
        }
    }

    SHFILEINFOW info{};
    const DWORD flags = SHGFI_ICON | SHGFI_LARGEICON | (item.is_folder ? 0 : SHGFI_USEFILEATTRIBUTES);
    if (SHGetFileInfoW(item.path.c_str(), item.is_folder ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL, &info, sizeof(info), flags))
    {
        m_icon = info.hIcon;
    }

    return true;
}

SIZE InfoPreviewer::PreferredSize() const
{
    return { 680, 420 };
}

void InfoPreviewer::Paint(HDC dc, const RECT& client)
{
    FillRect(dc, &client, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));

    const int padding = 32;
    int text_left = client.left + padding;

    if (m_icon)
    {
        DrawIconEx(dc, text_left, client.top + padding, m_icon, 64, 64, 0, nullptr, DI_NORMAL);
        text_left += 64 + 20;
    }

    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(32, 32, 32));

    RECT title{ text_left, client.top + padding, client.right - padding, client.top + padding + 40 };
    DrawTextW(dc, m_item.name.c_str(), -1, &title, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);

    SetTextColor(dc, RGB(90, 90, 90));
    RECT message{ text_left, client.top + padding + 44, client.right - padding, client.top + padding + 80 };
    DrawTextW(dc,
              i18n::Get(m_message).c_str(),
              -1,
              &message,
              DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);

    int line = client.top + padding + 96;
    if (!m_size_text.empty())
    {
        const std::wstring text = i18n::Format(StringId::SizeFormat, m_size_text);
        RECT line_rect{ text_left, line, client.right - padding, line + 24 };
        DrawTextW(dc, text.c_str(), -1, &line_rect, DT_LEFT | DT_TOP | DT_SINGLELINE);
        line += 28;
    }

    if (!m_modified_text.empty())
    {
        const std::wstring text = i18n::Format(StringId::ModifiedFormat, m_modified_text);
        RECT line_rect{ text_left, line, client.right - padding, line + 24 };
        DrawTextW(dc, text.c_str(), -1, &line_rect, DT_LEFT | DT_TOP | DT_SINGLELINE);
        line += 28;
    }

    if (!m_item.path.empty())
    {
        SetTextColor(dc, RGB(120, 120, 120));
        RECT path_rect{ client.left + padding, client.bottom - padding - 44, client.right - padding, client.bottom - padding };
        DrawTextW(dc, m_item.path.c_str(), -1, &path_rect, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_END_ELLIPSIS);
    }
}

void InfoPreviewer::ReleaseIcon()
{
    if (m_icon)
    {
        DestroyIcon(m_icon);
        m_icon = nullptr;
    }
}
