#include "pch.h"
#include "MarkdownToHtml.h"

#include <algorithm>
#include <cctype>
#include <cwctype>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace
{
    constexpr wchar_t kPageStart[] =
        L"<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
        L"<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"
        L"<title>";
    constexpr wchar_t kStyleBodyStart[] =
        L"<style>body{font-family:";
    constexpr wchar_t kStyleBodyRest[] =
        L";font-size:";
    constexpr wchar_t kStyleBodyEnd[] =
        L"px;line-height:1.65;color:#24292f;margin:0;padding:28px 34px;background:#fff;"
        L"word-wrap:break-word;}"
        L"h1,h2,h3,h4,h5,h6{font-weight:600;line-height:1.25;margin:24px 0 16px;}"
        L"h1{font-size:2em;border-bottom:1px solid #d0d7de;padding-bottom:8px;}"
        L"h2{font-size:1.5em;border-bottom:1px solid #d0d7de;padding-bottom:6px;}"
        L"h3{font-size:1.25em;}h4{font-size:1em;}"
        L"p{margin:0 0 16px;}a{color:#0969da;text-decoration:none;}a:hover{text-decoration:underline;}"
        L"code{background:#eff1f3;padding:.2em .4em;border-radius:6px;font-size:85%;"
        L"font-family:'Cascadia Code',Consolas,monospace;}"
        L"pre{background:#f6f8fa;padding:16px;border-radius:6px;overflow:auto;}"
        L"pre code{background:none;padding:0;font-size:85%;}"
        L"blockquote{margin:0 0 16px;padding:0 1em;color:#59636e;border-left:.25em solid #d0d7de;}"
        L"ul,ol{margin:0 0 16px;padding-left:2em;}li{margin:4px 0;}"
        L"table{border-collapse:collapse;margin:0 0 16px;display:block;overflow:auto;max-width:100%;}"
        L"th,td{border:1px solid #d0d7de;padding:6px 13px;}"
        L"tr:nth-child(2n){background:#f6f8fa;}"
        L"img{max-width:100%;}"
        L"hr{border:none;border-top:1px solid #d0d7de;margin:24px 0;}"
        L"</style></head><body>";

    constexpr bool IsSpace(wchar_t c)
    {
        return c == L' ' || c == L'\t';
    }

    std::wstring Trim(const std::wstring& text)
    {
        size_t first = 0;
        while (first < text.size() && IsSpace(text[first]))
        {
            ++first;
        }

        size_t last = text.size();
        while (last > first && IsSpace(text[last - 1]))
        {
            --last;
        }

        return text.substr(first, last - first);
    }

    std::wstring Escape(const std::wstring& text)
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

    // The text of a link has to be marked up as well.
    std::wstring Inline(const std::wstring& text, int depth = 0);

    std::wstring InlineCode(const std::wstring& text)
    {
        return L"<code>" + Escape(text) + L"</code>";
    }

    std::wstring Inline(const std::wstring& text, int depth)
    {
        // A malformed document can nest markers without end. Stop recursing after a
        // reasonable depth and emit the rest as plain, escaped text.
        if (depth > 64)
        {
            return Escape(text);
        }

        std::wstring result;
        size_t index = 0;
        size_t plain = 0; // start of the plain run that has not been escaped yet

        // Plain text is escaped as a whole, so '<', '>' and '&' keep their literal
        // meaning. Markup pieces are escaped by themselves (code spans, link/image
        // attributes) and must not go through here again.
        const auto flush_plain = [&]() {
            if (plain < index)
            {
                result += Escape(text.substr(plain, index - plain));
                plain = index;
            }
        };

        while (index < text.size())
        {
            const wchar_t c = text[index];

            // A piece of code.
            if (c == L'`')
            {
                const size_t end = text.find(L'`', index + 1);
                if (end != std::wstring::npos)
                {
                    flush_plain();
                    result += InlineCode(text.substr(index + 1, end - index - 1));
                    index = end + 1;
                    plain = index;
                    continue;
                }
            }

            // A picture.
            if (c == L'!' && index + 1 < text.size() && text[index + 1] == L'[')
            {
                const size_t label_end = text.find(L']', index + 2);
                if (label_end != std::wstring::npos && label_end + 1 < text.size() &&
                    text[label_end + 1] == L'(')
                {
                    const size_t url_end = text.find(L')', label_end + 2);
                    if (url_end != std::wstring::npos)
                    {
                        flush_plain();
                        result += L"<img src=\"" + Escape(text.substr(label_end + 2, url_end - label_end - 2)) +
                                  L"\" alt=\"" + Escape(text.substr(index + 2, label_end - index - 2)) + L"\">";
                        index = url_end + 1;
                        plain = index;
                        continue;
                    }
                }
            }

            // A link.
            if (c == L'[')
            {
                const size_t label_end = text.find(L']', index + 1);
                if (label_end != std::wstring::npos && label_end + 1 < text.size() &&
                    text[label_end + 1] == L'(')
                {
                    const size_t url_end = text.find(L')', label_end + 2);
                    if (url_end != std::wstring::npos)
                    {
                        flush_plain();
                        result += L"<a href=\"" + Escape(text.substr(label_end + 2, url_end - label_end - 2)) + L"\">" +
                                  Inline(text.substr(index + 1, label_end - index - 1), depth + 1) + L"</a>";
                        index = url_end + 1;
                        plain = index;
                        continue;
                    }
                }
            }

            // The emphasis.
            if (c == L'*' || c == L'~')
            {
                const size_t rest = text.size() - index;
                if (c == L'~' && rest > 3 && text.compare(index, 2, L"~~") == 0)
                {
                    const size_t end = text.find(L"~~", index + 2);
                    if (end != std::wstring::npos)
                    {
                        flush_plain();
                        result += L"<del>" + Inline(text.substr(index + 2, end - index - 2), depth + 1) + L"</del>";
                        index = end + 2;
                        plain = index;
                        continue;
                    }
                }
                else if (c == L'*')
                {
                    const bool strong = rest > 3 && text.compare(index, 2, L"**") == 0;
                    const std::wstring marker = strong ? L"**" : L"*";
                    const size_t end = text.find(marker, index + static_cast<size_t>(marker.size()));
                    if (end != std::wstring::npos && end > index + static_cast<size_t>(marker.size()))
                    {
                        const std::wstring inner = text.substr(index + static_cast<size_t>(marker.size()),
                                                               end - index - static_cast<size_t>(marker.size()));
                        flush_plain();
                        result += strong ? L"<strong>" + Inline(inner, depth + 1) + L"</strong>"
                                         : L"<em>" + Inline(inner, depth + 1) + L"</em>";
                        index = end + static_cast<size_t>(marker.size());
                        plain = index;
                        continue;
                    }
                }
            }

            // A line that ends in two spaces makes a break.
            if (c == L'\\' && index + 1 < text.size() && text[index + 1] == L'\n')
            {
                flush_plain();
                result += L"<br>\n";
                index += 2;
                plain = index;
                continue;
            }

            ++index;
        }

        flush_plain();
        return result;
    }

    bool IsRule(const std::wstring& line)
    {
        const std::wstring trimmed = Trim(line);
        if (trimmed.size() < 3)
        {
            return false;
        }

        const wchar_t c = trimmed[0];
        if (c != L'-' && c != L'*' && c != L'_')
        {
            return false;
        }

        for (size_t i = 0; i < trimmed.size(); ++i)
        {
            if (trimmed[i] != c && !IsSpace(trimmed[i]))
            {
                return false;
            }
        }

        return true;
    }

    bool IsTableRow(const std::wstring& line)
    {
        return line.find(L'|') != std::wstring::npos && Trim(line).size() > 2;
    }

    bool IsTableSeparator(const std::wstring& line)
    {
        const std::wstring trimmed = Trim(line);
        if (trimmed.find(L'|') == std::wstring::npos)
        {
            return false;
        }

        for (size_t i = 0; i < trimmed.size(); ++i)
        {
            const wchar_t c = trimmed[i];
            if (c != L'|' && c != L'-' && c != L':' && !IsSpace(c))
            {
                return false;
            }
        }

        return trimmed.find(L'-') != std::wstring::npos;
    }

    std::vector<std::wstring> SplitRow(const std::wstring& line)
    {
        std::wstring trimmed = Trim(line);
        if (!trimmed.empty() && trimmed.front() == L'|')
        {
            trimmed = trimmed.substr(1);
        }

        if (!trimmed.empty() && trimmed.back() == L'|')
        {
            trimmed.pop_back();
        }

        std::vector<std::wstring> cells;
        std::wstring cell;
        for (const wchar_t c : trimmed)
        {
            if (c == L'|')
            {
                cells.push_back(Trim(cell));
                cell.clear();
                continue;
            }

            cell += c;
        }

        cells.push_back(Trim(cell));
        return cells;
    }

    std::wstring NumberedList(const std::vector<std::wstring>& items, bool ordered)
    {
        std::wstring result = ordered ? L"<ol>\n" : L"<ul>\n";
        for (const auto& item : items)
        {
            // A task list item starts with a box that is either empty or ticked.
            std::wstring body = item;
            std::wstring checkbox;
            if (item.size() >= 3 && item[0] == L'[' && item[2] == L']' &&
                (item[1] == L' ' || item[1] == L'x' || item[1] == L'X'))
            {
                const bool ticked = item[1] != L' ';
                checkbox = ticked ? L"<input type=\"checkbox\" disabled checked>"
                                  : L"<input type=\"checkbox\" disabled>";
                body = Trim(item.substr(3));
            }

            result += L"<li>" + checkbox + Inline(body) + L"</li>\n";
        }

        result += ordered ? L"</ol>\n" : L"</ul>\n";
        return result;
    }
}

