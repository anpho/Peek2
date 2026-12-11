#include "pch.h"
#include "EmlPreviewer.h"
#include "FileTypeDetector.h"
#include "Localization.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>
#include <shobjidl_core.h>
#include <wincodec.h>

namespace
{
    HFONT CreateFontPx(UINT dpi, int height, int weight, const wchar_t* face)
    {
        return CreateFontW(-MulDiv(height, static_cast<int>(dpi), 96),
                           0, 0, 0, weight, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
    }

    std::wstring Lowercase(std::wstring value)
    {
        std::transform(value.begin(), value.end(), value.begin(), ::towlower);
        return value;
    }

    std::wstring ReplaceEntity(std::wstring text, const std::wstring& from, const std::wstring& to)
    {
        size_t position = 0;
        while ((position = text.find(from, position)) != std::wstring::npos)
        {
            text.replace(position, from.size(), to);
            position += to.size();
        }
        return text;
    }

    std::wstring DecodeEntities(std::wstring text)
    {
        text = ReplaceEntity(std::move(text), L"&nbsp;", L" ");
        text = ReplaceEntity(std::move(text), L"&amp;", L"&");
        text = ReplaceEntity(std::move(text), L"&quot;", L"\"");
        text = ReplaceEntity(std::move(text), L"&apos;", L"'");
        text = ReplaceEntity(std::move(text), L"&#39;", L"'");
        text = ReplaceEntity(std::move(text), L"&lt;", L"<");
        text = ReplaceEntity(std::move(text), L"&gt;", L">");
        return text;
    }

    std::wstring EscapeHtml(const std::wstring& text)
    {
        std::wstring result;
        result.reserve(text.size());
        for (const wchar_t c : text)
        {
            switch (c)
            {
            case L'&': result += L"&amp;"; break;
            case L'<': result += L"&lt;"; break;
            case L'>': result += L"&gt;"; break;
            case L'"': result += L"&quot;"; break;
            default: result += c; break;
            }
        }
        return result;
    }

    bool IsRemote(const std::wstring& value)
    {
        const std::wstring url = Lowercase(value);
        return url.starts_with(L"http:") || url.starts_with(L"https:") ||
               url.starts_with(L"//") || url.starts_with(L"data:") ||
               url.starts_with(L"javascript:") || url.starts_with(L"file:");
    }

    void RemoveBlocks(std::wstring& html, const std::wstring& tag)
    {
        std::wstring lower = Lowercase(html);
        const std::wstring open = L"<" + tag;
        const std::wstring close = L"</" + tag;
        size_t position = 0;
        while (position < lower.size())
        {
            const size_t start = lower.find(open, position);
            if (start == std::wstring::npos)
            {
                break;
            }

            const size_t after = start + open.size();
            if (after < lower.size() && !std::isspace(static_cast<unsigned char>(lower[after])) &&
                lower[after] != L'>' && lower[after] != L'/')
            {
                position = after;
                continue;
            }

            const size_t open_end = lower.find(L'>', start);
            if (open_end == std::wstring::npos)
            {
                break;
            }

            const size_t close_start = lower.find(close, open_end);
            const size_t close_end = close_start == std::wstring::npos
                                         ? std::wstring::npos
                                         : lower.find(L'>', close_start);
            const size_t count = close_end == std::wstring::npos
                                     ? lower.size() - start
                                     : close_end + 1 - start;
            html.erase(start, count);
            lower.erase(start, count);
        }
    }

    std::wstring FilterAttributes(const std::wstring& tag)
    {
        std::wstring result;
        size_t position = 0;
        result += tag[position++];
        while (position < tag.size() && !std::isspace(static_cast<unsigned char>(tag[position])) &&
               tag[position] != L'>' && tag[position] != L'/')
        {
            result += tag[position++];
        }

        while (position < tag.size())
        {
            const size_t space_start = position;
            while (position < tag.size() && std::isspace(static_cast<unsigned char>(tag[position])))
            {
                ++position;
            }
            const std::wstring spaces = tag.substr(space_start, position - space_start);

            if (position >= tag.size() || tag[position] == L'>' || tag[position] == L'/')
            {
                result += spaces;
                result += tag.substr(position);
                break;
            }

            const size_t name_start = position;
            while (position < tag.size() && !std::isspace(static_cast<unsigned char>(tag[position])) &&
                   tag[position] != L'=' && tag[position] != L'>' && tag[position] != L'/')
            {
                ++position;
            }
            const size_t name_end = position;
            const std::wstring name_raw = tag.substr(name_start, name_end - name_start);
            const std::wstring name = Lowercase(name_raw);

            bool has_value = false;
            std::wstring value;
            while (position < tag.size() && std::isspace(static_cast<unsigned char>(tag[position])))
            {
                ++position;
            }
            if (position < tag.size() && tag[position] == L'=')
            {
                has_value = true;
                ++position;
                while (position < tag.size() && std::isspace(static_cast<unsigned char>(tag[position])))
                {
                    ++position;
                }
                if (position < tag.size() && (tag[position] == L'"' || tag[position] == L'\''))
                {
                    const wchar_t quote = tag[position++];
                    const size_t value_start = position;
                    while (position < tag.size() && tag[position] != quote)
                    {
                        ++position;
                    }
                    value = tag.substr(value_start, position - value_start);
                    if (position < tag.size())
                    {
                        ++position;
                    }
                }
                else
                {
                    const size_t value_start = position;
                    while (position < tag.size() &&
                           !std::isspace(static_cast<unsigned char>(tag[position])) &&
                           tag[position] != L'>')
                    {
                        ++position;
                    }
                    value = tag.substr(value_start, position - value_start);
                }
            }

            const bool drop = name.starts_with(L"on") ||
                              (name == L"style" && Lowercase(value).find(L"url(") != std::wstring::npos) ||
                              ((name == L"src" || name == L"href") && IsRemote(value));
            if (!drop)
            {
                result += spaces;
                result += name_raw;
                if (has_value)
                {
                    result += L"=\"";
                    result += EscapeHtml(value);
                    result += L"\"";
                }
            }
        }
        return result;
    }

    std::wstring SanitizeHtml(std::wstring html)
    {
        RemoveBlocks(html, L"script");
        RemoveBlocks(html, L"iframe");
        RemoveBlocks(html, L"object");
        RemoveBlocks(html, L"embed");
        RemoveBlocks(html, L"style");

        std::wstring result;
        size_t position = 0;
        while (position < html.size())
        {
            const size_t open = html.find(L'<', position);
            if (open == std::wstring::npos)
            {
                result += html.substr(position);
                break;
            }
            const size_t end = html.find(L'>', open);
            if (end == std::wstring::npos)
            {
                result += html.substr(position);
                break;
            }

            result += html.substr(position, open - position);
            const std::wstring tag = html.substr(open, end - open + 1);
            const std::wstring lower = Lowercase(tag);
            const bool unwanted = lower.starts_with(L"<link") ||
                                  (lower.starts_with(L"<meta") && lower.find(L"refresh") != std::wstring::npos);
            if (!unwanted)
            {
                result += FilterAttributes(tag);
            }
            position = end + 1;
        }
        return result;
    }

    std::wstring ImageExtension(const std::wstring& content_type)
    {
        if (content_type == L"image/png") return L".png";
        if (content_type == L"image/jpeg" || content_type == L"image/jpg") return L".jpg";
        if (content_type == L"image/gif") return L".gif";
        if (content_type == L"image/bmp") return L".bmp";
        return L".img";
    }

    std::wstring RewriteCidSources(std::wstring html,
                                   const std::map<std::wstring, std::wstring>& images)
    {
        if (images.empty())
        {
            return html;
        }

        size_t position = 0;
        while (true)
        {
            const std::wstring lower = Lowercase(html);
            const size_t cid_position = lower.find(L"cid:", position);
            if (cid_position == std::wstring::npos)
            {
                break;
            }
            position = cid_position;

            size_t quote = position;
            while (quote > 0 && html[quote - 1] != L'"' && html[quote - 1] != L'\'')
            {
                --quote;
            }
            if (quote == 0)
            {
                position += 4;
                continue;
            }

            const wchar_t delimiter = html[quote - 1];
            const size_t end = html.find(delimiter, position);
            if (end == std::wstring::npos)
            {
                break;
            }

            const std::wstring id = Lowercase(html.substr(position + 4, end - position - 4));
            const auto found = images.find(id);
            if (found == images.end())
            {
                position = end + 1;
                continue;
            }

            const std::wstring replacement = L"\"" + found->second + L"\"";
            html.replace(quote - 1, end - quote + 2, replacement);
            position = quote - 1 + replacement.size();
        }
        return html;
    }

    std::wstring AttributeValue(const std::wstring& tag, const std::wstring& name)
    {
        const std::wstring lower = Lowercase(tag);
        const std::wstring key = L" " + Lowercase(name) + L"=";
        const size_t found = lower.find(key);
        if (found == std::string::npos)
        {
            return {};
        }
        size_t start = found + key.size();
        if (start >= tag.size())
        {
            return {};
        }
        if (tag[start] == L'"' || tag[start] == L'\'')
        {
            const wchar_t quote = tag[start++];
            const size_t end = tag.find(quote, start);
            return end == std::string::npos ? tag.substr(start) : tag.substr(start, end - start);
        }
        const size_t end = tag.find_first_of(L" \t/>", start);
        return tag.substr(start, end == std::string::npos ? std::string::npos : end - start);
    }

    bool IsBlockTag(const std::wstring& name)
    {
        static constexpr const wchar_t* kBlocks[] = {
            L"p", L"div", L"br", L"li", L"ul", L"ol", L"tr", L"table",
            L"blockquote", L"h1", L"h2", L"h3", L"h4", L"h5", L"h6", L"hr"
        };
        for (const auto* block : kBlocks)
        {
            if (name == block)
            {
                return true;
            }
        }
        return false;
    }

    // Turns sanitized HTML into lines of text plus inline-image lines. This
    // keeps every visible character addressable for text selection.
    std::vector<EmlPreviewer::LogicalLine> HtmlToLines(const std::wstring& html)
    {
        std::vector<EmlPreviewer::LogicalLine> lines;
        std::wstring current;
        const auto flush = [&]() {
            if (!current.empty())
            {
                lines.push_back({ current, {} });
                current.clear();
            }
        };

        size_t position = 0;
        while (position < html.size())
        {
            if (html[position] != L'<')
            {
                current += html[position++];
                continue;
            }

            const size_t end = html.find(L'>', position);
            if (end == std::string::npos)
            {
                current += html.substr(position);
                break;
            }

            std::wstring tag = Lowercase(html.substr(position + 1, end - position - 1));
            if (tag.starts_with(L"img"))
            {
                flush();
                lines.push_back({ {}, AttributeValue(tag, L"src") });
            }
            else
            {
                const size_t space = tag.find_first_of(L" \t/");
                const std::wstring name = space == std::string::npos ? tag : tag.substr(0, space);
                if (IsBlockTag(name))
                {
                    flush();
                }
            }
            position = end + 1;
        }
        flush();
        return lines;
    }

    std::wstring SafeFileName(std::wstring name)
    {
        for (wchar_t& c : name)
        {
            if (c < 0x20 || c == L'<' || c == L'>' || c == L':' || c == L'"' ||
                c == L'/' || c == L'\\' || c == L'|' || c == L'?' || c == L'*')
            {
                c = L'_';
            }
        }
        return name;
    }

    bool WriteAttachment(const std::wstring& directory, const eml::Attachment& attachment)
    {
        std::wstring name = SafeFileName(attachment.name);
        if (name.empty())
        {
            name = L"attachment";
        }
        const std::filesystem::path target = std::filesystem::path(directory) / name;
        std::ofstream output(target, std::ios::binary | std::ios::trunc);
        if (!output)
        {
            return false;
        }
        output.write(reinterpret_cast<const char*>(attachment.bytes.data()),
                     static_cast<std::streamsize>(attachment.bytes.size()));
        return output.good();
    }

    HBITMAP LoadBitmap(const std::wstring& path, int& width, int& height)
    {
        CComPtr<IWICImagingFactory> factory;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&factory))))
        {
            return nullptr;
        }

        CComPtr<IWICBitmapDecoder> decoder;
        if (FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                      WICDecodeMetadataCacheOnLoad, &decoder)))
        {
            return nullptr;
        }
        CComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(decoder->GetFrame(0, &frame)))
        {
            return nullptr;
        }
        UINT w = 0;
        UINT h = 0;
        if (FAILED(frame->GetSize(&w, &h)))
        {
            return nullptr;
        }
        width = static_cast<int>(w);
        height = static_cast<int>(h);

        CComPtr<IWICFormatConverter> converter;
        if (FAILED(factory->CreateFormatConverter(&converter)) ||
            FAILED(converter->Initialize(frame, GUID_WICPixelFormat32bppBGRA,
                                         WICBitmapDitherTypeNone, nullptr, 0.0,
                                         WICBitmapPaletteTypeCustom)))
        {
            return nullptr;
        }

        HDC screen = GetDC(nullptr);
        if (!screen)
        {
            return nullptr;
        }
        HDC memory = CreateCompatibleDC(screen);
        ReleaseDC(nullptr, screen);
        if (!memory)
        {
            return nullptr;
        }

        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HBITMAP bitmap = CreateDIBSection(memory, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        DeleteDC(memory);
        if (!bitmap || !bits)
        {
            if (bitmap) DeleteObject(bitmap);
            return nullptr;
        }

        const UINT stride = static_cast<UINT>(width) * 4;
        if (FAILED(converter->CopyPixels(nullptr, stride, stride * static_cast<UINT>(height),
                                         static_cast<BYTE*>(bits))))
        {
            DeleteObject(bitmap);
            return nullptr;
        }
        return bitmap;
    }

}

