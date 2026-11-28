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
    constexpr int kMargin = 24;
    constexpr int kScrollStep = 60;
    constexpr int kBaseFontHeight = 16;

    // The zoom levels scale the font of the text preview.
    constexpr double kZoomLevels[] = { 0.5, 0.75, 1.0, 1.25, 1.5, 2.0, 3.0, 4.0 };

    double NextZoomLevel(double current, int steps)
    {
        int index = 0;
        for (int i = 0; i < static_cast<int>(std::size(kZoomLevels)); ++i)
        {
            if (std::abs(kZoomLevels[i] - current) < 0.001)
            {
                index = i;
                break;
            }
        }

        index = std::clamp(index + steps, 0, static_cast<int>(std::size(kZoomLevels)) - 1);
        return kZoomLevels[index];
    }

    std::wstring ReadTextFile(const std::filesystem::path& path, std::wstring& status)
    {
        std::wstring text;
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

            // Close the handle before any decoding work so the file is never held longer than needed.
            file.close();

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

            text.resize(static_cast<size_t>(length));
            MultiByteToWideChar(code_page, 0, bytes.data(), static_cast<int>(bytes.size()), text.data(), length);
        }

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
    m_scroll = 0;
    m_content_height = 0;
    m_view_height = 0;
    m_zoom = 1.0;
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

    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(32, 32, 32));

    HFONT font = CreateFontW(-FontHeight(),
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

    const int text_width = std::max(0, static_cast<int>(client.right - client.left) - 2 * kMargin);
    m_view_height = std::max(0, static_cast<int>(client.bottom - client.top) - 2 * kMargin);

    if (m_status.empty() && !m_text.empty())
    {
        m_content_height = MeasureContent(dc, text_width);
        ClampScroll();
    }
    else
    {
        m_scroll = 0;
        m_content_height = 0;
    }

    // Word wrapping is always on, so vertical scrolling is the only axis that can overflow.
    IntersectClipRect(dc, client.left, client.top, client.right, client.bottom);

    RECT text_rect{ client.left + kMargin,
                    client.top + kMargin - m_scroll,
                    client.left + kMargin + text_width,
                    client.top + kMargin - m_scroll + std::max(m_content_height, m_view_height) };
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

bool TextPreviewer::Scroll(int steps, POINT)
{
    if (steps == 0 || m_content_height <= m_view_height || m_text.empty())
    {
        return false;
    }

    const int previous = m_scroll;
    m_scroll += steps * kScrollStep;
    ClampScroll();
    return m_scroll != previous;
}

int TextPreviewer::FontHeight() const
{
    return std::clamp(static_cast<int>(std::lround(kBaseFontHeight * m_zoom)), 8, 160);
}

bool TextPreviewer::Zoom(int steps, POINT)
{
    if (m_text.empty() || steps == 0)
    {
        return false;
    }

    const double previous = m_zoom;
    m_zoom = NextZoomLevel(m_zoom, steps);
    return m_zoom != previous;
}

bool TextPreviewer::ResetZoom()
{
    if (m_zoom == 1.0)
    {
        return false;
    }

    m_zoom = 1.0;
    return true;
}

int TextPreviewer::MeasureContent(HDC dc, int width) const
{
    if (width <= 0 || m_text.empty())
    {
        return 0;
    }

    RECT measure{ 0, 0, width, 0 };
    DrawTextW(dc, m_text.c_str(), -1, &measure, DT_CALCRECT | DT_LEFT | DT_TOP | DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX);
    return measure.bottom - measure.top;
}

void TextPreviewer::ClampScroll()
{
    const int max_scroll = std::max(0, m_content_height - m_view_height);
    m_scroll = std::clamp(m_scroll, 0, max_scroll);
}
