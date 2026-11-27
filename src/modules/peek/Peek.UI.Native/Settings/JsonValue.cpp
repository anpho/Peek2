#include "pch.h"
#include "JsonValue.h"

#include <cwchar>

namespace
{
    constexpr int kIndentWidth = 2;

    class Parser
    {
    public:
        explicit Parser(std::wstring_view text) :
            m_current(text.data()),
            m_end(text.data() + text.size())
        {
        }

        void SkipWhitespace()
        {
            while (m_current < m_end)
            {
                const wchar_t character = *m_current;
                if (character == L' ' || character == L'\t' || character == L'\n' || character == L'\r' ||
                    character == L'\xFEFF')
                {
                    ++m_current;
                    continue;
                }

                break;
            }
        }

        bool AtEnd() const
        {
            return m_current == m_end;
        }

        bool ParseValue(JsonValue& value)
        {
            if (m_current >= m_end)
            {
                return false;
            }

            switch (*m_current)
            {
            case L'{':
                return ParseObject(value);
            case L'[':
                return ParseArray(value);
            case L'"':
            {
                value.type = JsonValue::Type::String;
                return ParseString(value.string);
            }
            case L't':
                return ParseLiteral(L"true", value, true);
            case L'f':
                return ParseLiteral(L"false", value, false);
            case L'n':
                return ParseLiteral(L"null", value);
            default:
                return ParseNumber(value);
            }
        }

    private:
        const wchar_t* m_current;
        const wchar_t* m_end;

        bool Consume(wchar_t expected)
        {
            if (m_current < m_end && *m_current == expected)
            {
                ++m_current;
                return true;
            }

            return false;
        }

        bool ParseLiteral(const wchar_t* literal, JsonValue& value)
        {
            const size_t length = wcslen(literal);
            if (static_cast<size_t>(m_end - m_current) < length || wcsncmp(m_current, literal, length) != 0)
            {
                return false;
            }

            m_current += length;
            value.type = JsonValue::Type::Null;
            return true;
        }

        bool ParseLiteral(const wchar_t* literal, JsonValue& value, bool boolean)
        {
            if (!ParseLiteral(literal, value))
            {
                return false;
            }

            value.type = JsonValue::Type::Boolean;
            value.boolean = boolean;
            return true;
        }

        bool ParseObject(JsonValue& value)
        {
            if (!Consume(L'{'))
            {
                return false;
            }

            value.type = JsonValue::Type::Object;
            SkipWhitespace();
            if (Consume(L'}'))
            {
                return true;
            }

            while (true)
            {
                std::wstring key;
                if (!ParseString(key))
                {
                    return false;
                }

                SkipWhitespace();
                if (!Consume(L':'))
                {
                    return false;
                }

                SkipWhitespace();
                JsonValue member;
                if (!ParseValue(member))
                {
                    return false;
                }

                value.object.emplace_back(std::move(key), std::move(member));

                SkipWhitespace();
                if (Consume(L','))
                {
                    SkipWhitespace();
                    continue;
                }

                return Consume(L'}');
            }
        }

        bool ParseArray(JsonValue& value)
        {
            if (!Consume(L'['))
            {
                return false;
            }

            value.type = JsonValue::Type::Array;
            SkipWhitespace();
            if (Consume(L']'))
            {
                return true;
            }

            while (true)
            {
                JsonValue element;
                if (!ParseValue(element))
                {
                    return false;
                }

                value.array.push_back(std::move(element));

                SkipWhitespace();
                if (Consume(L','))
                {
                    SkipWhitespace();
                    continue;
                }

                return Consume(L']');
            }
        }

        bool ParseString(std::wstring& text)
        {
            if (!Consume(L'"'))
            {
                return false;
            }

            while (m_current < m_end)
            {
                const wchar_t character = *m_current++;
                if (character == L'"')
                {
                    return true;
                }

                if (character != L'\\')
                {
                    text.push_back(character);
                    continue;
                }

                if (m_current >= m_end)
                {
                    return false;
                }

                const wchar_t escape = *m_current++;
                switch (escape)
                {
                case L'"':
                case L'\\':
                case L'/':
                    text.push_back(escape);
                    break;
                case L'b':
                    text.push_back(L'\b');
                    break;
                case L'f':
                    text.push_back(L'\f');
                    break;
                case L'n':
                    text.push_back(L'\n');
                    break;
                case L'r':
                    text.push_back(L'\r');
                    break;
                case L't':
                    text.push_back(L'\t');
                    break;
                case L'u':
                {
                    unsigned int code = 0;
                    if (!ReadHex4(code))
                    {
                        return false;
                    }

                    if (code >= 0xD800 && code <= 0xDBFF && m_current + 6 <= m_end && m_current[0] == L'\\' &&
                        m_current[1] == L'u')
                    {
                        unsigned int low = 0;
                        m_current += 2;
                        if (ReadHex4(low) && low >= 0xDC00 && low <= 0xDFFF)
                        {
                            code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                        }
                    }

                    if (code <= 0xFFFF)
                    {
                        text.push_back(static_cast<wchar_t>(code));
                    }
                    else
                    {
                        text.push_back(static_cast<wchar_t>(0xD800 + ((code - 0x10000) >> 10)));
                        text.push_back(static_cast<wchar_t>(0xDC00 + ((code - 0x10000) & 0x3FF)));
                    }

                    break;
                }
                default:
                    return false;
                }
            }

            return false;
        }

