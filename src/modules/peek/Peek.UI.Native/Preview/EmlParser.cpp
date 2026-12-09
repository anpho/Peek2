#include "pch.h"
#include "EmlParser.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>

namespace
{
    struct Header
    {
        std::string name;
        std::string value;
    };

    using Headers = std::vector<Header>;

    std::string Lower(std::string value)
    {
        std::transform(value.begin(), value.end(), value.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return value;
    }

    std::string_view Trim(std::string_view value)
    {
        while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front())))
        {
            value.remove_prefix(1);
        }
        while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back())))
        {
            value.remove_suffix(1);
        }
        return value;
    }

    UINT CodePageFor(std::string_view charset)
    {
        const std::string name = Lower(std::string(charset));
        if (name == "utf-8" || name == "utf8") return CP_UTF8;
        if (name == "gb2312" || name == "gbk" || name == "gb18030") return 936;
        if (name == "big5" || name == "big5-hkscs") return 950;
        if (name == "shift_jis" || name == "sjis") return 932;
        if (name == "us-ascii" || name == "ascii") return 20127;
        if (name == "iso-8859-1" || name == "latin1") return 28591;
        if (name == "windows-1252" || name == "cp1252") return 1252;
        return CP_UTF8;
    }

    std::wstring ToWide(const std::string& bytes, UINT codepage)
    {
        if (bytes.empty())
        {
            return {};
        }

        const int length = MultiByteToWideChar(codepage, 0, bytes.data(),
                                                static_cast<int>(bytes.size()), nullptr, 0);
        if (length > 0)
        {
            std::wstring result(static_cast<size_t>(length), L'\0');
            MultiByteToWideChar(codepage, 0, bytes.data(), static_cast<int>(bytes.size()),
                                result.data(), length);
            return result;
        }

        // A mismatched charset must not make the whole message unreadable.
        std::wstring fallback;
        fallback.reserve(bytes.size());
        for (const unsigned char value : bytes)
        {
            fallback.push_back(static_cast<wchar_t>(value));
        }
        return fallback;
    }

    int Base64Value(char c)
    {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    }

    std::vector<uint8_t> DecodeBase64(std::string_view input)
    {
        std::vector<uint8_t> result;
        int accumulator = 0;
        int bits = 0;
        for (const char c : input)
        {
            const int value = Base64Value(c);
            if (value < 0)
            {
                if (c == '=') break;
                continue;
            }

            accumulator = (accumulator << 6) | value;
            bits += 6;
            if (bits >= 8)
            {
                bits -= 8;
                result.push_back(static_cast<uint8_t>((accumulator >> bits) & 0xFF));
            }
        }
        return result;
    }

    int HexValue(char c)
    {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }

    std::vector<uint8_t> DecodeQuotedPrintable(std::string_view input)
    {
        std::vector<uint8_t> result;
        result.reserve(input.size());
        for (size_t i = 0; i < input.size();)
        {
            if (input[i] == '=')
            {
                if (i + 2 < input.size() && input[i + 1] == '\r' && input[i + 2] == '\n')
                {
                    i += 3;
                    continue;
                }
                if (i + 1 < input.size() && input[i + 1] == '\n')
                {
                    i += 2;
                    continue;
                }
                if (i + 2 < input.size())
                {
                    const int high = HexValue(input[i + 1]);
                    const int low = HexValue(input[i + 2]);
                    if (high >= 0 && low >= 0)
                    {
                        result.push_back(static_cast<uint8_t>((high << 4) | low));
                        i += 3;
                        continue;
                    }
                }
            }

            result.push_back(static_cast<uint8_t>(input[i]));
            ++i;
        }
        return result;
    }

    std::vector<uint8_t> DecodeBody(const std::string& body, const std::string& encoding)
    {
        if (encoding == "base64")
        {
            return DecodeBase64(body);
        }
        if (encoding == "quoted-printable")
        {
            return DecodeQuotedPrintable(body);
        }

        std::vector<uint8_t> result;
        result.reserve(body.size());
        for (const char c : body)
        {
            result.push_back(static_cast<uint8_t>(c));
        }
        return result;
    }

    std::wstring DecodeQWords(std::string_view encoded, std::string_view charset)
    {
        std::vector<uint8_t> bytes;
        for (size_t i = 0; i < encoded.size();)
        {
            if (encoded[i] == '_')
            {
                bytes.push_back(' ');
                ++i;
            }
            else if (encoded[i] == '=' && i + 2 < encoded.size())
            {
                const int high = HexValue(encoded[i + 1]);
                const int low = HexValue(encoded[i + 2]);
                if (high >= 0 && low >= 0)
                {
                    bytes.push_back(static_cast<uint8_t>((high << 4) | low));
                    i += 3;
                    continue;
                }
                bytes.push_back('=');
                ++i;
            }
            else
            {
                bytes.push_back(static_cast<uint8_t>(encoded[i]));
                ++i;
            }
        }
        return ToWide(std::string(bytes.begin(), bytes.end()), CodePageFor(charset));
    }

    std::wstring DecodeHeader(std::string_view value)
    {
        std::wstring result;
        std::string plain;
        const auto flush = [&]() {
            if (!plain.empty())
            {
                result += ToWide(plain, CP_UTF8);
                plain.clear();
            }
        };

        for (size_t i = 0; i < value.size();)
        {
            if (value.substr(i, 2) == "=?")
            {
                // An encoded word is "=?charset?encoding?text?=". The text of a
                // quoted-printable word starts with "=XX", so searching for "?="
                // from the beginning would match the "?=" formed by the encoding
                // separator and that leading '='. Find the two field separators
                // first, then look for the closing "?=" after the text.
                const size_t first = value.find('?', i + 2);
                const size_t second = first == std::string_view::npos
                                          ? std::string_view::npos
                                          : value.find('?', first + 1);
                if (second != std::string_view::npos && first + 1 < value.size())
                {
                    const size_t text_start = second + 1;
                    const size_t end = value.find("?=", text_start);
                    if (end != std::string_view::npos)
                    {
                        flush();
                        const std::string charset(value.substr(i + 2, first - i - 2));
                        const char encoding = value[first + 1];
                        const std::string encoded(value.substr(text_start, end - text_start));
                        if (encoding == 'B' || encoding == 'b')
                        {
                            const auto bytes = DecodeBase64(encoded);
                            result += ToWide(std::string(bytes.begin(), bytes.end()),
                                             CodePageFor(charset));
                        }
                        else if (encoding == 'Q' || encoding == 'q')
                        {
                            result += DecodeQWords(encoded, charset);
                        }
                        else
                        {
                            // Unknown encoding: keep the word as written.
                            result += ToWide(std::string(value.substr(i, end + 2 - i)), CP_UTF8);
                        }

                        i = end + 2;
                        while (i < value.size() && std::isspace(static_cast<unsigned char>(value[i])))
                        {
                            ++i;
                        }
                        continue;
                    }
                }
            }

            plain.push_back(value[i]);
            ++i;
        }

        flush();
        return result;
    }

    std::map<std::string, std::string> ParseParams(std::string_view value)
    {
        std::map<std::string, std::string> params;
        size_t position = 0;
        while ((position = value.find(';', position)) != std::string_view::npos)
        {
            ++position;
            while (position < value.size() &&
                   std::isspace(static_cast<unsigned char>(value[position])))
            {
                ++position;
            }

            const size_t equals = value.find('=', position);
            if (equals == std::string_view::npos)
            {
                break;
            }

            std::string key = Lower(std::string(Trim(value.substr(position, equals - position))));
            size_t start = equals + 1;
            std::string text;
            if (start < value.size() && value[start] == '"')
            {
                ++start;
                const size_t closing = value.find('"', start);
                text = std::string(value.substr(start, closing == std::string_view::npos
                                                            ? std::string_view::npos
                                                            : closing - start));
                position = closing == std::string_view::npos ? value.size() : closing + 1;
            }
            else
            {
                const size_t next = value.find(';', start);
                text = std::string(Trim(value.substr(start, next == std::string_view::npos
                                                                 ? std::string_view::npos
                                                                 : next - start)));
                position = next;
            }

            if (!key.empty())
            {
                params[key] = text;
            }
        }
        return params;
    }

    unsigned char HexPair(std::string_view value, size_t index)
    {
        if (index + 2 > value.size())
        {
            return 0;
        }
        const int high = HexValue(value[index]);
        const int low = HexValue(value[index + 1]);
        return high < 0 || low < 0 ? 0 : static_cast<unsigned char>((high << 4) | low);
    }

    std::string DecodeRfc2231(std::string_view value)
    {
        const size_t marker = value.find("''");
        if (marker == std::string_view::npos)
        {
            return {};
        }

        const std::string bytes = std::string(value.substr(marker + 2));
        std::string decoded;
        for (size_t i = 0; i < bytes.size(); ++i)
        {
            if (bytes[i] == '%' && i + 2 < bytes.size())
            {
                decoded.push_back(static_cast<char>(HexPair(bytes, i + 1)));
                i += 2;
            }
            else
            {
                decoded.push_back(bytes[i]);
            }
        }
        return decoded;
    }

    Headers ParseHeaders(const std::string& block)
    {
        Headers headers;
        size_t position = 0;
        while (position <= block.size())
        {
            size_t end = block.find('\n', position);
            std::string line = block.substr(position, end == std::string::npos
                                                          ? std::string::npos
                                                          : end - position);
            if (!line.empty() && line.back() == '\r')
            {
                line.pop_back();
            }

            if (!line.empty() && (line.front() == ' ' || line.front() == '\t'))
            {
                if (!headers.empty())
                {
                    headers.back().value += " ";
                    headers.back().value += std::string(Trim(line));
                }
            }
            else
            {
                const size_t colon = line.find(':');
                if (colon != std::string::npos)
                {
                    headers.push_back({ Lower(std::string(Trim(std::string_view(line).substr(0, colon)))),
                                        std::string(Trim(std::string_view(line).substr(colon + 1))) });
                }
            }

            if (end == std::string::npos)
            {
                break;
            }
            position = end + 1;
        }
        return headers;
    }

    std::string HeaderValue(const Headers& headers, const std::string& name)
    {
        for (const auto& header : headers)
        {
            if (header.name == name)
            {
                return header.value;
            }
        }
        return {};
    }

    std::vector<std::string> SplitMultipart(const std::string& body, const std::string& boundary)
    {
        const std::string delimiter = "--" + boundary;
        std::vector<std::string> parts;
        std::string current;
        bool in_part = false;

        size_t position = 0;
        while (position <= body.size())
        {
            size_t end = body.find('\n', position);
            std::string line = body.substr(position, end == std::string::npos
                                                          ? std::string::npos
                                                          : end - position);
            if (!line.empty() && line.back() == '\r')
            {
                line.pop_back();
            }

            const bool closing = line == delimiter + "--";
            if (line == delimiter || closing)
            {
                if (in_part && !current.empty())
                {
                    parts.push_back(current);
                }
                current.clear();
                in_part = !closing;
                if (closing)
                {
                    break;
                }
            }
            else if (in_part)
            {
                current += line;
                current += "\r\n";
            }

            if (end == std::string::npos)
            {
                break;
            }
            position = end + 1;
        }

        if (in_part && !current.empty())
        {
            parts.push_back(current);
        }
        return parts;
    }

    std::wstring FormatDate(std::string_view raw)
    {
        static constexpr const char* kMonths[] = {
            "Jan", "Feb", "Mar", "Apr", "May", "Jun",
            "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
        };

        size_t month_index = 0;
        size_t month_position = std::string_view::npos;
        for (size_t i = 0; i < std::size(kMonths); ++i)
        {
            const size_t found = raw.find(kMonths[i]);
            if (found != std::string_view::npos && found < month_position)
            {
                month_position = found;
                month_index = i;
            }
        }
        if (month_position == std::string_view::npos || month_position < 2)
        {
            return DecodeHeader(raw);
        }

        int day = 0;
        int year = 0;
        int hour = 0;
        int minute = 0;
        int second = 0;
        int bias = 0;
        // The month token can be preceded by a weekday, so walk back over the
        // space before the month and then over the space before the day
        // ("Mon, 3 Feb 2026" -> 3).
        size_t day_start = raw.rfind(' ', month_position - 1);
        if (day_start != std::string_view::npos && day_start > 0)
        {
            const size_t previous = raw.rfind(' ', day_start - 1);
            day_start = previous == std::string_view::npos ? 0 : previous + 1;
        }
        else
        {
            day_start = 0;
        }
        if (!(std::istringstream(std::string(raw.substr(day_start, month_position - day_start))) >> day))
        {
            day = 0;
        }

        const size_t after_month = month_position + 3;
        std::istringstream tail(std::string(raw.substr(after_month)));
        tail >> year >> hour;
        char colon = 0;
        tail >> colon >> minute;
        if (tail.peek() == ':')
        {
            tail >> colon >> second;
        }

        size_t zone = raw.find_first_of("+-", after_month);
        if (zone != std::string_view::npos)
        {
            const std::string_view digits = raw.substr(zone + 1);
            const int zone_hour = digits.size() >= 2
                                      ? (digits[0] - '0') * 10 + (digits[1] - '0')
                                      : 0;
            const size_t minute_offset = digits.size() >= 5 && digits[2] == ':' ? 3 : 2;
            const int zone_minute = digits.size() >= minute_offset + 2
                                        ? (digits[minute_offset] - '0') * 10 +
                                              (digits[minute_offset + 1] - '0')
                                        : 0;
            const int offset = zone_hour * 60 + zone_minute;
            bias = raw[zone] == '-' ? offset : -offset;
        }

        if (year < 1900 || year > 3000 || day < 1 || day > 31 || hour < 0 || hour > 23)
        {
            return DecodeHeader(raw);
        }

        SYSTEMTIME source{};
        source.wYear = static_cast<WORD>(year);
        source.wMonth = static_cast<WORD>(month_index + 1);
        source.wDay = static_cast<WORD>(day);
        source.wHour = static_cast<WORD>(hour);
        source.wMinute = static_cast<WORD>(minute);
        source.wSecond = static_cast<WORD>(second);

        // The parsed fields are local time in the mail's own zone. Convert that
        // zone to UTC first, then let Windows map UTC to the system's zone.
        TIME_ZONE_INFORMATION zone_info{};
        zone_info.Bias = bias;
        SYSTEMTIME universal{};
        SYSTEMTIME local{};
        if (!TzSpecificLocalTimeToSystemTime(&zone_info, &source, &universal) ||
            !SystemTimeToTzSpecificLocalTime(nullptr, &universal, &local))
        {
            local = source;
        }

        wchar_t buffer[64]{};
        swprintf_s(buffer, L"%04u-%02u-%02u %02u:%02u",
                   local.wYear, local.wMonth, local.wDay, local.wHour, local.wMinute);
        return buffer;
    }

    void ParseEntity(const std::string& headers_block, const std::string& body,
                     eml::Message& out, int depth)
    {
        const Headers headers = ParseHeaders(headers_block);
        const std::string type_header = HeaderValue(headers, "content-type");
        std::string type = Lower(std::string(Trim(std::string_view(type_header).substr(
            0, type_header.find(';')))));
        if (type.empty())
        {
            type = "text/plain";
        }

        const auto params = ParseParams(type_header);
        if (type.starts_with("multipart/") && depth < 4)
        {
            const auto boundary = params.find("boundary");
            if (boundary != params.end() && !boundary->second.empty())
            {
                for (const auto& part : SplitMultipart(body, boundary->second))
                {
                    const size_t separator = part.find("\r\n\r\n");
                    if (separator == std::string::npos)
                    {
                        continue;
                    }
                    ParseEntity(part.substr(0, separator), part.substr(separator + 4), out, depth + 1);
                }
                return;
            }
        }

        const std::string encoding = Lower(HeaderValue(headers, "content-transfer-encoding"));
        const auto bytes = DecodeBody(body, encoding);
        const std::string plain(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        const std::string disposition = Lower(HeaderValue(headers, "content-disposition"));
        const auto disposition_params = ParseParams(HeaderValue(headers, "content-disposition"));

        std::string filename;
        if (const auto found = disposition_params.find("filename"); found != disposition_params.end())
        {
            filename = found->second;
        }
        if (filename.empty())
        {
            if (const auto found = disposition_params.find("filename*"); found != disposition_params.end())
            {
                filename = DecodeRfc2231(found->second);
            }
        }
        if (filename.empty())
        {
            if (const auto found = params.find("name"); found != params.end())
            {
                filename = found->second;
            }
        }
        if (filename.empty())
        {
            if (const auto found = params.find("name*"); found != params.end())
            {
                filename = DecodeRfc2231(found->second);
            }
        }

        UINT codepage = CP_UTF8;
        if (const auto found = params.find("charset"); found != params.end())
        {
            codepage = CodePageFor(found->second);
        }

        if (type == "text/html" && out.html.empty())
        {
            out.html = ToWide(plain, codepage);
        }
        else if (type == "text/plain" && out.text.empty())
        {
            out.text = ToWide(plain, codepage);
        }

        const bool is_text = type == "text/html" || type == "text/plain";
        if (disposition.starts_with("attachment") || !filename.empty() || !is_text)
        {
            eml::Attachment attachment;
            const std::string content_id = HeaderValue(headers, "content-id");
            if (!content_id.empty())
            {
                const size_t begin = content_id.find('<');
                const size_t end = content_id.find('>');
                const std::string id = begin != std::string::npos && end > begin
                                           ? content_id.substr(begin + 1, end - begin - 1)
                                           : content_id;
                attachment.content_id.assign(id.begin(), id.end());
                attachment.is_inline = disposition.starts_with("inline");
            }
            attachment.name = DecodeHeader(filename);
            if (attachment.name.empty())
            {
                attachment.name = L"attachment";
            }
            attachment.content_type = std::wstring(type.begin(), type.end());
            attachment.bytes = bytes;
            out.attachments.push_back(std::move(attachment));
        }
    }
}

namespace eml
{
    bool Parse(const std::filesystem::path& path, Message& out)
    {
        out = Message{};
        std::ifstream input(path, std::ios::binary);
        if (!input)
        {
            return false;
        }

        const std::string raw((std::istreambuf_iterator<char>(input)),
                              std::istreambuf_iterator<char>());
        size_t separator = raw.find("\r\n\r\n");
        size_t body_start = separator + 4;
        if (separator == std::string::npos)
        {
            separator = raw.find("\n\n");
            body_start = separator + 2;
        }
        if (separator == std::string::npos)
        {
            return false;
        }

        const std::string headers_block = raw.substr(0, separator);
        const Headers headers = ParseHeaders(headers_block);
        out.subject = DecodeHeader(HeaderValue(headers, "subject"));
        out.from = DecodeHeader(HeaderValue(headers, "from"));
        out.to = DecodeHeader(HeaderValue(headers, "to"));
        out.cc = DecodeHeader(HeaderValue(headers, "cc"));
        out.bcc = DecodeHeader(HeaderValue(headers, "bcc"));
        out.date = FormatDate(HeaderValue(headers, "date"));

        ParseEntity(headers_block, raw.substr(body_start), out, 0);
        return true;
    }
}