namespace
{
    // Parses one list item. Returns the item text, or an empty optional when the
    // line is not a valid item. Both the block entry test and the inner loop use
    // this, so a line that fails the test can never leave the loop stuck on the
    // same index (which used to spin forever on inputs like "*italic*" or "-5").
    std::optional<std::wstring> ListItemText(const std::wstring& line, bool ordered)
    {
        const std::wstring item_line = Trim(line);
        if (item_line.empty())
        {
            return std::nullopt;
        }

        size_t marker = 0;
        if (ordered)
        {
            while (marker < item_line.size() && std::iswdigit(item_line[marker]) != 0)
            {
                ++marker;
            }

            if (marker == 0 || marker + 1 >= item_line.size() || item_line[marker] != L'.')
            {
                return std::nullopt;
            }

            ++marker;
        }
        else
        {
            if (item_line.front() != L'-' && item_line.front() != L'*' && item_line.front() != L'+')
            {
                return std::nullopt;
            }

            marker = 1;
        }

        if (marker < item_line.size() && !IsSpace(item_line[marker]))
        {
            return std::nullopt;
        }

        return Trim(item_line.substr(marker));
    }

    // Turns heading text into a fragment identifier that can be reached with
    // [text](#id). Keeps underscores and non-ASCII letters (Chinese headings),
    // folds ASCII case, and collapses separators into a single hyphen. Used ids
    // are tracked so repeated headings get a numeric suffix instead of sharing
    // one anchor.
    std::wstring HeadingId(const std::wstring& heading)
    {
        std::wstring result;
        result.reserve(heading.size());
        for (const wchar_t c : heading)
        {
            if (std::iswalnum(c) != 0 || c == L'_' || c == L'-' || c >= 0x80)
            {
                result += std::towlower(c);
            }
            else if (!result.empty() && result.back() != L'-')
            {
                result += L'-';
            }
        }

        while (!result.empty() && result.back() == L'-')
        {
            result.pop_back();
        }
        return result;
    }

