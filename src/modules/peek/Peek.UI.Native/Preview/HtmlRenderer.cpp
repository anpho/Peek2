#include "pch.h"
#include "HtmlRenderer.h"

#include <wincodec.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <deque>
#include <filesystem>
#include <map>
#include <mutex>
#include <vector>

namespace
{
    constexpr COLORREF kTextColor = RGB(0x24, 0x29, 0x2F);
    constexpr COLORREF kHeadingColor = RGB(0x1F, 0x23, 0x28);
    constexpr COLORREF kLinkColor = RGB(0x09, 0x69, 0xDA);
    constexpr COLORREF kMutedColor = RGB(0x59, 0x63, 0x6E);
    constexpr COLORREF kBorderColor = RGB(0xD0, 0xD7, 0xDE);
    constexpr COLORREF kCodeColor = RGB(0x24, 0x29, 0x2F);
    constexpr COLORREF kCodeBackground = RGB(0xF6, 0xF8, 0xFA);
    constexpr COLORREF kQuoteBackground = RGB(0xF6, 0xF8, 0xFA);

    std::wstring ToLower(const std::wstring& text);

    // A picture that has been decoded once. Decoding is by far the most expensive part
    // of drawing a page, and the page is drawn again on every repaint and every scroll,
    // so the results are kept.
    struct CachedImage
    {
        HBITMAP bitmap = nullptr;
        int width = 0;
        int height = 0;
    };

    class ImageCache
    {
    public:
        ~ImageCache()
        {
            Clear();
        }

        CachedImage Get(const std::wstring& path)
        {
            std::lock_guard<std::mutex> lock(m_mutex);

            const auto found = m_images.find(path);
            if (found != m_images.end())
            {
                return found->second;
            }

            CachedImage image = Load(path);

            // A document can reference any number of pictures. Keep the ones that were
            // used last, so that the memory stays bounded.
            m_order.push_back(path);
            m_images[path] = image;
            while (m_order.size() > kMaxEntries)
            {
                const std::wstring oldest = m_order.front();
                m_order.pop_front();
                const auto entry = m_images.find(oldest);
                if (entry != m_images.end())
                {
                    if (entry->second.bitmap)
                    {
                        DeleteObject(entry->second.bitmap);
                    }

                    m_images.erase(entry);
                }
            }

            return image;
        }

        void Clear()
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            for (auto& [key, image] : m_images)
            {
                if (image.bitmap)
                {
                    DeleteObject(image.bitmap);
                }
            }

            m_images.clear();
            m_order.clear();
        }

    private:
        static constexpr size_t kMaxEntries = 24;

