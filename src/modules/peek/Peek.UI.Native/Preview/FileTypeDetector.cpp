#include "pch.h"
#include "FileTypeDetector.h"

#include <fstream>

namespace
{
    // Extensions whose content is source code or prose. This is only a fast path:
    // a file with none of these extensions is still sniffed, and a file whose
    // content is binary is rejected even when its extension is on this list.
    constexpr const wchar_t* kTextExtensions[] = {
        L".txt", L".log", L".out", L".err", L".md", L".markdown", L".rst", L".adoc",
        L".json", L".jsonc", L".jsonl", L".ndjson", L".xml", L".yaml", L".yml", L".toml",
        L".ini", L".cfg", L".conf", L".config", L".properties", L".env", L".csv", L".tsv",
        L".cpp", L".cc", L".cxx", L".c", L".h", L".hh", L".hpp", L".hxx", L".ipp",
        L".cs", L".fs", L".fsx", L".vb", L".java", L".kt", L".kts", L".scala", L".groovy",
        L".js", L".jsx", L".mjs", L".cjs", L".ts", L".tsx", L".mts", L".vue", L".svelte",
        L".py", L".pyw", L".ipynb", L".ps1", L".psm1", L".psd1", L".bat", L".cmd",
        L".sh", L".bash", L".zsh", L".fish", L".ksh", L".go", L".rs", L".rb", L".php",
        L".pl", L".pm", L".lua", L".r", L".m", L".mm", L".swift", L".dart", L".ex", L".exs",
        L".clj", L".hs", L".ml", L".erl", L".sql", L".graphql", L".gql", L".proto",
        L".html", L".htm", L".css", L".scss", L".less", L".props", L".targets", L".vcxproj",
        L".csproj", L".fsproj", L".sln", L".slnx", L".cmake", L".dockerfile", L".makefile",
        L".gradle", L".tex", L".vim", L".el", L".diff", L".patch", L".lock", L".gitignore",
        L".gitattributes", L".npmignore", L".editorconfig"
    };

    // Formats with a structured decoder. Their prefixes contain mostly printable
    // bytes, so the text heuristics below would otherwise claim them and hide the
    // content preview (or the "cannot preview" window) behind raw text.
    constexpr const wchar_t* kNonTextExtensions[] = {
        L".eml", L".psd", L".psb", L".ai"
    };

    // Files conventionally named without an extension.
    constexpr const wchar_t* kTextFileNames[] = {
        L"dockerfile", L"makefile", L"cmakelists.txt", L"justfile", L"vagrantfile",
        L"gemfile", L"rakefile", L"procfile", L"license", L"readme", L".env",
        L".gitignore", L".gitattributes", L".editorconfig"
    };

    struct MimeEntry
    {
        const wchar_t* extension;
        const wchar_t* mime;
    };

    // The registry has no MIME value for most developer extensions (.sh, .py, .rs,
    // .go are all unregistered on Windows 11), so the table has to be built in.
    constexpr MimeEntry kMimeTypes[] = {
        { L".txt", L"text/plain" }, { L".log", L"text/plain" }, { L".md", L"text/markdown" },
        { L".csv", L"text/csv" }, { L".tsv", L"text/tab-separated-values" },
        { L".json", L"application/json" }, { L".jsonc", L"application/json" },
        { L".xml", L"application/xml" }, { L".yaml", L"application/yaml" },
        { L".yml", L"application/yaml" }, { L".toml", L"application/toml" },
        { L".html", L"text/html" }, { L".htm", L"text/html" }, { L".css", L"text/css" },
        { L".js", L"text/javascript" }, { L".ts", L"text/typescript" },
        { L".py", L"text/x-python" }, { L".sh", L"application/x-sh" },
        { L".bash", L"application/x-sh" }, { L".rs", L"text/rust" },
        { L".go", L"text/x-go" }, { L".c", L"text/x-c" }, { L".h", L"text/x-c" },
        { L".cpp", L"text/x-c++" }, { L".hpp", L"text/x-c++" }, { L".cs", L"text/x-csharp" },
        { L".java", L"text/x-java" }, { L".rb", L"text/x-ruby" }, { L".php", L"application/x-php" },
        { L".pl", L"text/x-perl" }, { L".lua", L"text/x-lua" }, { L".sql", L"application/sql" },
        { L".ps1", L"application/x-powershell" }, { L".bat", L"application/x-msdos-batch" },
        { L".cmd", L"application/x-msdos-batch" }, { L".diff", L"text/x-diff" },
        { L".patch", L"text/x-diff" }, { L".ini", L"text/plain" }, { L".cfg", L"text/plain" },
        { L".conf", L"text/plain" }, { L".env", L"text/plain" }
    };