    // Returns a unique id for a heading. The caller owns the set so nested
    // block quotes share the same namespace as the outer document.
    std::wstring UniqueHeadingId(const std::wstring& heading,
                                 std::unordered_set<std::wstring>& used)
    {
        const std::wstring base = HeadingId(heading);
        if (base.empty())
        {
            return L"";
        }

        std::wstring id = base;
        for (int suffix = 2; used.find(id) != used.end(); ++suffix)
        {
            id = base + L"-" + std::to_wstring(suffix);
        }
        used.insert(id);
        return id;
    }

    // Renders the body markup of a document. Block quotes recurse into this
    // function directly; they must not go through ToHtml, because that would add
    // a complete <html><head><style> page on every nesting level. Deeply nested
    // quotes then grow the output (and the memory used) without bound.
    std::wstring RenderBlocks(const std::wstring& text, int depth = 0,
                              std::unordered_set<std::wstring>* used_ids = nullptr)
    {
        std::wstring result;

        // A quote deeper than this is shown verbatim instead of recursing again.
        // Without a limit a long run of '>' characters overflows the stack.
        if (depth > 32)
        {
            return L"<pre>" + Escape(text) + L"</pre>\n";
        }

        std::vector<std::wstring> lines;
        {
            std::wstring current;
            std::wistringstream stream(text);
            while (std::getline(stream, current))
            {
                if (!current.empty() && current.back() == L'\r')
                {
                    current.pop_back();
                }

                lines.push_back(current);
            }
        }

        size_t index = 0;
        std::wstring paragraph;

        auto flush_paragraph = [&]() {
            if (!paragraph.empty())
            {
                result += L"<p>" + Inline(paragraph) + L"</p>\n";
                paragraph.clear();
            }
        };

        while (index < lines.size())
        {
            // Every branch must consume its input. Guard against any future
            // branch that forgets to advance, which would spin the UI thread
            // and append markup forever.
            const size_t index_before = index;
            const std::wstring& line = lines[index];
            const std::wstring trimmed = Trim(line);

            // An empty line ends the paragraph.
            if (trimmed.empty())
            {
                flush_paragraph();
                ++index;
                continue;
            }

            // A rule.
            if (IsRule(line))
            {
                flush_paragraph();
                result += L"<hr>\n";
                ++index;
                continue;
            }

            // A heading.
            if (trimmed.front() == L'#')
            {
                flush_paragraph();
                size_t level = 0;
                while (level < trimmed.size() && trimmed[level] == L'#')
                {
                    ++level;
                }

                if (level <= 6 && level < trimmed.size() && IsSpace(trimmed[level]))
                {
                    const std::wstring heading = Trim(trimmed.substr(level));
                    std::wstring id;
                    if (used_ids)
                    {
                        id = UniqueHeadingId(heading, *used_ids);
                    }
                    const std::wstring tag = L"h" + std::to_wstring(level);
                    result += L"<" + tag + (id.empty() ? L"" : L" id=\"" + id + L"\"") + L">" +
                              Inline(heading) + L"</" + tag + L">\n";
                    ++index;
                    continue;
                }
            }

            // A block of code.
            if (trimmed.size() >= 3 && (trimmed.compare(0, 3, L"```") == 0 || trimmed.compare(0, 3, L"~~~") == 0))
            {
                flush_paragraph();
                const std::wstring fence = trimmed.substr(0, 3);
                ++index;
                result += L"<pre><code>";
                while (index < lines.size())
                {
                    const std::wstring code_line = Trim(lines[index]);
                    if (code_line.size() >= 3 && code_line.compare(0, 3, fence) == 0)
                    {
                        ++index;
                        break;
                    }

                    result += Escape(lines[index]) + L"\n";
                    ++index;
                }

                result += L"</code></pre>\n";
                continue;
            }

            // A quote.
            if (trimmed.front() == L'>')
            {
                flush_paragraph();
                std::wstring quote;
                while (index < lines.size() && !Trim(lines[index]).empty() &&
                       Trim(lines[index]).front() == L'>')
                {
                    std::wstring content = Trim(lines[index]);
                    content = content.substr(1);
                    if (!content.empty() && IsSpace(content.front()))
                    {
                        content = content.substr(1);
                    }

                    quote += content + L"\n";
                    ++index;
                }

                result += L"<blockquote>" + RenderBlocks(quote, depth + 1, used_ids) + L"</blockquote>\n";
                continue;
            }

            // A table.
            if (IsTableRow(line) && index + 1 < lines.size() && IsTableSeparator(lines[index + 1]))
            {
                flush_paragraph();
                const auto headers = SplitRow(line);
                index += 2;

                result += L"<table>\n<thead>\n<tr>";
                for (const auto& cell : headers)
                {
                    result += L"<th>" + Inline(cell) + L"</th>";
                }

                result += L"</tr>\n</thead>\n<tbody>\n";
                while (index < lines.size() && IsTableRow(lines[index]))
                {
                    const auto cells = SplitRow(lines[index]);
                    result += L"<tr>";
                    for (size_t cell = 0; cell < headers.size(); ++cell)
                    {
                        const std::wstring content = cell < cells.size() ? cells[cell] : L"";
                        result += L"<td>" + Inline(content) + L"</td>";
                    }

                    result += L"</tr>\n";
                    ++index;
                }

                result += L"</tbody>\n</table>\n";
                continue;
            }

            // A list. The entry test uses the same parser as the loop below, so a
            // false start such as "*italic*" falls through to the paragraph branch
            // instead of entering a loop that would never advance the index.
            const bool ordered = std::iswdigit(trimmed.front()) != 0;
            if (const auto first_item = ListItemText(line, ordered))
            {
                flush_paragraph();
                std::vector<std::wstring> items;

                while (index < lines.size())
                {
                    const auto item_text = ListItemText(lines[index], ordered);
                    if (!item_text)
                    {
                        break;
                    }

                    items.push_back(*item_text);
                    ++index;
                }

                result += NumberedList(items, ordered);
                continue;
            }

            // Everything else belongs to the paragraph.
            if (!paragraph.empty())
            {
                paragraph += L"\n";
            }

            paragraph += trimmed;
            ++index;

            if (index == index_before)
            {
                ++index;
            }
        }

        flush_paragraph();
        return result;
    }
}