bool EmlPreviewer::IsSupported(const FileItem& item)
{
    return !item.is_folder && _wcsicmp(item.path.extension().wstring().c_str(), L".eml") == 0;
}

EmlPreviewer::~EmlPreviewer()
{
    ReleaseImages();
}

void EmlPreviewer::SetHostWindow(HWND window)
{
    m_owner = window;
}

bool EmlPreviewer::ScrollMetrics(int& position, int& page, int& maximum) const
{
    if (!m_has_scrollbar)
    {
        return false;
    }
    position = m_scroll;
    page = std::max(1, m_view_height);
    maximum = std::max(page, m_content_height);
    return true;
}

void EmlPreviewer::SetFont(const std::wstring& family, int size)
{
    m_font_family = family;
    m_font_size = size;
}

HFONT EmlPreviewer::MakeFont(UINT dpi, int weight) const
{
    return CreateFontPx(dpi, m_font_size, weight,
                        m_font_family.empty() ? L"" : m_font_family.c_str());
}

void EmlPreviewer::ReleaseImages()
{
    for (const auto& path : m_temp_images)
    {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
    m_temp_images.clear();
}

bool EmlPreviewer::Load(const FileItem& item)
{
    ReleaseImages();
    m_scroll = 0;
    m_anchor = 0;
    m_focus = 0;
    m_selecting = false;
    m_selection.clear();
    m_link_rects.clear();
    m_attachment_indices.clear();
    m_owner = nullptr;

    eml::Message message;
    if (!eml::Parse(item.path, message))
    {
        return false;
    }
    m_message = std::move(message);
    for (size_t i = 0; i < m_message.attachments.size(); ++i)
    {
        if (!m_message.attachments[i].is_inline)
        {
            m_attachment_indices.push_back(i);
        }
    }
    m_path = item.path.wstring();

    WIN32_FILE_ATTRIBUTE_DATA data{};
    unsigned long long size = 0;
    if (GetFileAttributesExW(item.path.c_str(), GetFileExInfoStandard, &data))
    {
        size = (static_cast<unsigned long long>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    }
    m_size_text = preview::FormatBytes(size);

    std::wstring body = !m_message.html.empty()
                            ? SanitizeHtml(m_message.html)
                            : L"<p>" + EscapeHtml(m_message.text) + L"</p>";
    if (body.empty())
    {
        body = L"<p>" + i18n::Get(StringId::EmlNoBody) + L"</p>";
    }

    wchar_t temp[MAX_PATH]{};
    if (GetTempPathW(MAX_PATH, temp) > 0)
    {
        const std::wstring directory = std::wstring(temp) + L"Peek2\\eml\\";
        CreateDirectoryW(directory.c_str(), nullptr);
        std::map<std::wstring, std::wstring> images;
        for (size_t i = 0; i < m_message.attachments.size(); ++i)
        {
            const auto& attachment = m_message.attachments[i];
            if (attachment.content_id.empty())
            {
                continue;
            }
            const std::wstring file = directory + L"cid_" + std::to_wstring(i) +
                                      ImageExtension(attachment.content_type);
            std::ofstream output(file, std::ios::binary | std::ios::trunc);
            if (!output)
            {
                continue;
            }
            output.write(reinterpret_cast<const char*>(attachment.bytes.data()),
                         static_cast<std::streamsize>(attachment.bytes.size()));
            if (output.good())
            {
                images[Lowercase(attachment.content_id)] = file;
                m_temp_images.push_back(file);
            }
        }
        body = RewriteCidSources(body, images);
    }
    m_body = DecodeEntities(body);
    return true;
}

void EmlPreviewer::BuildLines(const RECT& client, HDC dc, UINT dpi)
{
    m_lines.clear();
    m_all_text.clear();
    m_visual_lines.clear();

    const auto field = [&](StringId label, const std::wstring& value) {
        if (!value.empty())
        {
            m_lines.push_back({ i18n::Get(label) + L": " + value, {} });
        }
    };
    field(StringId::EmlFrom, m_message.from);
    field(StringId::EmlTo, m_message.to);
    field(StringId::EmlCc, m_message.cc);
    field(StringId::EmlBcc, m_message.bcc);
    field(StringId::EmlSubject, m_message.subject);
    field(StringId::EmlDate, m_message.date);
    field(StringId::EmlSize, m_size_text);
    m_lines.push_back({ L"", {} });
    m_lines.push_back({ i18n::Get(StringId::EmlBody) + L":", {} });
    for (auto& line : HtmlToLines(m_body))
    {
        m_lines.push_back(std::move(line));
    }

    const int padding = MulDiv(24, static_cast<int>(dpi), 96);
    const int width = std::max(1, static_cast<int>(client.right - client.left) - padding * 2);
    for (const auto& line : m_lines)
    {
        if (!line.image.empty())
        {
            m_visual_lines.push_back({ 0, m_all_text.size(), {}, line.image, {} });
            m_all_text += L"\n";
            continue;
        }
        if (line.text.empty())
        {
            m_visual_lines.push_back({ 0, m_all_text.size(), L"", {}, {} });
            m_all_text += L"\n";
            continue;
        }

        size_t start = 0;
        while (start < line.text.size())
        {
            size_t low = start;
            size_t high = line.text.size();
            while (low < high)
            {
                const size_t middle = (low + high + 1) / 2;
                SIZE extent{};
                GetTextExtentPoint32W(dc, line.text.data() + start,
                                      static_cast<int>(middle - start), &extent);
                if (extent.cx <= width)
                {
                    low = middle;
                }
                else
                {
                    high = middle - 1;
                }
            }
            if (low == start)
            {
                low = start + 1;
            }
            const std::wstring part = line.text.substr(start, low - start);
            m_visual_lines.push_back({ 0, m_all_text.size(), part, {}, {} });
            m_all_text += part + L"\n";
            start = low;
        }
    }
}

void EmlPreviewer::Layout(const RECT& client, UINT dpi, HDC dc)
{
    const auto scale = [dpi](int value) { return MulDiv(value, static_cast<int>(dpi), 96); };
    const int padding = scale(24);
    const bool has_attachments = !m_attachment_indices.empty();

    // Lay the attachment links out left to right, wrapping when a row is full.
    // The panel only needs as many rows as the links actually take.
    const int link_gap = scale(14);
    const int link_height = scale(20);
    const int available_width = std::max(1, static_cast<int>(client.right - client.left) - padding * 2);
    std::vector<int> link_widths;
    int rows = 1;
    int row_width = 0;
    for (const size_t index : m_attachment_indices)
    {
        const auto& attachment = m_message.attachments[index];
        const std::wstring label = attachment.name + L" (" +
                                   preview::FormatBytes(attachment.bytes.size()) + L")";
        SIZE text{};
        GetTextExtentPoint32W(dc, label.c_str(), static_cast<int>(label.size()), &text);
        const int width = text.cx;
        link_widths.push_back(width);
        if (row_width > 0 && row_width + link_gap + width > available_width)
        {
            ++rows;
            row_width = width;
        }
        else
        {
            row_width += (row_width > 0 ? link_gap : 0) + width;
        }
    }
    const int panel_height = has_attachments
                                 ? scale(26) + rows * (link_height + scale(6))
                                 : 0;
    const int panel_top = has_attachments
                              ? std::max(static_cast<int>(client.top) + scale(120),
                                         static_cast<int>(client.bottom) - padding - panel_height)
                              : static_cast<int>(client.bottom) - padding;

    m_body_rect = { client.left + padding, client.top + padding,
                    client.right - padding, panel_top - (has_attachments ? scale(10) : 0) };
    m_view_height = std::max(0, static_cast<int>(m_body_rect.bottom - m_body_rect.top));

    // Scale the line height with the configured font size, otherwise a larger
    // font is crammed into the old fixed line box and looks like it did not apply.
    const int line_height = scale(MulDiv(m_font_size, 22, 14));
    const int gap = scale(4);
    const int image_max_height = scale(160);
    const int available = std::max(1, static_cast<int>(m_body_rect.right - m_body_rect.left));

    int y = m_body_rect.top - m_scroll;
    for (auto& line : m_visual_lines)
    {
        int height = line_height;
        line.draw_width = 0;
        line.draw_height = 0;
        if (!line.image.empty())
        {
            int image_width = 0;
            int image_height = 0;
            const HBITMAP bitmap = LoadBitmap(line.image, image_width, image_height);
            if (bitmap)
            {
                // Scale both dimensions by the same factor. A wide banner is
                // limited by the width, a tall one by the height; neither may
                // stretch one axis while leaving the other at its natural size.
                const double fit = std::min(1.0,
                                            std::min(static_cast<double>(available) / image_width,
                                                     static_cast<double>(image_max_height) / image_height));
                line.draw_width = std::max(1, static_cast<int>(std::lround(image_width * fit)));
                line.draw_height = std::max(1, static_cast<int>(std::lround(image_height * fit)));
                height = line.draw_height;
                DeleteObject(bitmap);
            }
            else
            {
                height = line_height;
            }
        }
        line.rect = { m_body_rect.left, y, m_body_rect.right, y + height };
        y += height + gap;
    }
    m_content_height = y - (m_body_rect.top - m_scroll) - gap;
    ClampScroll();

    m_link_rects.clear();
    if (!has_attachments)
    {
        return;
    }

    int x = client.left + padding;
    int link_y = panel_top + scale(20);
    for (size_t i = 0; i < m_attachment_indices.size() && i < link_widths.size(); ++i)
    {
        if (x > client.left + padding && x + link_widths[i] > client.right - padding)
        {
            x = client.left + padding;
            link_y += link_height + scale(6);
        }
        m_link_rects.push_back({ x, link_y, x + link_widths[i], link_y + link_height });
        x += link_widths[i] + link_gap;
    }
}

void EmlPreviewer::ClampScroll()
{
    const int maximum = std::max(0, m_content_height - m_view_height);
    m_scroll = std::clamp(m_scroll, 0, maximum);
}

void EmlPreviewer::Paint(HDC dc, const RECT& client)
{
    FillRect(dc, &client, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
    SetBkMode(dc, TRANSPARENT);

    const UINT dpi = m_dpi == 0 ? 96 : m_dpi;
    HFONT font = MakeFont(dpi, FW_NORMAL);
    const HGDIOBJ old_font = SelectObject(dc, font);

    BuildLines(client, dc, dpi);
    Layout(client, dpi, dc);

    // The host draws the standard scroll bar at the right edge of the window.
    // The body's right padding already leaves room for it.
    m_has_scrollbar = m_content_height > m_view_height;

    const size_t from = std::min(m_anchor, m_focus);
    const size_t to = std::max(m_anchor, m_focus);
    const bool has_selection = from < to;

    for (const auto& line : m_visual_lines)
    {
        if (line.rect.bottom <= m_body_rect.top || line.rect.top >= m_body_rect.bottom)
        {
            continue;
        }

        if (!line.image.empty())
        {
            int width = 0;
            int height = 0;
            const HBITMAP bitmap = LoadBitmap(line.image, width, height);
            if (bitmap)
            {
                HDC memory = CreateCompatibleDC(dc);
                const HGDIOBJ old = SelectObject(memory, bitmap);
                const int draw_width = line.draw_width > 0
                                           ? line.draw_width
                                           : std::min(width, static_cast<int>(line.rect.right - line.rect.left));
                const int draw_height = line.draw_height > 0
                                            ? line.draw_height
                                            : line.rect.bottom - line.rect.top;
                StretchBlt(dc, line.rect.left, line.rect.top, draw_width, draw_height,
                           memory, 0, 0, width, height, SRCCOPY);
                SelectObject(memory, old);
                DeleteDC(memory);
                DeleteObject(bitmap);
            }
            continue;
        }

        if (has_selection && !line.text.empty())
        {
            const size_t begin = std::max(from, line.text_start);
            const size_t end = std::min(to, line.text_start + line.text.size());
            if (begin < end)
            {
                SIZE before{};
                SIZE selected{};
                GetTextExtentPoint32W(dc, line.text.data(),
                                      static_cast<int>(begin - line.text_start), &before);
                GetTextExtentPoint32W(dc, line.text.data() + (begin - line.text_start),
                                      static_cast<int>(end - begin), &selected);
                RECT highlight{ line.rect.left + before.cx, line.rect.top,
                                line.rect.left + before.cx + selected.cx, line.rect.bottom };
                HBRUSH brush = CreateSolidBrush(RGB(190, 220, 255));
                FillRect(dc, &highlight, brush);
                DeleteObject(brush);
            }
        }

        SetTextColor(dc, RGB(32, 32, 32));
        RECT text_rect = line.rect;
        DrawTextW(dc, line.text.c_str(), -1, &text_rect,
                  DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
    }

    if (!m_attachment_indices.empty())
    {
        const int padding = MulDiv(24, static_cast<int>(dpi), 96);
        const int top = m_body_rect.bottom + MulDiv(10, static_cast<int>(dpi), 96);
        HPEN line_pen = CreatePen(PS_SOLID, 1, RGB(224, 224, 230));
        const HGDIOBJ old_pen = SelectObject(dc, line_pen);
        MoveToEx(dc, client.left + padding, top, nullptr);
        LineTo(dc, client.right - padding, top);
        SelectObject(dc, old_pen);
        if (line_pen)
        {
            DeleteObject(line_pen);
        }

        RECT title{ client.left + padding, top + MulDiv(6, static_cast<int>(dpi), 96),
                    client.right - padding, top + MulDiv(28, static_cast<int>(dpi), 96) };
        SetTextColor(dc, RGB(80, 80, 88));
        DrawTextW(dc, i18n::Get(StringId::EmlAttachments).c_str(), -1, &title,
                  DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);

        // Draw the attachments as hyperlinks, matching how a mail client shows
        // them. A left click opens the file; the context menu offers the other
        // actions. No buttons: the links only take the space their text needs.
        HFONT link_font = MakeFont(dpi, FW_NORMAL);
        const HGDIOBJ old_link_font = SelectObject(dc, link_font);
        SetTextColor(dc, RGB(9, 105, 218));
        for (size_t i = 0; i < m_attachment_indices.size() && i < m_link_rects.size(); ++i)
        {
            const size_t index = m_attachment_indices[i];
            const std::wstring label = m_message.attachments[index].name + L" (" +
                                       preview::FormatBytes(m_message.attachments[index].bytes.size()) + L")";
            RECT text = m_link_rects[i];
            DrawTextW(dc, label.c_str(), -1, &text,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            SIZE size{};
            GetTextExtentPoint32W(dc, label.c_str(), static_cast<int>(label.size()), &size);
            HBRUSH underline = CreateSolidBrush(RGB(9, 105, 218));
            RECT line{ text.left, text.bottom - 1, text.left + size.cx, text.bottom };
            FillRect(dc, &line, underline);
            DeleteObject(underline);
        }
        SelectObject(dc, old_link_font);
        if (link_font)
        {
            DeleteObject(link_font);
        }
    }

    SelectObject(dc, old_font);
    if (font)
    {
        DeleteObject(font);
    }
}

size_t EmlPreviewer::HitTest(HDC dc, POINT point) const
{
    for (const auto& line : m_visual_lines)
    {
        if (!PtInRect(&line.rect, point) || line.text.empty())
        {
            continue;
        }
        const int width = std::max(0, static_cast<int>(point.x - line.rect.left));
        size_t index = 0;
        while (index < line.text.size())
        {
            SIZE extent{};
            GetTextExtentPoint32W(dc, line.text.data(), static_cast<int>(index + 1), &extent);
            if (extent.cx > width)
            {
                break;
            }
            ++index;
        }
        return line.text_start + index;
    }
    return m_all_text.size();
}

bool EmlPreviewer::Scroll(int steps, POINT)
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

bool EmlPreviewer::OnVScroll(UINT code, int position)
{
    if (!m_has_scrollbar)
    {
        return false;
    }

    const int previous = m_scroll;
    const int page = std::max(1, m_view_height - 1);
    switch (code)
    {
    case SB_LINEUP: m_scroll -= 24; break;
    case SB_LINEDOWN: m_scroll += 24; break;
    case SB_PAGEUP: m_scroll -= page; break;
    case SB_PAGEDOWN: m_scroll += page; break;
    case SB_THUMBPOSITION:
    case SB_THUMBTRACK: m_scroll = position; break;
    case SB_TOP: m_scroll = 0; break;
    case SB_BOTTOM: m_scroll = m_content_height - m_view_height; break;
    default: return false;
    }

    ClampScroll();
    if (m_scroll == previous)
    {
        return false;
    }
    // The host invalidates on success; Paint reflows lines at the new offset.
    return true;
}

bool EmlPreviewer::HitAttachmentLink(POINT point, size_t& index) const
{
    for (size_t i = 0; i < m_link_rects.size(); ++i)
    {
        if (PtInRect(&m_link_rects[i], point) && i < m_attachment_indices.size())
        {
            index = i;
            return true;
        }
    }
    return false;
}

bool EmlPreviewer::OpenImageAt(POINT point)
{
    for (const auto& line : m_visual_lines)
    {
        if (line.image.empty())
        {
            continue;
        }
        // Only the drawn rectangle is clickable, not the whole row width.
        const int width = line.draw_width > 0
                              ? line.draw_width
                              : static_cast<int>(line.rect.right - line.rect.left);
        const RECT image_rect{ line.rect.left, line.rect.top,
                               line.rect.left + width,
                               line.rect.top + line.draw_height };
        if (!PtInRect(&image_rect, point))
        {
            continue;
        }

        const HWND owner = m_owner ? m_owner : GetActiveWindow();
        const HINSTANCE result = ShellExecuteW(owner, L"open", line.image.c_str(),
                                               nullptr, nullptr, SW_SHOWNORMAL);
        return reinterpret_cast<INT_PTR>(result) > 32;
    }
    return false;
}

bool EmlPreviewer::OnPointerDown(POINT point)
{
    size_t link = 0;
    if (HitAttachmentLink(point, link))
    {
        return OpenOne(m_attachment_indices[link]);
    }
    if (OpenImageAt(point))
    {
        return true;
    }

    HWND owner = m_owner ? m_owner : GetActiveWindow();
    HDC dc = GetDC(owner);
    HFONT font = MakeFont(m_dpi == 0 ? 96 : m_dpi, FW_NORMAL);
    const HGDIOBJ old_font = SelectObject(dc, font);
    m_anchor = m_focus = HitTest(dc, point);
    SelectObject(dc, old_font);
    DeleteObject(font);
    ReleaseDC(owner, dc);
    m_selecting = true;
    return true;
}

void EmlPreviewer::OnPointerMove(POINT point)
{
    if (!m_selecting)
    {
        return;
    }
    HWND owner = m_owner ? m_owner : GetActiveWindow();
    HDC dc = GetDC(owner);
    HFONT font = MakeFont(m_dpi == 0 ? 96 : m_dpi, FW_NORMAL);
    const HGDIOBJ old_font = SelectObject(dc, font);
    m_focus = HitTest(dc, point);
    SelectObject(dc, old_font);
    DeleteObject(font);
    ReleaseDC(owner, dc);
}

void EmlPreviewer::OnPointerUp()
{
    if (!m_selecting)
    {
        return;
    }
    m_selecting = false;
    const size_t from = std::min(m_anchor, m_focus);
    const size_t to = std::max(m_anchor, m_focus);
    m_selection = from < to ? m_all_text.substr(from, to - from) : std::wstring();
}

bool EmlPreviewer::CopySelection()
{
    const std::wstring text = m_selection.empty() ? m_all_text : m_selection;
    if (text.empty() || !OpenClipboard(m_owner))
    {
        return false;
    }
    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!memory)
    {
        CloseClipboard();
        return false;
    }
    wchar_t* target = static_cast<wchar_t*>(GlobalLock(memory));
    if (target)
    {
        wcscpy_s(target, text.size() + 1, text.c_str());
        GlobalUnlock(memory);
        SetClipboardData(CF_UNICODETEXT, memory);
    }
    else
    {
        GlobalFree(memory);
    }
    CloseClipboard();
    return true;
}

bool EmlPreviewer::OpenOne(size_t index)
{
    if (index >= m_message.attachments.size())
    {
        return false;
    }

    wchar_t temp[MAX_PATH]{};
    if (GetTempPathW(MAX_PATH, temp) == 0)
    {
        return false;
    }
    const std::wstring directory = std::wstring(temp) + L"Peek2\\eml\\open\\";
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);

    const auto& attachment = m_message.attachments[index];
    const std::wstring path = directory + SafeFileName(attachment.name);
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output)
    {
        return false;
    }
    output.write(reinterpret_cast<const char*>(attachment.bytes.data()),
                 static_cast<std::streamsize>(attachment.bytes.size()));
    output.close();
    if (!output)
    {
        return false;
    }
    m_temp_images.push_back(path);

    const HWND owner = m_owner ? m_owner : GetActiveWindow();
    const HINSTANCE result = ShellExecuteW(owner, L"open", path.c_str(),
                                           nullptr, nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(result) > 32;
}

bool EmlPreviewer::OnContextMenu(POINT point)
{
    size_t link = 0;
    const bool on_link = HitAttachmentLink(point, link);

    HMENU menu = CreatePopupMenu();
    if (!menu)
    {
        return false;
    }
    AppendMenuW(menu, MF_STRING, 1, i18n::Get(StringId::EmlOpen).c_str());
    AppendMenuW(menu, MF_STRING | (on_link ? 0 : MF_GRAYED), 2,
                i18n::Get(StringId::EmlSaveAs).c_str());
    AppendMenuW(menu, MF_STRING, 3, i18n::Get(StringId::EmlSaveAll).c_str());
    if (!on_link)
    {
        EnableMenuItem(menu, 1, MF_BYCOMMAND | MF_GRAYED);
    }

    const HWND owner = m_owner ? m_owner : GetActiveWindow();
    POINT screen = point;
    ::ClientToScreen(owner, &screen);
    const UINT command = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                          screen.x, screen.y, owner, nullptr);
    DestroyMenu(menu);

    switch (command)
    {
    case 1:
        return OpenOne(m_attachment_indices[link]);
    case 2:
        return SaveOne(m_attachment_indices[link]);
    case 3:
        return SaveAll();
    default:
        return false;
    }
}

bool EmlPreviewer::SaveOne(size_t index)
{
    if (index >= m_message.attachments.size())
    {
        return false;
    }

    CComPtr<IFileSaveDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(&dialog))))
    {
        return false;
    }

    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_OVERWRITEPROMPT | FOS_FORCEFILESYSTEM);
    COMDLG_FILTERSPEC filter{ L"All files", L"*.*" };
    dialog->SetFileTypes(1, &filter);
    const std::wstring name = SafeFileName(m_message.attachments[index].name);
    dialog->SetFileName(name.c_str());
    if (FAILED(dialog->Show(m_owner)))
    {
        return false;
    }

    CComPtr<IShellItem> selected;
    if (FAILED(dialog->GetResult(&selected)))
    {
        return false;
    }
    LPWSTR path = nullptr;
    if (FAILED(selected->GetDisplayName(SIGDN_FILESYSPATH, &path)) || !path)
    {
        return false;
    }
    const std::wstring target(path);
    CoTaskMemFree(path);

    std::ofstream output(target, std::ios::binary | std::ios::trunc);
    if (!output)
    {
        return false;
    }
    const auto& bytes = m_message.attachments[index].bytes;
    output.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    return output.good();
}

bool EmlPreviewer::SaveAll()
{
    if (m_attachment_indices.empty())
    {
        return false;
    }

    CComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_ALL,
                                IID_PPV_ARGS(&dialog))))
    {
        return false;
    }
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    if (FAILED(dialog->Show(m_owner)))
    {
        return false;
    }

    CComPtr<IShellItem> selected;
    if (FAILED(dialog->GetResult(&selected)))
    {
        return false;
    }
    LPWSTR path = nullptr;
    if (FAILED(selected->GetDisplayName(SIGDN_FILESYSPATH, &path)) || !path)
    {
        return false;
    }
    const std::wstring directory(path);
    CoTaskMemFree(path);

    bool ok = true;
    for (const size_t index : m_attachment_indices)
    {
        ok = WriteAttachment(directory, m_message.attachments[index]) && ok;
    }
    return ok;
}