    struct MagicEntry
    {
        std::string_view signature;
        const wchar_t* description;
        const wchar_t* mime;
    };

    // Common signatures. Everything here is within the first 16 bytes, so a 1 KiB
    // read is more than enough. Signatures are checked before the text heuristics.
    constexpr MagicEntry kMagic[] = {
        { std::string_view("\x89PNG\r\n\x1a\n", 8), L"PNG image", L"image/png" },
        { std::string_view("\xFF\xD8\xFF", 3), L"JPEG image", L"image/jpeg" },
        { std::string_view("GIF87a", 6), L"GIF image", L"image/gif" },
        { std::string_view("GIF89a", 6), L"GIF image", L"image/gif" },
        { std::string_view("BM", 2), L"Bitmap image", L"image/bmp" },
        { std::string_view("8BPS", 4), L"Photoshop document", L"image/vnd.adobe.photoshop" },
        { std::string_view("%PDF", 4), L"PDF document", L"application/pdf" },
        { std::string_view("%!PS-Adobe", 10), L"PostScript document", L"application/postscript" },
        { std::string_view("PK\x03\x04", 4), L"ZIP archive", L"application/zip" },
        { std::string_view("PK\x05\x06", 4), L"ZIP archive", L"application/zip" },
        { std::string_view("PK\x07\x08", 4), L"ZIP archive", L"application/zip" },
        { std::string_view("MZ", 2), L"Windows executable", L"application/x-msdownload" },
        { std::string_view("\x7F""ELF", 4), L"ELF executable", L"application/x-executable" },
        { std::string_view("OggS", 4), L"Ogg media", L"application/ogg" },
        { std::string_view("fLaC", 4), L"FLAC audio", L"audio/flac" },
        { std::string_view("ID3", 3), L"MP3 audio", L"audio/mpeg" },
        { std::string_view("SQLite format 3\0", 16), L"SQLite database", L"application/vnd.sqlite3" },
        { std::string_view("7z\xBC\xAF\x27\x1C", 6), L"7-Zip archive", L"application/x-7z-compressed" },
        { std::string_view("Rar!\x1A\x07", 6), L"RAR archive", L"application/vnd.rar" },
        { std::string_view("\x1F\x8B", 2), L"Gzip archive", L"application/gzip" },
        { std::string_view("BZh", 3), L"bzip2 archive", L"application/x-bzip2" },
        { std::string_view("\xFD" "7zXZ\0", 6), L"XZ archive", L"application/x-xz" },
        { std::string_view("\0asm", 4), L"WebAssembly module", L"application/wasm" },
    };

    std::wstring Lower(const std::wstring& value)
    {
        std::wstring result = value;
        std::transform(result.begin(), result.end(), result.begin(), ::towlower);
        return result;
    }

    std::string ReadPrefix(const std::filesystem::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file)
        {
            return {};
        }