namespace markdown
{
    // Returns a safe CSS font-family value. An empty family keeps the default
    // stack, which includes a CJK face so Chinese text is not rendered as a
    // bitmap fallback.
    std::wstring CssFontFamily(const std::wstring& family)
    {
        if (family.empty())
        {
            return L"'Segoe UI','Microsoft YaHei UI',sans-serif";
        }

        std::wstring escaped;
        escaped.reserve(family.size() + 2);
        escaped.push_back(L'\'');
        for (const wchar_t c : family)
        {
            if (c == L'\'' || c == L'\\')
            {
                escaped.push_back(L'\\');
            }
            escaped.push_back(c);
        }
        escaped.push_back(L'\'');
        // Keep a sans-serif fallback after the user's choice.
        escaped += L",'Microsoft YaHei UI',sans-serif";
        return escaped;
    }

    std::wstring ToHtml(const std::wstring& text,
                        const std::wstring& title,
                        const std::wstring& font_family,
                        int font_size)
    {
        std::wstring result = kPageStart;
        result += Escape(title);
        result += L"</title>";
        result += kStyleBodyStart;
        result += CssFontFamily(font_family);
        result += kStyleBodyRest;
        result += std::to_wstring(std::clamp(font_size, 8, 72));
        result += kStyleBodyEnd;
        result += L"<h1>" + Escape(title) + L"</h1>\n";
        std::unordered_set<std::wstring> used_ids;
        result += RenderBlocks(text, 0, &used_ids);
        result += L"</body></html>";
        return result;
    }

