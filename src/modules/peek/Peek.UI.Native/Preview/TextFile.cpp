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
}

namespace preview
{
    std::wstring ReadTextFile(const std::filesystem::path& path, std::wstring* status)
    {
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
        if (size > kMaxBytes)
        {
            if (status)
            {
                *status = L"File is too large to preview as text";
            }

            return {};
        }

        std::string bytes(static_cast<size_t>(size), '\0');
        if (size > 0)
        {
            file.read(bytes.data(), static_cast<std::streamsize>(size));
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
