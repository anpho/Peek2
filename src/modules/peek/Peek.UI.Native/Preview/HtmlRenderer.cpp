#include "pch.h"
#include "HtmlRenderer.h"

#include <wincodec.h>

#include <algorithm>
#include <cctype>
#include <cwchar>
#include <cwctype>
#include <map>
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

    // The nodes of the page.
    struct Node
    {
        bool is_text = false;
        std::wstring name;  // the name of the element in small letters
        std::wstring text;  // the text of a text node
        std::wstring source; // the address of a picture
        std::wstring link;  // the address of a link
        std::vector<Node> children;
    };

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

            Node* parent = Current();
            parent->children.push_back(element);
            if (!empty && name != L"br" && name != L"hr" && name != L"img")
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
        Painter(HDC dc, const RECT& area, UINT dpi, int offset) :
            m_dc(dc),
            m_area(area),
            m_dpi(dpi == 0 ? 96 : dpi),
            m_offset(offset)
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

        HFONT Font(int height, int weight, bool fixed) const;

        void DrawBlocks(const std::vector<Node>& nodes, int indent);
        void DrawBlock(const Node& node, int indent);
        void DrawParagraph(const std::vector<Node>& children, int indent, int height, int weight, COLORREF color, bool rule);
        void DrawList(const Node& node, int indent, bool ordered);
        void DrawTable(const Node& node, int indent);
        void DrawCode(const std::vector<Node>& children, int indent);
        void DrawQuote(const Node& node, int indent);
        void DrawRule(int indent);
        void DrawPicture(const Node& node, int indent);
        void DrawRuns(const std::vector<Run>& runs, int left, int height, int weight, COLORREF color);
        void DrawTextLine(const std::wstring& text, int x, int y, int height, int weight, COLORREF color, bool fixed, bool underline);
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
                                bool underline)
    {
        if (text.empty())
        {
            return;
        }

        const HFONT font = Font(height, weight, fixed);
        const HGDIOBJ old_font = SelectObject(m_dc, font);
        const COLORREF old_color = SetTextColor(m_dc, color);

        RECT line{ x, y, m_right, y + Scale(height) + 4 };
        DrawTextW(m_dc, text.c_str(), -1, &line, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);

        if (underline)
        {
            RECT line_underline{ x, y + Scale(height), m_right, y + Scale(height) + 1 };
            FillRect(m_dc, &line_underline, static_cast<HBRUSH>(GetStockObject(GRAY_BRUSH)));
        }

        SetTextColor(m_dc, old_color);
        SelectObject(m_dc, old_font);
    }

    void Painter::DrawRuns(const std::vector<Run>& runs,
                            int left,
                            int height,
                            int weight,
                            COLORREF color)
    {
        // The words of the text are measured one by one, so that the lines can be
        // broken where it is needed.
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
            for (const wchar_t c : run.text)
            {
                if (c == L' ' || c == L'\t' || c == L'\n' || c == L'\r')
                {
                    if (!word.empty())
                    {
                        words.push_back({ word, run.code, run.link });
                        word.clear();
                    }

                    words.push_back({ L" ", run.code, run.link });
                    continue;
                }

                word += c;
            }

            if (!word.empty())
            {
                words.push_back({ word, run.code, run.link });
            }
        }

        int x = left;
        const int line_height = Scale(height) + Scale(6);
        int line_top = m_y;

        for (const Word& word : words)
        {
            const int weight_here = word.code ? FW_NORMAL : weight;
            const HFONT font = Font(word.code ? height - 1 : height, weight_here, word.code);
            const HGDIOBJ old_font = SelectObject(m_dc, font);
            RECT measure{ 0, 0, 0, 0 };
            DrawTextW(m_dc, word.text.c_str(), -1, &measure, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
            const int width = measure.right - measure.left;
            SelectObject(m_dc, old_font);

            if (x + width > m_right && x > left && word.text != L" ")
            {
                x = left;
                line_top += line_height;
            }

            const COLORREF word_color = word.link ? kLinkColor : color;
            DrawTextLine(word.text,
                         x,
                         line_top,
                         word.code ? height - 1 : height,
                         weight_here,
                         word_color,
                         word.code,
                         word.link);
            x += width;
        }

        m_y = line_top + line_height;
    }

    void Painter::DrawParagraph(const std::vector<Node>& children,
                                int indent,
                                int height,
                                int weight,
                                COLORREF color,
                                bool rule)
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

        DrawRuns(runs, m_left + indent, height, weight, color);

        if (rule)
        {
            RECT line{ m_left, m_y + Scale(2), m_right, m_y + Scale(3) };
            FillRect(m_dc, &line, static_cast<HBRUSH>(GetStockObject(GRAY_BRUSH)));
            m_y += Scale(12);
        }
        else
        {
            m_y += Scale(10);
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

            const HFONT font = Font(14, FW_NORMAL, false);
            const HGDIOBJ old_font = SelectObject(m_dc, font);
            RECT measure{ 0, 0, 0, 0 };
            DrawTextW(m_dc, marker.c_str(), -1, &measure, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
            const int marker_width = measure.right - measure.left;
            SelectObject(m_dc, old_font);

            DrawTextLine(marker, m_left + indent, m_y, 14, FW_NORMAL, kMutedColor, false, false);

            std::vector<Run> runs;
            for (const Node& item : child.children)
            {
                CollectRuns(item, runs, false, false, false, false);
            }

            DrawRuns(runs, m_left + indent + marker_width + Scale(10), 14, FW_NORMAL, kTextColor);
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
        const int height = Scale(13) + Scale(6);
        const int lines = static_cast<int>(std::count(code.begin(), code.end(), L'\n')) + 1;
        const int bottom = top + lines * height + Scale(10);

        RECT background{ m_left + indent, top, m_right, bottom };
        FillRect(m_dc, &background, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));

        const HBRUSH brush = CreateSolidBrush(kCodeBackground);
        FillRect(m_dc, &background, brush);
        DeleteObject(brush);

        int y = top + Scale(6);
        for (const auto& line : Split(code, L'\n'))
        {
            DrawTextLine(line, m_left + indent + Scale(10), y, 13, FW_NORMAL, kCodeColor, true, false);
            y += height;
        }

        m_y = bottom + Scale(10);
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

        DrawRuns(runs, m_left + indent + Scale(14), 14, FW_NORMAL, kMutedColor);

        RECT bar{ left, top, left + Scale(3), m_y - Scale(6) };
        const HBRUSH brush = CreateSolidBrush(kBorderColor);
        FillRect(m_dc, &bar, brush);
        DeleteObject(brush);

        m_y += Scale(6);
    }

    void Painter::DrawRule(int indent)
    {
        RECT line{ m_left + indent, m_y + Scale(6), m_right, m_y + Scale(7) };
        FillRect(m_dc, &line, static_cast<HBRUSH>(GetStockObject(GRAY_BRUSH)));
        m_y += Scale(18);
    }

    void Painter::DrawPicture(const Node& node, int indent)
    {
        (void)indent;

        if (node.source.empty())
        {
            return;
        }

        m_y += Scale(6);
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

        for (const auto& row : rows)
        {
            const int top = m_y;
            int x = left;

            for (size_t index = 0; index < count; ++index)
            {
                const RECT cell{ x, top, x + column_width, top + Scale(26) };
                const HBRUSH brush = CreateSolidBrush(index % 2 == 1 ? kCodeBackground : RGB(255, 255, 255));
                FillRect(m_dc, &cell, brush);
                DeleteObject(brush);

                RECT border = cell;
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
                    m_right = x + column_width - Scale(6);
                    DrawRuns(row[index].runs, x + Scale(6), 13, row[index].header ? FW_BOLD : FW_NORMAL, kTextColor);
                    m_y = saved_y;
                    m_right = saved_right;
                }

                x += column_width;
            }

            m_y = top + Scale(26);
        }

        m_y += Scale(12);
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
            DrawParagraph(node.children, indent, 26, FW_BOLD, kHeadingColor, true);
        }
        else if (name == L"h2")
        {
            DrawParagraph(node.children, indent, 20, FW_BOLD, kHeadingColor, true);
        }
        else if (name == L"h3")
        {
            DrawParagraph(node.children, indent, 17, FW_BOLD, kHeadingColor, false);
        }
        else if (name == L"h4")
        {
            DrawParagraph(node.children, indent, 15, FW_BOLD, kHeadingColor, false);
        }
        else if (name == L"h5" || name == L"h6")
        {
            DrawParagraph(node.children, indent, 14, FW_BOLD, kMutedColor, false);
        }
        else if (name == L"p" || name == L"dd" || name == L"dt")
        {
            DrawParagraph(node.children, indent, 14, FW_NORMAL, kTextColor, false);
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
                    DrawParagraph({ node }, indent, 14, FW_NORMAL, kTextColor, false);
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
    int Render(HDC dc, const RECT& area, const std::wstring& page, UINT dpi, int offset)
    {
        FillRect(dc, &area, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));

        Parser parser(page);
        const std::vector<Node> nodes = parser.Parse();

        // Only the part of the page that is shown is drawn. The DC belongs to the
        // preview host and is reused, so the clipping has to be undone afterwards.
        const int saved = SaveDC(dc);
        IntersectClipRect(dc, area.left, area.top, area.right, area.bottom);

        Painter painter(dc, area, dpi, offset);
        painter.Render(nodes);
        const int height = painter.Height();
        RestoreDC(dc, saved);
        return height;
    }
}
