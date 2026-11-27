#include "pch.h"
#include "TextPreviewer.h"

#include <fstream>

namespace
{
    constexpr const wchar_t* kTextExtensions[] = {
        L".txt", L".log", L".md", L".markdown", L".json", L".jsonc", L".xml", L".yaml", L".yml",
        L".ini", L".cfg", L".conf", L".csv", L".tsv", L".cpp", L".cc", L".c", L".h", L".hpp",
        L".cs", L".js", L".jsx", L".ts", L".tsx", L".py", L".ps1", L".psm1", L".bat", L".cmd",
        L".html", L".htm", L".css", L".scss", L".sql", L".toml", L".props", L".targets", L".vcxproj",
        L".csproj", L".sln", L".slnx", L".gitignore", L".editorconfig"
    };

    constexpr unsigned long long kMaxTextBytes = 2ull * 1024ull * 1024ull;

    std::wstring ReadTextFile(const std::filesystem::path& path, std::wstring& status)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file)
        {
            status = L"Unable to read file";
            return {};
        }

        file.seekg(0, std::ios::end);
        const auto size = static_cast<unsigned long long>(file.tellg());
        file.seekg(0, std::ios::beg);
        if (size > kMaxTextBytes)
        {
            status = L"File is too large to preview as text";
            return {};
        }

        std::string bytes(static_cast<size_t>(size), '\0');
        if (size > 0)
        {
            file.read(bytes.data(), static_cast<std::streamsize>(size));
        }

        if (bytes.size() >= 3 &&
            static_cast<unsigned char>(bytes[0]) == 0xEF &&
            static_cast<unsigned char>(bytes[1]) == 0xBB &&
            static_cast<unsigned char>(bytes[2]) == 0xBF)
        {
            bytes.erase(0, 3);
        }

        if (bytes.empty())
        {
            return {};
        }

        int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
        UINT code_page = CP_UTF8;
        if (length <= 0)
        {
            code_page = CP_ACP;
            length = MultiByteToWideChar(code_page, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
        }

        if (length <= 0)
        {
            status = L"Unable to decode text";
            return {};
        }

        std::wstring text(static_cast<size_t>(length), L'\0');
        MultiByteToWideChar(code_page, 0, bytes.data(), static_cast<int>(bytes.size()), text.data(), length);
        return text;
    }
}

bool TextPreviewer::IsSupported(const FileItem& item)
{
    if (item.is_folder)
    {
        return false;
    }

    const auto extension = item.path.extension().wstring();
    for (const auto* candidate : kTextExtensions)
    {
        if (_wcsicmp(extension.c_str(), candidate) == 0)
        {
            return true;
        }
    }

    return false;
}

bool TextPreviewer::Load(const FileItem& item)
{
    m_name = item.name;
    m_text = ReadTextFile(item.path, m_status);
    return true;
}

SIZE TextPreviewer::PreferredSize() const
{
    return { 760, 520 };
}

void TextPreviewer::Paint(HDC dc, const RECT& client)
{
    FillRect(dc, &client, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));

    const int margin = 24;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(32, 32, 32));

    HFONT font = CreateFontW(-16,
                             0,
                             0,
                             0,
                             FW_NORMAL,
                             FALSE,
                             FALSE,
                             FALSE,
                             DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY,
                             FIXED_PITCH | FF_MODERN,
                             L"Consolas");
    HGDIOBJ old_font = SelectObject(dc, font);

    RECT text_rect{ client.left + margin, client.top + margin, client.right - margin, client.bottom - margin };
    if (!m_status.empty())
    {
        DrawTextW(dc, m_status.c_str(), -1, &text_rect, DT_LEFT | DT_TOP | DT_WORDBREAK);
    }
    else if (m_text.empty())
    {
        DrawTextW(dc, L"Empty file", -1, &text_rect, DT_LEFT | DT_TOP | DT_WORDBREAK);
    }
    else
    {
        DrawTextW(dc, m_text.c_str(), -1, &text_rect, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX);
    }

    SelectObject(dc, old_font);
    DeleteObject(font);
}
