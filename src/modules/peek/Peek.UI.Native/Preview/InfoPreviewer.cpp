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

    // Creates a font of the interface. The height is given at 96dpi and is turned into
    // the resolution of the screen the preview is shown on.
    HFONT CreateUiFont(UINT dpi, int height, int weight, const wchar_t* face)
    {
        return CreateFontW(-MulDiv(height, static_cast<int>(dpi), 96),
                           0,
                           0,
                           0,
                           weight,
                           FALSE,
                           FALSE,
                           FALSE,
                           DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY,
                           DEFAULT_PITCH | FF_DONTCARE,
                           face);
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
    return { 960, 600 };
}

void InfoPreviewer::Paint(HDC dc, const RECT& client)
{
    FillRect(dc, &client, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));

    // The preview is drawn into a memory device that carries no font of its own. Without
    // one the text would be drawn with the bitmap font of the system, so the fonts of the
    // interface are created here.
    const UINT dpi = m_dpi == 0 ? 96 : m_dpi;
    // Scale lengths with MulDiv rather than an integer divide by 96. At 120 or 144 dpi
    // the latter yields 1, so the layout would not follow the already scaled fonts.
    const auto scale = [dpi](int value) { return MulDiv(value, static_cast<int>(dpi), 96); };

    HFONT title_font = CreateUiFont(dpi, 20, FW_SEMIBOLD, L"Segoe UI");
    HFONT body_font = CreateUiFont(dpi, 14, FW_NORMAL, L"Segoe UI");
    const HGDIOBJ old_font = SelectObject(dc, title_font);

    const int padding = scale(32);
    const int icon_size = scale(64);
    int text_left = client.left + padding;

    if (m_icon)
    {
        DrawIconEx(dc, text_left, client.top + padding, m_icon, icon_size, icon_size, 0, nullptr, DI_NORMAL);
        text_left += icon_size + scale(20);
    }

    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(32, 32, 32));

    RECT title{ text_left, client.top + padding, client.right - padding, client.top + padding + scale(28) };
    DrawTextW(dc, m_item.name.c_str(), -1, &title, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);

    SelectObject(dc, body_font);

    SetTextColor(dc, RGB(90, 90, 90));
    RECT message{ text_left,
                  client.top + padding + scale(34),
                  client.right - padding,
                  client.top + padding + scale(58) };
    DrawTextW(dc,
              i18n::Get(m_message).c_str(),
              -1,
              &message,
              DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);

    int line = client.top + padding + scale(72);
    if (!m_size_text.empty())
    {
        const std::wstring text = i18n::Format(StringId::SizeFormat, m_size_text);
        RECT line_rect{ text_left, line, client.right - padding, line + scale(22) };
        DrawTextW(dc, text.c_str(), -1, &line_rect, DT_LEFT | DT_TOP | DT_SINGLELINE);
        line += scale(26);
    }

    if (!m_modified_text.empty())
    {
        const std::wstring text = i18n::Format(StringId::ModifiedFormat, m_modified_text);
        RECT line_rect{ text_left, line, client.right - padding, line + scale(22) };
        DrawTextW(dc, text.c_str(), -1, &line_rect, DT_LEFT | DT_TOP | DT_SINGLELINE);
        line += scale(26);
    }

    if (!m_item.path.empty())
    {
        SetTextColor(dc, RGB(120, 120, 120));
        RECT path_rect{ client.left + padding,
                        client.bottom - padding - scale(40),
                        client.right - padding,
                        client.bottom - padding };
        DrawTextW(dc, m_item.path.c_str(), -1, &path_rect, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_END_ELLIPSIS);
    }

    SelectObject(dc, old_font);
    if (title_font)
    {
        DeleteObject(title_font);
    }

    if (body_font)
    {
        DeleteObject(body_font);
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