    std::wstring ToPlainTextHtml(const std::wstring& text,
                                 const std::wstring& title,
                                 const std::wstring& font_family,
                                 int font_size,
                                 const std::wstring& language_class)
    {
        std::wstring result = kPageStart;
        result += Escape(title);
        result += L"</title><style>html,body{margin:0;padding:0;background:#fff;}";
        // Give pre/code the same family as the body: browsers default <pre>
        // to monospace, which ignored the user's chosen font (showing SimSun).
        result += L"body,pre,code{font-family:";
        result += CssFontFamily(font_family);
        result += L";font-size:";
        result += std::to_wstring(std::clamp(font_size, 8, 72));
        // pre-wrap keeps the file's own line breaks and spaces; the two wrap
        // properties also break very long runs (URLs, CJK without spaces) so
        // nothing is clipped at the window edge. overflow-x:hidden suppresses
        // the horizontal scrollbar that <pre> would otherwise show.
        result += L"px;line-height:1.55;color:#202020;";
        result += L"white-space:pre-wrap;word-break:break-all;overflow-wrap:anywhere;";
        result += L"overflow-x:hidden;-webkit-text-size-adjust:100%;}";
        result += L"pre{margin:0;padding:16px 20px;}";
        // highlight.js theme (a light GitHub-like palette)
        result += L".hljs-comment,.hljs-quote{color:#6a737d;font-style:italic;}"
                  L".hljs-string,.hljs-regexp,.hljs-addition{color:#032f62;}"
                  L".hljs-keyword,.hljs-selector-tag,.hljs-literal{color:#d73a49;font-weight:600;}"
                  L".hljs-number,.hljs-symbol,.hljs-bullet{color:#005cc5;}"
                  L".hljs-title,.hljs-section,.hljs-name{color:#6f42c1;}"
                  L".hljs-built_in,.hljs-type{color:#e36209;}"
                  L".hljs-attr,.hljs-attribute,.hljs-variable{color:#005cc5;}"
                  L".hljs-meta{color:#6f42c1;}"
                  L"</style></head><body><pre";
        if (!language_class.empty())
        {
            result += L" class=\"language-" + Escape(language_class) + L"\"";
        }
        result += L">";
        result += Escape(text);
        result += L"</pre></body></html>";
        return result;
    }