        std::string bytes(preview::kSniffBytes, '\0');
        file.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        bytes.resize(static_cast<size_t>(file.gcount()));
        return bytes;
    }

    bool ValidUtf8(const std::string& bytes)
    {
        if (bytes.empty())
        {
            return true;
        }

        // A 1 KiB read can end in the middle of a multi-byte sequence. Trim at most
        // three trailing bytes before judging, otherwise valid UTF-8 looks invalid.
        for (size_t trim = 0; trim <= 3 && trim < bytes.size(); ++trim)
        {
            const int length = MultiByteToWideChar(CP_UTF8,
                                                   MB_ERR_INVALID_CHARS,
                                                   bytes.data(),
                                                   static_cast<int>(bytes.size() - trim),
                                                   nullptr,
                                                   0);
            if (length > 0)
            {
                return true;
            }
        }

        return false;
    }

    std::wstring RegistryMime(const std::wstring& extension)
    {
        const std::wstring key = L"." + extension;
        HKEY handle = nullptr;
        if (RegOpenKeyExW(HKEY_CLASSES_ROOT, key.c_str(), 0, KEY_READ, &handle) != ERROR_SUCCESS)
        {
            return {};
        }

        wchar_t buffer[256]{};
        DWORD size = sizeof(buffer);
        DWORD type = REG_SZ;
        const LSTATUS result = RegQueryValueExW(handle,
                                                L"Content Type",
                                                nullptr,
                                                &type,
                                                reinterpret_cast<BYTE*>(buffer),
                                                &size);
        RegCloseKey(handle);
        if (result != ERROR_SUCCESS || type != REG_SZ)
        {
            return {};
        }

        return buffer;
    }

    std::wstring ExtensionMime(const std::wstring& extension)
    {
        for (const auto& entry : kMimeTypes)
        {
            if (_wcsicmp(entry.extension, extension.c_str()) == 0)
            {
                return entry.mime;
            }
        }

        return RegistryMime(extension);
    }

    const wchar_t* ScriptDescription(const std::string& bytes)
    {
        if (bytes.size() < 2 || bytes[0] != '#' || bytes[1] != '!')
        {
            return nullptr;
        }

        std::string shebang = bytes.substr(0, std::min<size_t>(bytes.size(), 128));
        std::transform(shebang.begin(), shebang.end(), shebang.begin(), ::tolower);
        if (shebang.find("python") != std::string::npos) return L"Python script";
        if (shebang.find("bash") != std::string::npos) return L"Bash script";
        if (shebang.find("/sh") != std::string::npos || shebang.find("sh -") != std::string::npos) return L"Shell script";
        if (shebang.find("zsh") != std::string::npos) return L"Zsh script";
        if (shebang.find("node") != std::string::npos) return L"Node.js script";
        if (shebang.find("perl") != std::string::npos) return L"Perl script";
        if (shebang.find("ruby") != std::string::npos) return L"Ruby script";
        return L"Script";
    }

    std::wstring ShellTypeName(const std::filesystem::path& path, const std::wstring& extension)
    {
        SHFILEINFOW info{};
        if (SHGetFileInfoW(path.c_str(), FILE_ATTRIBUTE_NORMAL, &info, sizeof(info),
                           SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES) &&
            info.szTypeName[0] != L'\0')
        {
            return info.szTypeName;
        }

        return extension.empty() ? std::wstring() : (extension.substr(1) + L" file");
    }
}

namespace preview
{
    std::wstring FormatBytes(unsigned long long bytes)
    {
        const wchar_t* units[] = { L"B", L"KB", L"MB", L"GB", L"TB" };
        double value = static_cast<double>(bytes);
        size_t unit = 0;
        while (value >= 1024.0 && unit + 1 < std::size(units))
        {
            value /= 1024.0;
            ++unit;
        }

        wchar_t buffer[64]{};
        swprintf_s(buffer, L"%.1f %s", value, units[unit]);
        return buffer;
    }

    bool IsTextByPath(const std::filesystem::path& path)
    {
        const std::wstring name = Lower(path.filename().wstring());
        for (const auto* candidate : kTextFileNames)
        {
            if (name == candidate)
            {
                return true;
            }
        }

        const std::wstring extension = Lower(path.extension().wstring());
        for (const auto* candidate : kTextExtensions)
        {
            if (extension == candidate)
            {
                return true;
            }
        }

        return false;
    }

    bool IsNonTextByPath(const std::filesystem::path& path)
    {
        const std::wstring extension = Lower(path.extension().wstring());
        for (const auto* candidate : kNonTextExtensions)
        {
            if (extension == candidate)
            {
                return true;
            }
        }

        return false;
    }

