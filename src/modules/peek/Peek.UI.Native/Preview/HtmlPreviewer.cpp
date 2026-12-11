#include "pch.h"
#include "HtmlPreviewer.h"

#include "HtmlRenderer.h"
#include "MarkdownToHtml.h"
#include "TextFile.h"

namespace
{
    constexpr wchar_t kMarkdownExtensions[][16] =
        { L".md", L".markdown", L".mdown", L".mkd", L".mkdn", L".mdwn", L".mdtxt" };
    constexpr wchar_t kHtmlExtensions[][8] = { L".html", L".htm" };

    bool IsMarkdown(const std::wstring& extension)
    {
        for (const auto& candidate : kMarkdownExtensions)
        {
            if (_wcsicmp(extension.c_str(), candidate) == 0)
            {
                return true;
            }
        }

        return false;
    }

    bool IsHtml(const std::wstring& extension)
    {
        for (const auto& candidate : kHtmlExtensions)
        {
            if (_wcsicmp(extension.c_str(), candidate) == 0)
            {
                return true;
            }
        }

        return false;
    }

}

bool HtmlPreviewer::IsSupported(const FileItem& item)
{
    if (item.is_folder)
    {
        return false;
    }

    const std::wstring extension = item.path.extension().wstring();
    return IsMarkdown(extension) || IsHtml(extension);
}

void HtmlPreviewer::SetFont(const std::wstring& family, int size)
{
    m_font_family = family;
    m_font_size = size;
}

bool HtmlPreviewer::Load(const FileItem& item)
{
    const std::wstring content = preview::ReadTextFile(item.path);
    if (content.empty())
    {
        return false;
    }

    // Pictures that a page refers to with a relative address live next to the document.
    m_base = item.path.parent_path();

    // The pictures of the previous document are not needed any more.
    html::ReleaseImages();

    if (IsMarkdown(item.path.extension().wstring()))
    {
        m_page = markdown::ToHtml(content, item.name, m_font_family, m_font_size);
    }
    else
    {
        m_page = content;
    }

    m_scroll = 0;
    m_content_height = 0;
    return true;
}

void HtmlPreviewer::Paint(HDC dc, const RECT& client)
{
    m_view_height = std::max(0, static_cast<int>(client.bottom - client.top));
    m_content_height = html::Render(dc, client, m_page, m_dpi, m_scroll, m_base);
    ClampScroll();
}

bool HtmlPreviewer::Scroll(int steps, POINT)
{
    if (steps == 0 || m_content_height <= m_view_height)
    {
        return false;
    }

    const int previous = m_scroll;
    m_scroll += steps * 60;
    ClampScroll();
    return m_scroll != previous;
}

void HtmlPreviewer::ClampScroll()
{
    const int max_scroll = std::max(0, m_content_height - m_view_height);
    m_scroll = std::clamp(m_scroll, 0, max_scroll);
}