    std::wstring LanguageClassForExtension(const std::wstring& extension)
    {
        static const std::unordered_set<std::wstring> no_language = {
            L".txt", L".log", L".out", L".err", L".csv", L".tsv", L".env",
            L".lock", L".gitignore", L".gitattributes", L".npmignore", L".editorconfig"
        };
        if (no_language.count(extension)) return {};

        static const std::unordered_map<std::wstring, std::wstring> languages = {
            { L".c", L"c" }, { L".cpp", L"cpp" }, { L".cc", L"cpp" },
            { L".cxx", L"cpp" }, { L".h", L"cpp" }, { L".hh", L"cpp" },
            { L".hpp", L"cpp" }, { L".hxx", L"cpp" }, { L".ipp", L"cpp" },
            { L".cs", L"csharp" }, { L".java", L"java" },
            { L".kt", L"kotlin" }, { L".kts", L"kotlin" },
            { L".scala", L"scala" }, { L".groovy", L"groovy" },
            { L".js", L"javascript" }, { L".jsx", L"javascript" },
            { L".mjs", L"javascript" }, { L".cjs", L"javascript" },
            { L".ts", L"typescript" }, { L".tsx", L"typescript" },
            { L".mts", L"typescript" }, { L".go", L"go" },
            { L".rs", L"rust" }, { L".swift", L"swift" }, { L".dart", L"dart" },
            { L".php", L"php" }, { L".vue", L"xml" }, { L".svelte", L"xml" },
            { L".py", L"python" }, { L".pyw", L"python" },
            { L".rb", L"ruby" }, { L".sh", L"bash" }, { L".bash", L"bash" },
            { L".zsh", L"bash" }, { L".fish", L"bash" }, { L".ps1", L"powershell" },
            { L".lua", L"lua" }, { L".pl", L"perl" }, { L".pm", L"perl" },
            { L".r", L"r" }, { L".sql", L"sql" }, { L".cmake", L"cmake" },
            { L".gradle", L"gradle" }, { L".json", L"json" },
            { L".jsonc", L"json" }, { L".jsonl", L"json" },
            { L".ndjson", L"json" }, { L".xml", L"xml" },
            { L".xsd", L"xml" }, { L".svg", L"xml" },
            { L".manifest", L"xml" }, { L".vcxproj", L"xml" },
            { L".csproj", L"xml" }, { L".fsproj", L"xml" },
            { L".props", L"xml" }, { L".targets", L"xml" },
            { L".xsl", L"xml" }, { L".plist", L"xml" },
            { L".html", L"xml" }, { L".htm", L"xml" },
            { L".css", L"css" }, { L".scss", L"scss" }, { L".less", L"less" },
            { L".yaml", L"yaml" }, { L".yml", L"yaml" }, { L".toml", L"toml" },
            { L".ini", L"ini" }, { L".cfg", L"ini" }, { L".conf", L"ini" },
            { L".diff", L"diff" }, { L".patch", L"diff" }
        };
        const auto it = languages.find(extension);
        return it == languages.end() ? std::wstring{} : it->second;
    }
}
