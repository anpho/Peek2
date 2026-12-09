#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

// Minimal RFC 5322 / MIME reader for the common subset of .eml files. It is
// deliberately not a general mail library: S/MIME, TNEF and nested multipart
// trees beyond a few levels are left to the shell preview handler.
namespace eml
{
    struct Attachment
    {
        std::wstring name;
        std::wstring content_type;
        std::wstring content_id;
        bool is_inline = false;
        std::vector<uint8_t> bytes;
    };

    struct Message
    {
        std::wstring subject;
        std::wstring from;
        std::wstring to;
        std::wstring cc;
        std::wstring bcc;
        std::wstring date;
        std::wstring html;
        std::wstring text;
        std::vector<Attachment> attachments;
    };

    // Returns false when the file cannot be read or has no header block.
    bool Parse(const std::filesystem::path& path, Message& out);
}