    bool IsPlainTextFile(const std::filesystem::path& path)
    {
        if (IsNonTextByPath(path)) return false;
        if (IsTextByPath(path)) return true;
        return Detect(path).looks_like_text;
    }

    TypeInfo Detect(const std::filesystem::path& path)
    {
        TypeInfo result;
        const std::wstring extension = Lower(path.extension().wstring());
        result.type_name = ShellTypeName(path, extension);

        const std::string bytes = ReadPrefix(path);
        if (bytes.empty())
        {
            result.mime = ExtensionMime(extension);
            return result;
        }

        for (const auto& magic : kMagic)
        {
            if (bytes.size() >= magic.signature.size() &&
                std::string_view(bytes.data(), magic.signature.size()) == magic.signature)
            {
                result.detection = magic.description;
                result.mime = magic.mime;
                return result;
            }
        }

        // A byte order mark is unambiguous, even when the file is otherwise empty.
        const bool utf8_bom = bytes.size() >= 3 &&
                              static_cast<unsigned char>(bytes[0]) == 0xEF &&
                              static_cast<unsigned char>(bytes[1]) == 0xBB &&
                              static_cast<unsigned char>(bytes[2]) == 0xBF;
        const bool utf16_le_bom = bytes.size() >= 2 &&
                                  static_cast<unsigned char>(bytes[0]) == 0xFF &&
                                  static_cast<unsigned char>(bytes[1]) == 0xFE;
        const bool utf16_be_bom = bytes.size() >= 2 &&
                                  static_cast<unsigned char>(bytes[0]) == 0xFE &&
                                  static_cast<unsigned char>(bytes[1]) == 0xFF;

        if (utf16_le_bom || utf16_be_bom)
        {
            result.looks_like_text = true;
            result.encoding = utf16_le_bom ? L"UTF-16 LE" : L"UTF-16 BE";
            result.detection = result.encoding + L" text";
        }
        else
        {
            size_t zeros_even = 0;
            size_t zeros_odd = 0;
            for (size_t i = 0; i < bytes.size(); ++i)
            {
                if (static_cast<unsigned char>(bytes[i]) == 0)
                {
                    if (i % 2 == 0) ++zeros_even;
                    else ++zeros_odd;
                }
            }

            // A UTF-16 file without a BOM shows up as alternating NUL bytes. Anything
            // else with a NUL in the first 1 KiB is treated as binary.
            const size_t half = bytes.size() / 2;
            const bool utf16_le = half > 8 && zeros_even * 10 > half * 8 && zeros_odd * 10 < half;
            const bool utf16_be = half > 8 && zeros_odd * 10 > half * 8 && zeros_even * 10 < half;
            if (utf16_le || utf16_be)
            {
                result.looks_like_text = true;
                result.encoding = utf16_le ? L"UTF-16 LE" : L"UTF-16 BE";
                result.detection = result.encoding + L" text (no BOM)";
            }
            else
            {
                size_t controls = 0;
                for (const unsigned char value : bytes)
                {
                    if (value < 0x20 && value != 9 && value != 10 && value != 13 && value != 12 && value != 11)
                    {
                        ++controls;
                    }
                    else if (value == 0x7F)
                    {
                        ++controls;
                    }
                }

                result.looks_like_text = controls * 10 < bytes.size();
                if (result.looks_like_text)
                {
                    result.encoding = ValidUtf8(bytes) ? L"UTF-8" : L"ANSI";
                    const wchar_t* script = ScriptDescription(bytes);
                    if (script)
                    {
                        result.detection = script;
                    }
                    else if (utf8_bom)
                    {
                        result.detection = L"UTF-8 text (BOM)";
                    }
                    else
                    {
                        result.detection = result.encoding + L" text";
                    }
                }
            }
        }

        if (result.mime.empty())
        {
            result.mime = ExtensionMime(extension);
        }
        if (result.mime.empty())
        {
            result.mime = result.looks_like_text ? L"text/plain" : L"application/octet-stream";
        }
        if (result.detection.empty())
        {
            result.detection = result.looks_like_text ? L"Text" : L"Binary data";
        }

        return result;
    }
}
