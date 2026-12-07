#include "pch.h"
#include "TextFile.h"

#include <fstream>
#include <vector>

namespace
{
    constexpr unsigned long long kMaxBytes = 8ull * 1024ull * 1024ull;

    // The code pages of utf-16. The constants of the headers are not always there.
    constexpr UINT kUtf16LeCodePage = 1200;
    constexpr UINT kUtf16BeCodePage = 1201;

    bool HasUtf16Bom(const std::string& bytes)
    {
        if (bytes.size() < 2)
        {
            return false;
        }
        const auto first = static_cast<unsigned char>(bytes[0]);
        const auto second = static_cast<unsigned char>(bytes[1]);
        return (first == 0xFF && second == 0xFE) || (first == 0xFE && second == 0xFF);
    }

    // A prefix can end in the middle of a utf-8 sequence. Drop at most three trailing
    // bytes until the valid utf-8 decode succeeds; otherwise an ANSI file would be
    // decoded with the system code page and show mojibake for the last character.
    void TrimIncompleteUtf8Tail(std::string& bytes)
    {
        for (size_t trim = 0; trim < 3 && trim < bytes.size(); ++trim)
        {
            const int length = MultiByteToWideChar(CP_UTF8,
                                                   MB_ERR_INVALID_CHARS,
                                                   bytes.data(),
                                                   static_cast<int>(bytes.size() - trim),
                                                   nullptr,
                                                   0);
            if (length > 0)
            {
                bytes.resize(bytes.size() - trim);
                return;
            }
        }
    }
}

namespace preview
{
    std::wstring ReadTextFile(const std::filesystem::path& path,
                              std::wstring* status,
                              unsigned long long max_bytes,
                              bool* truncated)
    {
        if (truncated)
        {
            *truncated = false;
        }

        std::ifstream file(path, std::ios::binary);
        if (!file)
        {
            if (status)
            {
                *status = L"Unable to read file";
            }

            return {};
        }

        file.seekg(0, std::ios::end);
        const auto size = static_cast<unsigned long long>(file.tellg());
        file.seekg(0, std::ios::beg);

        // The hard cap is a safety net; callers normally pass a much smaller preview
        // prefix. Either way a big file produces a prefix instead of a failure.
        max_bytes = std::min(max_bytes, kMaxBytes);
        const auto to_read = static_cast<size_t>(std::min(size, max_bytes));
        if (truncated)
        {
            *truncated = size > to_read;
        }

        std::string bytes(to_read, '\0');
        if (to_read > 0)
        {
            file.read(bytes.data(), static_cast<std::streamsize>(to_read));
        }

        // The handle is closed before the decoding, so that the file is not held
        // longer than needed.
        file.close();

        if (bytes.empty())
        {
            return {};
        }

        // A file in utf-16 starts with the mark of the byte order, which tells
        // whether the code units are stored little or big endian first.
        if (truncated && *truncated && HasUtf16Bom(bytes) && bytes.size() % 2 != 0)
        {
            // Never feed half a code unit to MultiByteToWideChar.
            bytes.pop_back();
        }

        UINT utf16_code_page = 0;
        if (bytes.size() >= 2 &&
            static_cast<unsigned char>(bytes[0]) == 0xFF &&
            static_cast<unsigned char>(bytes[1]) == 0xFE)
        {
            utf16_code_page = kUtf16LeCodePage;
        }
        else if (bytes.size() >= 2 &&
                 static_cast<unsigned char>(bytes[0]) == 0xFE &&
                 static_cast<unsigned char>(bytes[1]) == 0xFF)
        {
            utf16_code_page = kUtf16BeCodePage;
        }

        if (utf16_code_page != 0)
        {
            const int count = static_cast<int>(bytes.size() / 2);
            std::wstring text(static_cast<size_t>(count), L'\0');
            const int length = MultiByteToWideChar(utf16_code_page, 0, bytes.data(), count * 2, text.data(), count);
            if (length <= 0)
            {
                if (status)
                {
                    *status = L"Unable to decode text";
                }

                return {};
            }

            text.resize(static_cast<size_t>(length));
            // The mark itself is not part of the text.
            if (!text.empty() && text.front() == L'\xFEFF')
            {
                text.erase(text.begin());
            }

            return text;
        }

        // The mark of utf-8 is not part of the text.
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

        if (truncated && *truncated)
        {
            TrimIncompleteUtf8Tail(bytes);
            if (bytes.empty())
            {
                return {};
            }
        }

        int length = MultiByteToWideChar(CP_UTF8,
                                        MB_ERR_INVALID_CHARS,
                                        bytes.data(),
                                        static_cast<int>(bytes.size()),
                                        nullptr,
                                        0);
        UINT code_page = CP_UTF8;
        if (length <= 0)
        {
            code_page = CP_ACP;
            length = MultiByteToWideChar(code_page, 0, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
        }

        if (length <= 0)
        {
            if (status)
            {
                *status = L"Unable to decode text";
            }

            return {};
        }

        std::wstring text(static_cast<size_t>(length), L'\0');
        MultiByteToWideChar(code_page,
                            0,
                            bytes.data(),
                            static_cast<int>(bytes.size()),
                            text.data(),
                            length);
        return text;
    }
}