        bool ReadHex4(unsigned int& value)
        {
            value = 0;
            for (int index = 0; index < 4; ++index)
            {
                if (m_current >= m_end)
                {
                    return false;
                }

                const wchar_t character = *m_current++;
                unsigned int digit = 0;
                if (character >= L'0' && character <= L'9')
                {
                    digit = static_cast<unsigned int>(character - L'0');
                }
                else if (character >= L'a' && character <= L'f')
                {
                    digit = static_cast<unsigned int>(character - L'a') + 10;
                }
                else if (character >= L'A' && character <= L'F')
                {
                    digit = static_cast<unsigned int>(character - L'A') + 10;
                }
                else
                {
                    return false;
                }

                value = (value << 4) | digit;
            }

            return true;
        }

        bool ParseNumber(JsonValue& value)
        {
            const wchar_t* start = m_current;
            if (m_current < m_end && *m_current == L'-')
            {
                ++m_current;
            }

            bool has_digit = false;
            while (m_current < m_end && *m_current >= L'0' && *m_current <= L'9')
            {
                has_digit = true;
                ++m_current;
            }

            if (m_current < m_end && *m_current == L'.')
            {
                ++m_current;
                while (m_current < m_end && *m_current >= L'0' && *m_current <= L'9')
                {
                    has_digit = true;
                    ++m_current;
                }
            }

            if (has_digit && m_current < m_end && (*m_current == L'e' || *m_current == L'E'))
            {
                ++m_current;
                if (m_current < m_end && (*m_current == L'+' || *m_current == L'-'))
                {
                    ++m_current;
                }

                while (m_current < m_end && *m_current >= L'0' && *m_current <= L'9')
                {
                    ++m_current;
                }
            }

            if (!has_digit)
            {
                return false;
            }

            value.type = JsonValue::Type::Number;
            value.number.assign(start, m_current);
            return true;
        }
    };

    void AppendEscaped(std::wstring& output, const std::wstring& text)
    {
        output.push_back(L'"');
        for (const wchar_t character : text)
        {
            switch (character)
            {
            case L'"':
                output += L"\\\"";
                break;
            case L'\\':
                output += L"\\\\";
                break;
            case L'\b':
                output += L"\\b";
                break;
            case L'\f':
                output += L"\\f";
                break;
            case L'\n':
                output += L"\\n";
                break;
            case L'\r':
                output += L"\\r";
                break;
            case L'\t':
                output += L"\\t";
                break;
            default:
                if (character < 0x20)
                {
                    wchar_t buffer[8]{};
                    swprintf_s(buffer, L"\\u%04X", static_cast<unsigned int>(character));
                    output += buffer;
                }
                else
                {
                    output.push_back(character);
                }
                break;
            }
        }

        output.push_back(L'"');
    }

    void AppendIndent(std::wstring& output, int depth)
    {
        output.append(static_cast<size_t>(depth) * kIndentWidth, L' ');
    }
}

bool JsonValue::Parse(std::wstring_view text, JsonValue& value)
{
    Parser parser(text);
    parser.SkipWhitespace();
    if (!parser.ParseValue(value))
    {
        return false;
    }

    parser.SkipWhitespace();
    return parser.AtEnd();
}

JsonValue JsonValue::MakeBoolean(bool value)
{
    JsonValue result;
    result.type = Type::Boolean;
    result.boolean = value;
    return result;
}

const JsonValue* JsonValue::Find(std::wstring_view key) const
{
    if (type != Type::Object)
    {
        return nullptr;
    }

    for (const auto& member : object)
    {
        if (member.first == key)
        {
            return &member.second;
        }
    }

    return nullptr;
}

JsonValue* JsonValue::Find(std::wstring_view key)
{
    if (type != Type::Object)
    {
        return nullptr;
    }

    for (auto& member : object)
    {
        if (member.first == key)
        {
            return &member.second;
        }
    }

    return nullptr;
}

JsonValue& JsonValue::EnsureMember(std::wstring_view key)
{
    if (type != Type::Object)
    {
        type = Type::Object;
    }

    if (JsonValue* existing = Find(key))
    {
        return *existing;
    }

    object.emplace_back(std::wstring(key), JsonValue{});
    return object.back().second;
}

std::wstring JsonValue::Serialize() const
{
    std::wstring output;
    WriteTo(output, 0);
    return output;
}

void JsonValue::WriteTo(std::wstring& output, int depth) const
{
    switch (type)
    {
    case Type::Null:
        output += L"null";
        break;
    case Type::Boolean:
        output += boolean ? L"true" : L"false";
        break;
    case Type::Number:
        output += number.empty() ? L"0" : number;
        break;
    case Type::String:
        AppendEscaped(output, string);
        break;
    case Type::Array:
        if (array.empty())
        {
            output += L"[]";
            break;
        }

        output += L"[\n";
        for (size_t index = 0; index < array.size(); ++index)
        {
            AppendIndent(output, depth + 1);
            array[index].WriteTo(output, depth + 1);
            if (index + 1 < array.size())
            {
                output += L',';
            }

            output += L'\n';
        }

        AppendIndent(output, depth);
        output += L']';
        break;
    case Type::Object:
        if (object.empty())
        {
            output += L"{}";
            break;
        }

        output += L"{\n";
        for (size_t index = 0; index < object.size(); ++index)
        {
            AppendIndent(output, depth + 1);
            AppendEscaped(output, object[index].first);
            output += L": ";
            object[index].second.WriteTo(output, depth + 1);
            if (index + 1 < object.size())
            {
                output += L',';
            }

            output += L'\n';
        }

        AppendIndent(output, depth);
        output += L'}';
        break;
    }
}