        static CachedImage Load(const std::wstring& path)
        {
            CachedImage result;

            CComPtr<IWICImagingFactory> factory;
            if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                        IID_PPV_ARGS(&factory))) ||
                !factory)
            {
                return result;
            }

            CComPtr<IWICBitmapDecoder> decoder;
            if (FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                                                          WICDecodeMetadataCacheOnLoad, &decoder)) ||
                !decoder)
            {
                return result;
            }

            CComPtr<IWICBitmapFrameDecode> frame;
            if (FAILED(decoder->GetFrame(0, &frame)) || !frame)
            {
                return result;
            }

            UINT width = 0;
            UINT height = 0;
            if (FAILED(frame->GetSize(&width, &height)) || width == 0 || height == 0)
            {
                return result;
            }

            CComPtr<IWICFormatConverter> converter;
            if (FAILED(factory->CreateFormatConverter(&converter)) || !converter)
            {
                return result;
            }

            if (FAILED(converter->Initialize(frame, GUID_WICPixelFormat32bppBGRA,
                                             WICBitmapDitherTypeNone, nullptr, 0.0,
                                             WICBitmapPaletteTypeCustom)))
            {
                return result;
            }

            HDC screen = GetDC(nullptr);
            if (!screen)
            {
                return result;
            }

            HDC memory = CreateCompatibleDC(screen);
            ReleaseDC(nullptr, screen);
            if (!memory)
            {
                return result;
            }

            BITMAPINFO info{};
            info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            info.bmiHeader.biWidth = static_cast<LONG>(width);
            info.bmiHeader.biHeight = -static_cast<LONG>(height);
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            info.bmiHeader.biCompression = BI_RGB;

            void* bits = nullptr;
            HBITMAP bitmap = CreateDIBSection(memory, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
            if (bitmap && bits)
            {
                const UINT stride = width * 4;
                if (SUCCEEDED(converter->CopyPixels(nullptr, stride, stride * height,
                                                    static_cast<BYTE*>(bits))))
                {
                    result.bitmap = bitmap;
                    result.width = static_cast<int>(width);
                    result.height = static_cast<int>(height);
                }
                else
                {
                    DeleteObject(bitmap);
                }
            }
            else if (bitmap)
            {
                DeleteObject(bitmap);
            }

            DeleteDC(memory);
            return result;
        }

        std::mutex m_mutex;
        std::map<std::wstring, CachedImage> m_images;
        std::deque<std::wstring> m_order;
    };

    ImageCache& Images()
    {
        static ImageCache cache;
        return cache;
    }

    // Turns the escaped characters of an address back into the characters they stand for.
    std::wstring PercentDecode(const std::wstring& text)
    {
        std::wstring result;
        result.reserve(text.size());

        for (size_t index = 0; index < text.size(); ++index)
        {
            if (text[index] == L'%' && index + 2 < text.size())
            {
                const std::wstring digits = text.substr(index + 1, 2);
                wchar_t* end = nullptr;
                const long value = std::wcstol(digits.c_str(), &end, 16);
                if (end && *end == L'\0' && value > 0 && value < 0x10000)
                {
                    result += static_cast<wchar_t>(value);
                    index += 2;
                    continue;
                }
            }

            result += text[index];
        }

        return result;
    }

    // The file a picture refers to, or an empty string when it is not a local file.
    std::wstring ResolveImagePath(const std::wstring& source, const std::filesystem::path& base)
    {
        if (source.empty())
        {
            return {};
        }

        // Anything that is not on this machine is left out: the renderer has no way to
        // fetch it, and a preview must not reach out to the network.
        const std::wstring lower = ToLower(source);
        if (lower.rfind(L"http://", 0) == 0 || lower.rfind(L"https://", 0) == 0 ||
            lower.rfind(L"data:", 0) == 0 || lower.rfind(L"//", 0) == 0)
        {
            return {};
        }

        std::wstring address = PercentDecode(source);
        if (ToLower(address).rfind(L"file://", 0) == 0)
        {
            address = address.substr(7);
        }

        const std::filesystem::path candidate(address);
        if (candidate.is_absolute())
        {
            return candidate.wstring();
        }

        if (base.empty())
        {
            return {};
        }

        return (base / candidate).lexically_normal().wstring();
    }

    // The nodes of the page.
    struct Node
    {
        bool is_text = false;
        std::wstring name;  // the name of the element in small letters
        std::wstring text;  // the text of a text node
        std::wstring source; // the address of a picture
        std::wstring link;  // the address of a link
        std::wstring type;  // the type of an input element
        bool checked = false; // whether a checkbox is ticked
        std::vector<Node> children;
    };

    // Characters that may be broken apart when a line is too long. Chinese, Japanese and
    // Korean text has no spaces, so a line can only be broken between two of these.
    constexpr bool IsWideCharacter(wchar_t c)
    {
        return (c >= 0x1100 && c <= 0x11FF) || // Hangul Jamo
               (c >= 0x2E80 && c <= 0x303F) || // CJK radicals and punctuation
               (c >= 0x3040 && c <= 0x30FF) || // Hiragana and Katakana
               (c >= 0x3130 && c <= 0x318F) || // Hangul compatibility
               (c >= 0x3400 && c <= 0x4DBF) || // CJK extension A
               (c >= 0x4E00 && c <= 0x9FFF) || // CJK unified ideographs
               (c >= 0xA000 && c <= 0xA4CF) || // Yi
               (c >= 0xAC00 && c <= 0xD7AF) || // Hangul syllables
               (c >= 0xF900 && c <= 0xFAFF) || // CJK compatibility ideographs
               (c >= 0xFE30 && c <= 0xFE4F) || // CJK compatibility forms
               (c >= 0xFF00 && c <= 0xFF60) || // Fullwidth forms
               (c >= 0xFFE0 && c <= 0xFFE6);
    }

    // The line height GitHub uses for running text, and the tighter one it uses for
    // headings. The renderer used to add a fixed number of pixels to the font size,
    // which left the lines too close together and cut the bottom off tall glyphs.
    constexpr double kBodyLineHeight = 1.65;
    constexpr double kHeadingLineHeight = 1.25;

    // Splits a text at the given character.
    std::vector<std::wstring> Split(const std::wstring& text, wchar_t separator)
    {
        std::vector<std::wstring> parts;
        size_t start = 0;
        while (true)
        {
            const size_t position = text.find(separator, start);
            if (position == std::wstring::npos)
            {
                parts.push_back(text.substr(start));
                break;
            }

            parts.push_back(text.substr(start, position - start));
            start = position + 1;
        }

        return parts;
    }

    std::wstring ToLower(const std::wstring& text)
    {
        std::wstring result = text;
        for (wchar_t& c : result)
        {
            c = static_cast<wchar_t>(std::towlower(c));
        }

        return result;
    }

    std::wstring DecodeEntities(const std::wstring& text)
    {
        std::wstring result;
        result.reserve(text.size());

        for (size_t index = 0; index < text.size(); ++index)
        {
            if (text[index] != L'&')
            {
                result += text[index];
                continue;
            }

            const size_t end = text.find(L';', index);
            if (end == std::wstring::npos || end - index > 10)
            {
                result += text[index];
                continue;
            }

            const std::wstring name = text.substr(index + 1, end - index - 1);
            if (name == L"amp")
            {
                result += L'&';
            }
            else if (name == L"lt")
            {
                result += L'<';
            }
            else if (name == L"gt")
            {
                result += L'>';
            }
            else if (name == L"quot")
            {
                result += L'"';
            }
            else if (name == L"apos" || name == L"#39")
            {
                result += L'\'';
            }
            else if (name == L"nbsp")
            {
                result += L' ';
            }
            else if (name.size() > 1 && name[0] == L'#')
            {
                wchar_t code = 0;
                if (name[1] == L'x' || name[1] == L'X')
                {
                    code = static_cast<wchar_t>(std::wcstol(name.c_str() + 2, nullptr, 16));
                }
                else
                {
                    code = static_cast<wchar_t>(std::wcstol(name.c_str() + 1, nullptr, 10));
                }

                result += code != 0 ? code : L'&';
            }
            else
            {
                result += text.substr(index, end - index + 1);
            }

            index = end;
        }

        return result;
    }

    // The parser of the page.
    //
    // The elements are kept in a tree. While the page is read, the place of the
    // element that is open is remembered as the way down the tree, and not as a
    // pointer, because the tree moves its elements when it grows.
    class Parser
    {
    public:
        explicit Parser(const std::wstring& page) :
            m_page(page)
        {
        }

        std::vector<Node> Parse()
        {
            while (m_position < m_page.size())
            {
                if (m_page[m_position] == L'<')
                {
                    if (!ReadTag())
                    {
                        break;
                    }

                    continue;
                }

                const size_t start = m_position;
                while (m_position < m_page.size() && m_page[m_position] != L'<')
                {
                    ++m_position;
                }

                Node text;
                text.is_text = true;
                text.text = DecodeEntities(m_page.substr(start, m_position - start));
                Current()->children.push_back(text);
            }

            return m_root.children;
        }

    private:
        // The element that is currently open.
        Node* Current()
        {
            Node* node = &m_root;
            for (const size_t index : m_path)
            {
                node = &node->children[index];
            }

            return node;
        }

        // The name of the element that is open at the given depth.
        std::wstring NameAt(size_t depth) const
        {
            const Node* node = &m_root;
            for (size_t index = 0; index <= depth && index < m_path.size(); ++index)
            {
                node = &node->children[m_path[index]];
            }

            return node->name;
        }

        // Reads a tag. Returns false when the page ends.
        bool ReadTag()
        {
            ++m_position; // the sign of the tag

            if (m_position < m_page.size() && m_page[m_position] == L'!')
            {
                // A comment or a declaration.
                const size_t end = m_page.find(L'>', m_position);
                if (end == std::wstring::npos)
                {
                    m_position = m_page.size();
                    return false;
                }

                m_position = end + 1;
                return true;
            }

            const bool closing = m_position < m_page.size() && m_page[m_position] == L'/';
            if (closing)
            {
                ++m_position;
            }

            const size_t name_start = m_position;
            while (m_position < m_page.size() && m_page[m_position] != L'>' &&
                   m_page[m_position] != L'/' && !std::iswspace(m_page[m_position]))
            {
                ++m_position;
            }

            const std::wstring name = ToLower(m_page.substr(name_start, m_position - name_start));

            // The attributes of the tag.
            std::map<std::wstring, std::wstring> attributes;
            while (m_position < m_page.size() && m_page[m_position] != L'>')
            {
                if (std::iswspace(m_page[m_position]) || m_page[m_position] == L'/')
                {
                    ++m_position;
                    continue;
                }

                const size_t key_start = m_position;
                while (m_position < m_page.size() && m_page[m_position] != L'=' &&
                       m_page[m_position] != L'>' && !std::iswspace(m_page[m_position]))
                {
                    ++m_position;
                }

                const std::wstring key = ToLower(m_page.substr(key_start, m_position - key_start));
                std::wstring value;
                if (m_position < m_page.size() && m_page[m_position] == L'=')
                {
                    ++m_position;
                    if (m_position < m_page.size() && (m_page[m_position] == L'"' || m_page[m_position] == L'\''))
                    {
                        const wchar_t quote = m_page[m_position];
                        ++m_position;
                        const size_t value_start = m_position;
                        while (m_position < m_page.size() && m_page[m_position] != quote)
                        {
                            ++m_position;
                        }

                        value = m_page.substr(value_start, m_position - value_start);
                        if (m_position < m_page.size())
                        {
                            ++m_position;
                        }
                    }
                    else
                    {
                        const size_t value_start = m_position;
                        while (m_position < m_page.size() && m_page[m_position] != L'>' &&
                               !std::iswspace(m_page[m_position]))
                        {
                            ++m_position;
                        }

                        value = m_page.substr(value_start, m_position - value_start);
                    }
                }

                if (!key.empty())
                {
                    attributes[key] = DecodeEntities(value);
                }
            }

            const bool empty = m_position < m_page.size() && m_page[m_position] == L'/';
            if (m_position < m_page.size() && m_page[m_position] == L'>')
            {
                ++m_position;
            }

            if (closing)
            {
                // The tag is closed, so the last open element of the same name is
                // closed together with the elements that are inside of it.
                for (size_t depth = m_path.size(); depth > 0; --depth)
                {
                    if (NameAt(depth - 1) == name)
                    {
                        m_path.resize(depth - 1);
                        break;
                    }
                }

                return true;
            }

            if (name == L"script" || name == L"style" || name == L"head")
            {
                // The content of these is not shown, so the text of the element is
                // jumped over. The tag name is normalized but the page is not, so
                // look for the closing tag in a lower-cased copy of the remainder.
                const std::wstring lower = ToLower(m_page.substr(m_position));
                const size_t end = lower.find(L"</" + name);
                if (end == std::wstring::npos)
                {
                    m_position = m_page.size();
                }
                else
                {
                    const size_t tag_end = m_page.find(L'>', m_position + end);
                    m_position = tag_end == std::wstring::npos ? m_page.size() : tag_end + 1;
                }

                return true;
            }

            Node element;
            element.name = name;
            const auto source = attributes.find(L"src");
            if (source != attributes.end())
            {
                element.source = source->second;
            }

            const auto href = attributes.find(L"href");
            if (href != attributes.end())
            {
                element.link = href->second;
            }

            const auto type = attributes.find(L"type");
            if (type != attributes.end())
            {
                element.type = ToLower(type->second);
            }

            element.checked = attributes.find(L"checked") != attributes.end();

            Node* parent = Current();
            parent->children.push_back(element);
            if (!empty && name != L"br" && name != L"hr" && name != L"img" && name != L"input")
            {
                m_path.push_back(parent->children.size() - 1);
            }

            return true;
        }

        const std::wstring& m_page;
        size_t m_position = 0;
        Node m_root;
        std::vector<size_t> m_path;
    };

    // A piece of text with its format.
    struct Run
    {
        std::wstring text;
        bool bold = false;
        bool italic = false;
        bool code = false;
        bool link = false;
    };

    void CollectRuns(const Node& node, std::vector<Run>& runs, bool bold, bool italic, bool code, bool link)
    {
        if (node.is_text)
        {
            Run run;
            run.text = node.text;
            run.bold = bold;
            run.italic = italic;
            run.code = code;
            run.link = link;
            runs.push_back(run);
            return;
        }

        const bool is_bold = bold || node.name == L"strong" || node.name == L"b";
        const bool is_italic = italic || node.name == L"em" || node.name == L"i";
        const bool is_code = code || node.name == L"code" || node.name == L"kbd" || node.name == L"samp";
        const bool is_link = link || node.name == L"a";

        for (const Node& child : node.children)
        {
            CollectRuns(child, runs, is_bold, is_italic, is_code, is_link);
        }
    }

    // The drawer of the page.
    class Painter
    {
    public:
        Painter(HDC dc, const RECT& area, UINT dpi, int offset, const std::filesystem::path& base) :
            m_dc(dc),
            m_area(area),
            m_dpi(dpi == 0 ? 96 : dpi),
            m_offset(offset),
            m_base(base)
        {
            m_margin = Scale(28);
            m_left = area.left + m_margin;
            m_right = area.right - m_margin;
            m_y = area.top + m_margin - offset;
        }

        ~Painter()
        {
            for (const auto& [key, font] : m_fonts)
            {
                DeleteObject(font);
            }
        }

        void Render(const std::vector<Node>& nodes);

        int Height() const { return m_y + m_offset - m_area.top; }

    private:
        int Scale(int value) const { return MulDiv(value, static_cast<int>(m_dpi), 96); }

        // The height of a line of text of the given font size.
        int LineHeight(int font_size, double factor) const
        {
            return std::max(1, static_cast<int>(std::lround(Scale(font_size) * factor)));
        }

        HFONT Font(int height, int weight, bool fixed) const;

        void DrawBlocks(const std::vector<Node>& nodes, int indent);
        void DrawBlock(const Node& node, int indent);
        void DrawParagraph(const std::vector<Node>& children, int indent, int height, int weight, COLORREF color, bool rule, double factor);
        void DrawList(const Node& node, int indent, bool ordered);
        void DrawTable(const Node& node, int indent);
        void DrawCode(const std::vector<Node>& children, int indent);
        void DrawQuote(const Node& node, int indent);
        void DrawRule(int indent);
        void DrawPicture(const Node& node, int indent);
        void DrawCheckbox(const RECT& box, bool checked);
        void DrawRuns(const std::vector<Run>& runs, int left, int height, int weight, COLORREF color, double factor);
        void DrawTextLine(const std::wstring& text, int x, int y, int height, int weight, COLORREF color, bool fixed, bool underline, double factor);
        std::wstring PlainText(const Node& node) const;

        HDC m_dc;
        RECT m_area{};
        UINT m_dpi = 96;
        int m_margin = 0;
        int m_left = 0;
        int m_right = 0;
        int m_y = 0;
        int m_offset = 0;
        mutable std::map<int, HFONT> m_fonts;

        // While measuring, the layout is computed but nothing is drawn. Tables use it to
        // learn how tall a row has to be before they draw it.
        bool m_measuring = false;

        // The directory of the document, which relative picture addresses are resolved
        // against.
        std::filesystem::path m_base;
    };

    HFONT Painter::Font(int height, int weight, bool fixed) const
    {
        const int key = height * 4 + (weight == FW_BOLD ? 2 : 0) + (fixed ? 1 : 0);
        const auto found = m_fonts.find(key);
        if (found != m_fonts.end())
        {
            return found->second;
        }

        HFONT font = CreateFontW(-Scale(height),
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
                                 fixed ? FIXED_PITCH | FF_MODERN : DEFAULT_PITCH | FF_DONTCARE,
                                 fixed ? L"Consolas" : L"Segoe UI");
        m_fonts[key] = font;
        return font;
    }

    void Painter::DrawTextLine(const std::wstring& text,
                                int x,
                                int y,
                                int height,
                                int weight,
                                COLORREF color,
                                bool fixed,
                                bool underline,
                                double factor)
    {
        if (text.empty() || m_measuring)
        {
            return;
        }

        const HFONT font = Font(height, weight, fixed);
        const HGDIOBJ old_font = SelectObject(m_dc, font);
        const COLORREF old_color = SetTextColor(m_dc, color);

        // The rectangle has to be as tall as the line, not as tall as the font. Tall
        // glyphs - Chinese ones in particular - do not fit into the height of the font
        // itself, and were cut off at the bottom.
        const int line_height = LineHeight(height, factor);
        RECT line{ x, y, m_right, y + line_height };
        DrawTextW(m_dc, text.c_str(), -1, &line, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);

        if (underline)
        {
            RECT line_underline{ x, y + Scale(height) + 2, m_right, y + Scale(height) + 3 };
            FillRect(m_dc, &line_underline, static_cast<HBRUSH>(GetStockObject(GRAY_BRUSH)));
        }

        SetTextColor(m_dc, old_color);
        SelectObject(m_dc, old_font);
    }

    void Painter::DrawRuns(const std::vector<Run>& runs,
                            int left,
                            int height,
                            int weight,
                            COLORREF color,
                            double factor)
    {
        // The text is measured piece by piece, so that the lines can be broken where it
        // is needed. A piece is a word, a single wide character or a space.
        struct Word
        {
            std::wstring text;
            bool code = false;
            bool link = false;
        };

        std::vector<Word> words;
        for (const Run& run : runs)
        {
            std::wstring word;
            const auto flush = [&]() {
                if (!word.empty())
                {
                    words.push_back({ word, run.code, run.link });
                    word.clear();
                }
            };

            for (const wchar_t c : run.text)
            {
                if (c == L' ' || c == L'\t' || c == L'\n' || c == L'\r')
                {
                    flush();
                    words.push_back({ L" ", run.code, run.link });
                    continue;
                }

                // Text without spaces can only be broken between two wide characters,
                // so each of them is a piece of its own.
                if (IsWideCharacter(c))
                {
                    flush();
                    words.push_back({ std::wstring(1, c), run.code, run.link });
                    continue;
                }

                word += c;
            }

            flush();
        }

        const int line_height = LineHeight(height, factor);
        const int code_pad = Scale(3);
        int x = left;
        int line_top = m_y;

        for (const Word& word : words)
        {
            const int weight_here = word.code ? FW_NORMAL : weight;
            const int size_here = word.code ? height - 1 : height;
            const HFONT font = Font(size_here, weight_here, word.code);
            const HGDIOBJ old_font = SelectObject(m_dc, font);
            RECT measure{ 0, 0, 0, 0 };
            DrawTextW(m_dc, word.text.c_str(), -1, &measure, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
            const int text_width = measure.right - measure.left;
            SelectObject(m_dc, old_font);

            // A piece of code sits in a box of its own, which takes room on both sides.
            const int advance = word.code ? text_width + 2 * code_pad : text_width;

            if (x + advance > m_right && x > left && word.text != L" ")
            {
                x = left;
                line_top += line_height;
            }

            if (word.code && !m_measuring)
            {
                RECT box{ x, line_top + 2, x + advance, line_top + line_height - 2 };
                const HBRUSH brush = CreateSolidBrush(kCodeBackground);
                FillRect(m_dc, &box, brush);
                DeleteObject(brush);
            }

            const COLORREF word_color = word.link ? kLinkColor : color;
            DrawTextLine(word.text,
                         word.code ? x + code_pad : x,
                         line_top,
                         size_here,
                         weight_here,
                         word_color,
                         word.code,
                         word.link,
                         factor);
            x += advance;
        }

        m_y = line_top + line_height;
    }

    void Painter::DrawParagraph(const std::vector<Node>& children,
                                int indent,
                                int height,
                                int weight,
                                COLORREF color,
                                bool rule,
                                double factor)
    {
        std::vector<Run> runs;
        for (const Node& child : children)
        {
            CollectRuns(child, runs, false, false, false, false);
        }

        if (runs.empty())
        {
            m_y += Scale(8);
            return;
        }

        DrawRuns(runs, m_left + indent, height, weight, color, factor);

        if (rule)
        {
            RECT line{ m_left, m_y + Scale(4), m_right, m_y + Scale(5) };
            FillRect(m_dc, &line, static_cast<HBRUSH>(GetStockObject(GRAY_BRUSH)));
            m_y += Scale(14);
        }
        else
        {
            m_y += Scale(14);
        }
    }

    void Painter::DrawCheckbox(const RECT& box, bool checked)
    {
        if (m_measuring)
        {
            return;
        }

        const HBRUSH brush = CreateSolidBrush(RGB(255, 255, 255));
        FillRect(m_dc, &box, brush);
        DeleteObject(brush);

        const HPEN pen = CreatePen(PS_SOLID, 1, kMutedColor);
        const HGDIOBJ old_pen = SelectObject(m_dc, pen);
        const HGDIOBJ old_brush = SelectObject(m_dc, GetStockObject(NULL_BRUSH));
        Rectangle(m_dc, box.left, box.top, box.right, box.bottom);
        SelectObject(m_dc, old_brush);
        SelectObject(m_dc, old_pen);
        DeleteObject(pen);

        if (checked)
        {
            // A tick drawn as two strokes, so that it does not depend on a font.
            const HPEN tick = CreatePen(PS_SOLID, std::max(1, Scale(2)), kLinkColor);
            const HGDIOBJ previous = SelectObject(m_dc, tick);
            const int width = box.right - box.left;
            const int height = box.bottom - box.top;
            MoveToEx(m_dc, box.left + width / 4, box.top + height / 2, nullptr);
            LineTo(m_dc, box.left + width / 2 - 1, box.bottom - height / 4);
            LineTo(m_dc, box.right - width / 4, box.top + height / 4);
            SelectObject(m_dc, previous);
            DeleteObject(tick);
        }
    }

    void Painter::DrawList(const Node& node, int indent, bool ordered)
    {
        int number = 1;
        for (const Node& child : node.children)
        {
            if (child.is_text)
            {
                continue;
            }

            if (child.name != L"li")
            {
                DrawBlock(child, indent);
                continue;
            }

            const std::wstring marker = ordered ? std::to_wstring(number) + L"." : L"•";
            ++number;

            // A task list item starts with a checkbox instead of a bullet.
            const Node* checkbox = nullptr;
            for (const Node& item : child.children)
            {
                if (!item.is_text && item.name == L"input" && item.type == L"checkbox")
                {
                    checkbox = &item;
                    break;
                }
            }

            int text_offset = 0;
            if (checkbox)
            {
                const int side = Scale(14);
                const int line_height = LineHeight(14, kBodyLineHeight);
                const RECT box{ m_left + indent,
                                m_y + (line_height - side) / 2,
                                m_left + indent + side,
                                m_y + (line_height - side) / 2 + side };
                DrawCheckbox(box, checkbox->checked);
                text_offset = side + Scale(8);
            }
            else
            {
                const HFONT font = Font(14, FW_NORMAL, false);
                const HGDIOBJ old_font = SelectObject(m_dc, font);
                RECT measure{ 0, 0, 0, 0 };
                DrawTextW(m_dc, marker.c_str(), -1, &measure, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
                const int marker_width = measure.right - measure.left;
                SelectObject(m_dc, old_font);

                DrawTextLine(marker, m_left + indent, m_y, 14, FW_NORMAL, kMutedColor, false, false, kBodyLineHeight);
                text_offset = marker_width + Scale(10);
            }

            std::vector<Run> runs;
            for (const Node& item : child.children)
            {
                // The checkbox itself carries no text.
                if (!item.is_text && item.name == L"input")
                {
                    continue;
                }

                CollectRuns(item, runs, false, false, false, false);
            }

            DrawRuns(runs, m_left + indent + text_offset, 14, FW_NORMAL, kTextColor, kBodyLineHeight);
            m_y += Scale(4);
        }
    }

    std::wstring Painter::PlainText(const Node& node) const
    {
        if (node.is_text)
        {
            return node.text;
        }

        std::wstring result;
        for (const Node& child : node.children)
        {
            result += PlainText(child);
            if (child.name == L"p" || child.name == L"div" || child.name == L"br")
            {
                result += L"\n";
            }
        }

        return result;
    }

    void Painter::DrawCode(const std::vector<Node>& children, int indent)
    {
        std::wstring code;
        for (const Node& child : children)
        {
            code += PlainText(child);
        }

        if (code.empty())
        {
            return;
        }

        const int top = m_y;
        const int height = LineHeight(13, 1.5);
        const int lines = static_cast<int>(std::count(code.begin(), code.end(), L'\n')) + 1;
        const int bottom = top + lines * height + Scale(14);

        RECT background{ m_left + indent, top, m_right, bottom };
        FillRect(m_dc, &background, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));

        const HBRUSH brush = CreateSolidBrush(kCodeBackground);
        FillRect(m_dc, &background, brush);
        DeleteObject(brush);

        int y = top + Scale(8);
        for (const auto& line : Split(code, L'\n'))
        {
            DrawTextLine(line, m_left + indent + Scale(12), y, 13, FW_NORMAL, kCodeColor, true, false, 1.5);
            y += height;
        }

        m_y = bottom + Scale(14);
    }

    void Painter::DrawQuote(const Node& node, int indent)
    {
        const int top = m_y;
        const int left = m_left + indent;

        std::vector<Run> runs;
        for (const Node& child : node.children)
        {
            CollectRuns(child, runs, false, false, false, false);
        }

        DrawRuns(runs, m_left + indent + Scale(14), 14, FW_NORMAL, kMutedColor, kBodyLineHeight);

        RECT bar{ left, top, left + Scale(3), m_y - Scale(4) };
        const HBRUSH brush = CreateSolidBrush(kBorderColor);
        FillRect(m_dc, &bar, brush);
        DeleteObject(brush);

        m_y += Scale(10);
    }

    void Painter::DrawRule(int indent)
    {
        RECT line{ m_left + indent, m_y + Scale(6), m_right, m_y + Scale(7) };
        FillRect(m_dc, &line, static_cast<HBRUSH>(GetStockObject(GRAY_BRUSH)));
        m_y += Scale(18);
    }

    void Painter::DrawPicture(const Node& node, int indent)
    {
        const int left = m_left + indent;
        const int available = m_right - left;
        if (available <= 0)
        {
            return;
        }

        const std::wstring path = ResolveImagePath(node.source, m_base);
        if (path.empty())
        {
            // A picture that cannot be shown still takes the room a picture would take,
            // so that the rest of the page does not jump around.
            m_y += Scale(6);
            return;
        }

        const CachedImage image = Images().Get(path);
        if (!image.bitmap || image.width <= 0 || image.height <= 0)
        {
            m_y += Scale(6);
            return;
        }

        // A picture is never drawn wider than the page. It keeps its proportions.
        int draw_width = image.width;
        int draw_height = image.height;
        if (draw_width > available)
        {
            const double ratio = static_cast<double>(available) / draw_width;
            draw_width = available;
            draw_height = std::max(1, static_cast<int>(std::lround(image.height * ratio)));
        }

        m_y += Scale(8);
        const int top = m_y;

        if (!m_measuring)
        {
            HDC memory = CreateCompatibleDC(m_dc);
            if (memory)
            {
                const HGDIOBJ previous = SelectObject(memory, image.bitmap);
                SetStretchBltMode(m_dc, HALFTONE);
                SetBrushOrgEx(m_dc, 0, 0, nullptr);
                StretchBlt(m_dc,
                           left,
                           top,
                           draw_width,
                           draw_height,
                           memory,
                           0,
                           0,
                           image.width,
                           image.height,
                           SRCCOPY);
                SelectObject(memory, previous);
                DeleteDC(memory);
            }
        }

        m_y = top + draw_height + Scale(12);
    }

    void Painter::DrawTable(const Node& node, int indent)
    {
        // The rows of the table are collected first, so that the width of the
        // columns can be measured.
        struct Cell
        {
            std::vector<Run> runs;
            bool header = false;
        };

        std::vector<std::vector<Cell>> rows;
        std::vector<size_t> columns;

        for (const Node& child : node.children)
        {
            if (child.is_text || (child.name != L"tr" && child.name != L"thead" && child.name != L"tbody"))
            {
                continue;
            }

            if (child.name == L"tr")
            {
                std::vector<Cell> row;
                for (const Node& cell : child.children)
                {
                    if (cell.is_text || (cell.name != L"td" && cell.name != L"th"))
                    {
                        continue;
                    }

                    Cell entry;
                    entry.header = cell.name == L"th";
                    for (const Node& item : cell.children)
                    {
                        CollectRuns(item, entry.runs, false, false, false, false);
                    }

                    row.push_back(entry);
                }

                if (!row.empty())
                {
                    rows.push_back(row);
                    columns.push_back(row.size());
                }

                continue;
            }

            for (const Node& row_node : child.children)
            {
                if (row_node.is_text || row_node.name != L"tr")
                {
                    continue;
                }

                std::vector<Cell> row;
                for (const Node& cell : row_node.children)
                {
                    if (cell.is_text || (cell.name != L"td" && cell.name != L"th"))
                    {
                        continue;
                    }

                    Cell entry;
                    entry.header = cell.name == L"th";
                    for (const Node& item : cell.children)
                    {
                        CollectRuns(item, entry.runs, false, false, false, false);
                    }

                    row.push_back(entry);
                }

                if (!row.empty())
                {
                    rows.push_back(row);
                    columns.push_back(row.size());
                }
            }
        }

        if (rows.empty())
        {
            return;
        }

        size_t count = 0;
        for (const size_t value : columns)
        {
            count = std::max(count, value);
        }

        const int left = m_left + indent;
        const int width = m_right - left;
        const int column_width = width / static_cast<int>(count);
        const int cell_pad_x = Scale(8);
        const int cell_pad_y = Scale(6);

        for (const auto& row : rows)
        {
            const int top = m_y;

            // The height of the row follows its tallest cell. The text is laid out once
            // without drawing anything, which is cheap and tells how much room it needs.
            int content_height = LineHeight(13, kBodyLineHeight);
            const bool was_measuring = m_measuring;
            m_measuring = true;
            for (size_t index = 0; index < count; ++index)
            {
                if (index >= row.size())
                {
                    continue;
                }

                const int saved_y = m_y;
                const int saved_right = m_right;
                m_right = left + static_cast<int>(index + 1) * column_width - cell_pad_x;
                DrawRuns(row[index].runs,
                         left + static_cast<int>(index) * column_width + cell_pad_x,
                         13,
                         row[index].header ? FW_BOLD : FW_NORMAL,
                         kTextColor,
                         kBodyLineHeight);
                content_height = std::max(content_height, m_y - saved_y);
                m_y = saved_y;
                m_right = saved_right;
            }
            m_measuring = was_measuring;

            const int row_height = content_height + 2 * cell_pad_y;

            int x = left;
            for (size_t index = 0; index < count; ++index)
            {
                const RECT cell{ x, top, x + column_width, top + row_height };
                const HBRUSH brush = CreateSolidBrush(index % 2 == 1 ? kCodeBackground : RGB(255, 255, 255));
                FillRect(m_dc, &cell, brush);
                DeleteObject(brush);

                const HPEN pen = CreatePen(PS_SOLID, 1, kBorderColor);
                const HGDIOBJ old_pen = SelectObject(m_dc, pen);
                const HGDIOBJ old_brush = SelectObject(m_dc, GetStockObject(NULL_BRUSH));
                Rectangle(m_dc, cell.left, cell.top, cell.right, cell.bottom);
                SelectObject(m_dc, old_brush);
                SelectObject(m_dc, old_pen);
                DeleteObject(pen);

                if (index < row.size())
                {
                    // The text of the cell stays inside of it.
                    const int saved_y = m_y;
                    const int saved_right = m_right;
                    m_y = top + cell_pad_y;
                    m_right = x + column_width - cell_pad_x;
                    DrawRuns(row[index].runs,
                             x + cell_pad_x,
                             13,
                             row[index].header ? FW_BOLD : FW_NORMAL,
                             kTextColor,
                             kBodyLineHeight);
                    m_y = saved_y;
                    m_right = saved_right;
                }

                x += column_width;
            }

            m_y = top + row_height;
        }

        m_y += Scale(14);
    }

    void Painter::DrawBlock(const Node& node, int indent)
    {
        if (node.is_text)
        {
            return;
        }

        const std::wstring& name = node.name;
        if (name == L"h1")
        {
            DrawParagraph(node.children, indent, 26, FW_BOLD, kHeadingColor, true, kHeadingLineHeight);
        }
        else if (name == L"h2")
        {
            DrawParagraph(node.children, indent, 20, FW_BOLD, kHeadingColor, true, kHeadingLineHeight);
        }
        else if (name == L"h3")
        {
            DrawParagraph(node.children, indent, 17, FW_BOLD, kHeadingColor, false, kHeadingLineHeight);
        }
        else if (name == L"h4")
        {
            DrawParagraph(node.children, indent, 15, FW_BOLD, kHeadingColor, false, kHeadingLineHeight);
        }
        else if (name == L"h5" || name == L"h6")
        {
            DrawParagraph(node.children, indent, 14, FW_BOLD, kMutedColor, false, kHeadingLineHeight);
        }
        else if (name == L"p" || name == L"dd" || name == L"dt")
        {
            DrawParagraph(node.children, indent, 14, FW_NORMAL, kTextColor, false, kBodyLineHeight);
        }
        else if (name == L"div" || name == L"section" || name == L"article" || name == L"header" ||
                 name == L"footer" || name == L"main" || name == L"nav" || name == L"aside" ||
                 name == L"figcaption" || name == L"body" || name == L"html")
        {
            // These hold other blocks, so the blocks inside of them are drawn.
            DrawBlocks(node.children, indent);
        }
        else if (name == L"ul")
        {
            DrawList(node, indent, false);
        }
        else if (name == L"ol")
        {
            DrawList(node, indent, true);
        }
        else if (name == L"pre")
        {
            DrawCode(node.children, indent);
        }
        else if (name == L"blockquote")
        {
            DrawQuote(node, indent);
        }
        else if (name == L"hr")
        {
            DrawRule(indent);
        }
        else if (name == L"table")
        {
            DrawTable(node, indent);
        }
        else if (name == L"img")
        {
            DrawPicture(node, indent);
        }
        else if (name == L"br")
        {
            m_y += Scale(10);
        }
        else
        {
            // Everything else is a container of blocks.
            DrawBlocks(node.children, indent);
        }
    }

    void Painter::DrawBlocks(const std::vector<Node>& nodes, int indent)
    {
        for (const Node& node : nodes)
        {
            if (node.is_text)
            {
                std::wstring text = node.text;
                if (text.find_first_not_of(L" \t\r\n") != std::wstring::npos)
                {
                    DrawParagraph({ node }, indent, 14, FW_NORMAL, kTextColor, false, kBodyLineHeight);
                }

                continue;
            }

            DrawBlock(node, indent);
        }
    }

    void Painter::Render(const std::vector<Node>& nodes)
    {
        DrawBlocks(nodes, 0);
    }
}

namespace html
{
    int Render(HDC dc, const RECT& area, const std::wstring& page, UINT dpi, int offset,
               const std::filesystem::path& base_directory)
    {
        FillRect(dc, &area, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));

        Parser parser(page);
        const std::vector<Node> nodes = parser.Parse();

        // Only the part of the page that is shown is drawn. The DC belongs to the
        // preview host and is reused, so the clipping has to be undone afterwards.
        const int saved = SaveDC(dc);
        IntersectClipRect(dc, area.left, area.top, area.right, area.bottom);

        Painter painter(dc, area, dpi, offset, base_directory);
        painter.Render(nodes);
        const int height = painter.Height();
        RestoreDC(dc, saved);
        return height;
    }

    void ReleaseImages()
    {
        Images().Clear();
    }
}
