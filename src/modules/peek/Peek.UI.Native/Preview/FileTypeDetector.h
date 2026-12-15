#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace preview
{
    // What the first 1 KiB of a file says about it. Filled in by Detect(), which is
    // deliberately cheap enough to run on the UI thread when a preview is created.
    struct TypeInfo
    {
        // Human-readable description from the shell ("PNG image", "Text Document", ...).
        std::wstring type_name;
        // Best effort MIME: built-in table, then the extension's registry value.
        std::wstring mime;
        // "UTF-8", "UTF-16 LE", "UTF-16 BE", "ANSI" - empty when not text.
        std::wstring encoding;
        // Short statement of what was found, for example "PNG image" or "Bash script".
        std::wstring detection;
        bool looks_like_text = false;
    };

    // Extension / file-name fast path. Pure path inspection, no disk I/O. Kept separate
    // so a caller can answer "is this a source file" without opening the file.
    bool IsTextByPath(const std::filesystem::path& path);

    // Formats whose bytes are a document or an image even when their prefix passes
    // the text heuristics (message headers, PSD header, PostScript artwork). Used to
    // keep the raw text previewer from claiming them before a content previewer is
    // given a chance.
    bool IsNonTextByPath(const std::filesystem::path& path);

    // True for anything that should be shown as plain text: a text extension
    // or content that passes the text heuristics, minus structured formats
    // (mail, PSD, PostScript) that need their own previewer. This is the single
    // decision shared by the WebView2 text previewer and its GDI fallback.
    bool IsPlainTextFile(const std::filesystem::path& path);

    // Reads at most 1 KiB and classifies the content. Never throws.
    TypeInfo Detect(const std::filesystem::path& path);

    // Formats a byte count the same way everywhere it is shown.
    std::wstring FormatBytes(unsigned long long bytes);

    // Used by the diagnostics of the file-type detector in tests and tools.
    constexpr size_t kSniffBytes = 1024;
}
