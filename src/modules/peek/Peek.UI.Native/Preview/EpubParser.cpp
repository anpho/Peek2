#include "pch.h"
#include "EpubParser.h"

#include "Trace.h"

#include <atlbase.h>

#include <algorithm>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

// RtlDecompressBuffer is exported by ntdll on every supported Windows version.
using EpubNtStatus = LONG;
// RtlDecompressBuffer supports LZNT1 only; ZIP's DEFLATE needs the Ex variant
// with a workspace allocated through RtlGetCompressionWorkSpaceSize.
extern "C" EpubNtStatus __stdcall RtlGetCompressionWorkSpaceSize(
    USHORT CompressionFormatAndEngine,
    PULONG CompressBufferWorkSpaceSize,
    PULONG CompressFragmentWorkSpaceSize);
extern "C" EpubNtStatus __stdcall RtlDecompressBufferEx(
    USHORT CompressionFormat,
    PUCHAR UncompressedBuffer,
    ULONG UncompressedBufferSize,
    PUCHAR CompressedBuffer,
    ULONG CompressedBufferSize,
    PULONG FinalUncompressedSize,
    PVOID WorkSpace);
#define NT_SUCCESS(Status) (((EpubNtStatus)(Status)) >= 0)

namespace
{
    // Streams a ZIP archive: reads only the central directory up front, then
    // seeks to and inflates individual entries on demand. The whole archive
    // is never loaded into memory.
    class ZipReader
    {
    public:
        struct Entry
        {
            uint16_t method = 0;
            uint32_t compressed_size = 0;
            uint32_t uncompressed_size = 0;
            std::streamoff local_offset = 0;
        };

        bool Open(const std::filesystem::path& path)
        {
            m_stream.open(path, std::ios::binary);
            if (!m_stream)
            {
                return false;
            }
            m_stream.seekg(0, std::ios::end);
            m_size = m_stream.tellg();

            // Read the tail into a small buffer to find the EOCD record.
            const std::streamoff tail_size = std::min<std::streamoff>(m_size, 65557);
            std::vector<unsigned char> tail(static_cast<size_t>(tail_size));
            m_stream.seekg(m_size - tail_size);
            m_stream.read(reinterpret_cast<char*>(tail.data()), tail_size);

            std::streamoff eocd = -1;
            for (std::streamoff i = static_cast<std::streamoff>(tail.size()) - 22; i >= 0; --i)
            {
                if (U32(tail.data(), i) == 0x06054b50u)
                {
                    eocd = i;
                    break;
                }
            }
            if (eocd < 0)
            {
                return false;
            }

            const uint16_t entries = U16(tail.data(), eocd + 10);
            const uint32_t cd_size = U32(tail.data(), eocd + 12);
            const uint32_t cd_offset = U32(tail.data(), eocd + 16);
            if (static_cast<uint64_t>(cd_offset) + cd_size > static_cast<uint64_t>(m_size))
            {
                return false;
            }

            // Read the central directory in one small pass (names + metadata).
            std::vector<unsigned char> cd(cd_size);
            m_stream.seekg(cd_offset);
            m_stream.read(reinterpret_cast<char*>(cd.data()), cd_size);

            size_t cursor = 0;
            for (uint16_t i = 0; i < entries; ++i)
            {
                if (cursor + 46 > cd.size() || U32(cd.data(), cursor) != 0x02014b50u)
                {
                    break;
                }
                const uint16_t method = U16(cd.data(), cursor + 10);
                const uint32_t comp_size = U32(cd.data(), cursor + 20);
                const uint32_t uncomp_size = U32(cd.data(), cursor + 24);
                const uint16_t name_len = U16(cd.data(), cursor + 28);
                const uint16_t extra_len = U16(cd.data(), cursor + 30);
                const uint16_t comment_len = U16(cd.data(), cursor + 32);
                const uint32_t local = U32(cd.data(), cursor + 42);

                if (cursor + 46 + name_len > cd.size())
                {
                    break;
                }
                const char* name_bytes = reinterpret_cast<const char*>(cd.data() + cursor + 46);
                std::wstring name = DecodeName(name_bytes, name_len);
                std::replace(name.begin(), name.end(), L'/', L'\\');

                if (!name.empty() && name.find(L"..") == std::wstring::npos &&
                    name.front() != L'\\')
                {
                    m_entries.emplace(std::move(name),
                        Entry{ method, comp_size, uncomp_size, static_cast<std::streamoff>(local) });
                }
                cursor += static_cast<size_t>(46) + name_len + extra_len + comment_len;
            }

            PEEK_TRACE("epub: zip entries indexed=%zu", m_entries.size());
            return !m_entries.empty();
        }

        // Returns false when the entry is absent or cannot be inflated.
        bool Read(const std::wstring& name, std::vector<unsigned char>& out) const
        {
            const auto it = m_entries.find(name);
            if (it == m_entries.end())
            {
                return false;
            }
            const Entry& entry = it->second;

            // Read just the local header to find where data starts.
            unsigned char header[30];
            m_stream.seekg(entry.local_offset);
            m_stream.read(reinterpret_cast<char*>(header), sizeof(header));
            if (U32(header, 0) != 0x04034b50u)
            {
                return false;
            }
            const uint16_t local_name_len = U16(header, 26);
            const uint16_t local_extra_len = U16(header, 28);
            const std::streamoff data_start = entry.local_offset + 30 +
                static_cast<std::streamoff>(local_name_len) +
                static_cast<std::streamoff>(local_extra_len);

            if (data_start + static_cast<std::streamoff>(entry.compressed_size) > m_size)
            {
                return false;
            }

            // Read only this entry's compressed bytes. A small zero pad at the
            // end keeps the decompressor from reading past the buffer.
            std::vector<unsigned char> compressed(static_cast<size_t>(entry.compressed_size) + 16, 0);
            m_stream.seekg(data_start);
            m_stream.read(reinterpret_cast<char*>(compressed.data()), entry.compressed_size);

            if (entry.method == 0)
            {
                out = std::move(compressed);
                return true;
            }
            if (entry.method != 8)
            {
                return false;
            }

            ULONG workspace_size = 0;
            ULONG fragment_size = 0;
            if (!NT_SUCCESS(RtlGetCompressionWorkSpaceSize(
                    COMPRESSION_FORMAT_DEFLATE, &workspace_size, &fragment_size)))
            {
                return false;
            }
            std::vector<unsigned char> workspace(workspace_size);

            out.resize(entry.uncompressed_size);
            ULONG final_size = static_cast<ULONG>(out.size());
            const EpubNtStatus status = RtlDecompressBufferEx(
                COMPRESSION_FORMAT_DEFLATE,
                out.data(), final_size,
                compressed.data(), entry.compressed_size, &final_size,
                workspace.data());
            if (!NT_SUCCESS(status))
            {
                PEEK_TRACE("epub: inflate failed %ls status=0x%08X",
                           name.c_str(), static_cast<unsigned>(status));
                return false;
            }
            out.resize(final_size);
            return true;
        }

        bool Contains(const std::wstring& name) const
        {
            return m_entries.find(name) != m_entries.end();
        }

    private:
        static uint16_t U16(const unsigned char* p, std::streamoff i)
        {
            return static_cast<uint16_t>(p[i] | (p[i + 1] << 8));
        }
        static uint32_t U32(const unsigned char* p, std::streamoff i)
        {
            return static_cast<uint32_t>(p[i]) |
                   (static_cast<uint32_t>(p[i + 1]) << 8) |
                   (static_cast<uint32_t>(p[i + 2]) << 16) |
                   (static_cast<uint32_t>(p[i + 3]) << 24);
        }
        static std::wstring DecodeName(const char* bytes, uint16_t length)
        {
            const int wide = MultiByteToWideChar(CP_UTF8, 0, bytes, length, nullptr, 0);
            if (wide <= 0)
            {
                return {};
            }
            std::wstring name(static_cast<size_t>(wide), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, bytes, length, name.data(), wide);
            return name;
        }

        mutable std::ifstream m_stream;
        std::streamoff m_size = 0;
        std::unordered_map<std::wstring, Entry> m_entries;
    };

    // Decodes an XML/XHTML byte buffer. EPUBs in the wild use UTF-8 most of
    // the time, but Chinese books are often GB18030/GBK. Try strict UTF-8
    // first and fall back to GB18030 (a superset of GBK and GB2312).
    std::wstring DecodeUtf8(const std::vector<unsigned char>& bytes)
    {
        if (bytes.empty())
        {
            return {};
        }
        const char* data = reinterpret_cast<const char*>(bytes.data());
        int length = static_cast<int>(bytes.size());
        if (length >= 3 && static_cast<unsigned char>(data[0]) == 0xEF &&
            static_cast<unsigned char>(data[1]) == 0xBB &&
            static_cast<unsigned char>(data[2]) == 0xBF)
        {
            data += 3;
            length -= 3;
        }

        for (const UINT codepage : std::vector<UINT>{ CP_UTF8, 936u })
        {
            const DWORD flags = codepage == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0;
            const int wide = MultiByteToWideChar(codepage, flags, data, length, nullptr, 0);
            if (wide <= 0)
            {
                continue;
            }
            std::wstring result(static_cast<size_t>(wide), L'\0');
            if (MultiByteToWideChar(codepage, flags, data, length, result.data(), wide) > 0)
            {
                return result;
            }
        }
        return {};
    }

    // Finds the value of an attribute in a tag string.
    std::wstring AttributeValue(const std::wstring& tag, const std::wstring& name)
    {
        const std::wstring needle = name + L"=";
        const size_t pos = tag.find(needle);
        if (pos == std::wstring::npos)
        {
            return {};
        }
        size_t start = pos + needle.size();
        while (start < tag.size() && (tag[start] == L' ' || tag[start] == L'\t'))
        {
            ++start;
        }
        if (start >= tag.size() || (tag[start] != L'"' && tag[start] != L'\''))
        {
            return {};
        }
        const wchar_t quote = tag[start++];
        const size_t end = tag.find(quote, start);
        return end == std::wstring::npos ? std::wstring{} : tag.substr(start, end - start);
    }

    std::wstring ElementText(const std::wstring& xml, const std::wstring& tag)
    {
        const size_t begin = xml.find(L"<" + tag);
        if (begin == std::wstring::npos)
        {
            return {};
        }
        const size_t content = xml.find(L'>', begin);
        const size_t end = xml.find(L"</" + tag + L">", content + 1);
        if (content == std::wstring::npos || end == std::wstring::npos)
        {
            return {};
        }
        return xml.substr(content + 1, end - content - 1);
    }

    std::wstring NormalizeEntryPath(std::wstring path)
    {
        std::replace(path.begin(), path.end(), L'/', L'\\');
        const size_t fragment = path.find_first_of(L"#?");
        if (fragment != std::wstring::npos)
        {
            path.erase(fragment);
        }
        return path;
    }

    // Joins a base directory (inside the archive, backslash separated) with a
    // relative href, collapsing "." and ".." components.
    std::wstring ResolveArchivePath(const std::wstring& base_dir, const std::wstring& href)
    {
        std::wstring combined = base_dir.empty() ? href : base_dir + L"\\" + href;
        std::replace(combined.begin(), combined.end(), L'/', L'\\');

        std::vector<std::wstring> parts;
        size_t start = 0;
        while (start <= combined.size())
        {
            const size_t end = combined.find(L'\\', start);
            const std::wstring part = combined.substr(
                start, end == std::wstring::npos ? std::wstring::npos : end - start);
            if (part == L"..")
            {
                if (!parts.empty()) parts.pop_back();
            }
            else if (!part.empty() && part != L".")
            {
                parts.push_back(part);
            }
            if (end == std::wstring::npos) break;
            start = end + 1;
        }

        std::wstring result;
        for (const auto& part : parts)
        {
            if (!result.empty()) result += L"\\";
            result += part;
        }
        return result;
    }

    void WriteEntry(const std::filesystem::path& root,
                    const std::wstring& entry_name,
                    const std::vector<unsigned char>& data)
    {
        const std::filesystem::path target = root / entry_name;
        std::error_code ec;
        std::filesystem::create_directories(target.parent_path(), ec);
        std::ofstream out(target, std::ios::binary);
        if (out)
        {
            out.write(reinterpret_cast<const char*>(data.data()), data.size());
        }
    }
}

// Extracts one spine document and the resources it references.
static void ExtractOne(ZipReader& zip, const std::filesystem::path& root,
                       const std::wstring& chapter,
                       std::unordered_set<std::wstring>& extracted_resources,
                       std::vector<unsigned char>& data)
{
    if (!zip.Read(chapter, data))
    {
        return;
    }
    WriteEntry(root, chapter, data);
    const std::wstring html = DecodeUtf8(data);
    const std::wstring chapter_dir = chapter.substr(0, chapter.rfind(L'\\'));

    const auto extract_refs = [&](const wchar_t* attribute) {
        const std::wstring needle = std::wstring(attribute) + L"=\"";
        size_t p = 0;
        while ((p = html.find(needle, p)) != std::wstring::npos)
        {
            const size_t vs = p + needle.size();
            const size_t ve = html.find(L'"', vs);
            if (ve == std::wstring::npos) break;
            const std::wstring ref = html.substr(vs, ve - vs);
            if (!ref.empty() && ref[0] != L'#' &&
                !ref.starts_with(L"http:") && !ref.starts_with(L"https:") &&
                !ref.starts_with(L"data:"))
            {
                const std::wstring resolved = ResolveArchivePath(chapter_dir, ref);
                if (extracted_resources.insert(resolved).second && zip.Contains(resolved))
                {
                    std::vector<unsigned char> resource;
                    if (zip.Read(resolved, resource))
                    {
                        WriteEntry(root, resolved, resource);
                    }
                }
            }
            p = ve;
        }
    };
    extract_refs(L"src");
    extract_refs(L"href");
}

bool EpubDocument::Open(const std::filesystem::path& epub_path)
{
    Close();
    m_epub_path = epub_path;

    wchar_t temp_base[MAX_PATH]{};
    if (!GetTempPathW(MAX_PATH, temp_base))
    {
        return false;
    }
    m_root = std::filesystem::path(temp_base) / L"Peek2" /
        (std::to_wstring(std::hash<std::wstring>{}(epub_path.wstring())) + L"_" +
         std::to_wstring(GetTickCount64()));
    std::error_code ec;
    std::filesystem::create_directories(m_root, ec);
    if (ec)
    {
        return false;
    }

    ZipReader zip;
    if (!zip.Open(epub_path))
    {
        return false;
    }

    std::vector<unsigned char> data;
    if (!zip.Read(L"META-INF\\container.xml", data))
    {
        return false;
    }
    const std::wstring container_xml = DecodeUtf8(data);
    const size_t rootfile = container_xml.find(L"<rootfile");
    if (rootfile == std::wstring::npos)
    {
        return false;
    }
    const size_t tag_end = container_xml.find(L"/>", rootfile);
    const std::wstring opf_name = NormalizeEntryPath(
        AttributeValue(container_xml.substr(rootfile, tag_end - rootfile), L"full-path"));
    if (opf_name.empty())
    {
        return false;
    }

    if (!zip.Read(opf_name, data))
    {
        return false;
    }
    const std::wstring opf = DecodeUtf8(data);
    m_title = ElementText(opf, L"dc:title");
    if (m_title.empty())
    {
        m_title = epub_path.stem().wstring();
    }

    // Map manifest id -> href and record the full spine reading order.
    std::vector<std::pair<std::wstring, std::wstring>> manifest;
    size_t pos = 0;
    while ((pos = opf.find(L"<item", pos)) != std::wstring::npos)
    {
        const size_t end = opf.find(L'>', pos);
        if (end == std::wstring::npos) break;
        const std::wstring tag = opf.substr(pos, end - pos + 1);
        const std::wstring id = AttributeValue(tag, L"id");
        const std::wstring href = AttributeValue(tag, L"href");
        if (!id.empty() && !href.empty())
        {
            manifest.emplace_back(id, href);
        }
        pos = end + 1;
    }

    const size_t slash = opf_name.rfind(L'\\');
    const std::wstring opf_dir =
        slash == std::wstring::npos ? std::wstring{} : opf_name.substr(0, slash);
    pos = 0;
    while ((pos = opf.find(L"<itemref", pos)) != std::wstring::npos)
    {
        const size_t end = opf.find(L'>', pos);
        if (end == std::wstring::npos) break;
        const std::wstring idref = AttributeValue(opf.substr(pos, end - pos + 1), L"idref");
        for (const auto& entry : manifest)
        {
            if (entry.first == idref)
            {
                const std::wstring chapter = ResolveArchivePath(opf_dir, entry.second);
                if (zip.Contains(chapter))
                {
                    m_spine.push_back(chapter);
                }
                break;
            }
        }
        pos = end + 1;
    }
    if (m_spine.empty())
    {
        return false;
    }

    // Determine the cover image from OPF metadata. Many books declare a
    // <meta name="cover" content="id"> pointing to an image that is not the
    // first spine document, so the first page must be synthesised.
    std::wstring cover_id;
    pos = 0;
    while ((pos = opf.find(L"<meta", pos)) != std::wstring::npos)
    {
        const size_t end = opf.find(L'>', pos);
        if (end == std::wstring::npos) break;
        const std::wstring tag = opf.substr(pos, end - pos + 1);
        const std::wstring name = AttributeValue(tag, L"name");
        if (name == L"cover")
        {
            cover_id = AttributeValue(tag, L"content");
            break;
        }
        pos = end + 1;
    }
    std::wstring cover_image;
    if (!cover_id.empty())
    {
        for (const auto& entry : manifest)
        {
            if (entry.first == cover_id)
            {
                cover_image = ResolveArchivePath(opf_dir, entry.second);
                break;
            }
        }
    }

    // Extract only the first (cover) chapter so the preview appears fast.
    std::vector<unsigned char> chapter_data;
    ExtractOne(zip, m_root, m_spine[0], m_extracted_resources, chapter_data);

    // Always synthesise a simple <img> cover page from the OPF-declared
    // cover image. Many books' first spine document wraps the same image in
    // an SVG with preserveAspectRatio="none", which stretches it blurry in
    // the reader. Our plain <img> page keeps the aspect ratio correct.
    if (!cover_image.empty() && zip.Contains(cover_image))
    {
        // Extract the image and create a cover page that references it.
        std::vector<unsigned char> image_data;
        if (zip.Read(cover_image, image_data))
        {
            WriteEntry(m_root, cover_image, image_data);
            const std::wstring cover_page = L"__peek_cover.xhtml";
            std::wstring img_rel = cover_image;
            std::replace(img_rel.begin(), img_rel.end(), L'\\', L'/');
            const std::wstring cover_html =
                L"<?xml version=\"1.0\" encoding=\"utf-8\"?>"
                L"<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>Cover</title>"
                L"<style>html,body{margin:0;padding:0;height:100%}img{max-width:100%;max-height:100%;"
                L"display:block;margin:auto}</style></head><body><img src=\"" + img_rel +
                L"\"/></body></html>";
            // Convert to UTF-8 bytes: writing wchar_t directly would produce
            // UTF-16 while the XML declaration says utf-8.
            const int utf8_len = WideCharToMultiByte(CP_UTF8, 0, cover_html.data(),
                static_cast<int>(cover_html.size()), nullptr, 0, nullptr, nullptr);
            std::string cover_utf8(static_cast<size_t>(utf8_len), '\0');
            WideCharToMultiByte(CP_UTF8, 0, cover_html.data(),
                static_cast<int>(cover_html.size()), cover_utf8.data(), utf8_len, nullptr, nullptr);
            std::vector<unsigned char> cover_bytes(cover_utf8.begin(), cover_utf8.end());
            WriteEntry(m_root, cover_page, cover_bytes);
            m_spine.insert(m_spine.begin(), cover_page);
            m_cover_inserted = true;
            m_chapter_index[cover_page] = 0;
            m_chapters.push_back(m_root / cover_page);
        }
    }

    if (m_chapters.empty() && !chapter_data.empty())
    {
        m_chapter_index[m_spine[0]] = 0;
        m_chapters.push_back(m_root / m_spine[0]);
    }

    // Extract the preview window's worth of chapters up front so the reader
    // can be built and navigated in a single pass. Staging these via dozens
    // of asynchronous ExecuteScript calls after navigation was fragile and
    // crashed WebView2's renderer. For real books this costs only ~16ms.
    LoadMore(40);
    return !m_chapters.empty();
}

size_t EpubDocument::LoadMore(size_t chapter_count)
{
    // Already have everything requested.
    if (m_chapters.size() >= chapter_count || m_chapters.size() >= m_spine.size())
    {
        return m_chapters.size();
    }

    ZipReader zip;
    if (!zip.Open(m_epub_path))
    {
        return m_chapters.size();
    }

    std::vector<unsigned char> chapter_data;
    for (size_t i = m_chapters.size(); i < chapter_count && i < m_spine.size(); ++i)
    {
        // A synthesised cover occupies index 0 in both m_spine and m_chapters;
        // actual book chapters follow it, so no extra shift is needed here.
        const std::wstring& chapter = m_spine[i];
        ExtractOne(zip, m_root, chapter, m_extracted_resources, chapter_data);
        if (!chapter_data.empty())
        {
            m_chapter_index[chapter] = static_cast<int>(m_chapters.size());
            m_chapters.push_back(m_root / chapter);
        }
    }
    return m_chapters.size();
}

int EpubDocument::LoadChapterByName(const std::wstring& chapter_name)
{
    std::wstring key = chapter_name;
    std::replace(key.begin(), key.end(), L'/', L'\\');

    // Already extracted?
    const int existing = ChapterIndex(key);
    if (existing >= 0)
    {
        return existing;
    }

    // Find its position in the spine.
    size_t spine_index = 0;
    for (; spine_index < m_spine.size(); ++spine_index)
    {
        if (m_spine[spine_index] == key)
        {
            break;
        }
    }
    if (spine_index >= m_spine.size())
    {
        return -1;
    }

    ZipReader zip;
    if (!zip.Open(m_epub_path))
    {
        return -1;
    }
    std::vector<unsigned char> chapter_data;
    ExtractOne(zip, m_root, m_spine[spine_index], m_extracted_resources, chapter_data);
    if (chapter_data.empty())
    {
        return -1;
    }

    // Chapters are always appended in spine order; fill any gaps so indices
    // stay aligned with the spine (placeholder paths for gaps).
    while (m_chapters.size() < spine_index)
    {
        m_chapters.push_back({});
    }
    if (m_chapters.size() == spine_index)
    {
        m_chapter_index[key] = static_cast<int>(m_chapters.size());
        m_chapters.push_back(m_root / key);
    }
    else
    {
        m_chapter_index[key] = static_cast<int>(spine_index);
        m_chapters[spine_index] = m_root / key;
    }
    return static_cast<int>(spine_index);
}

std::wstring EpubDocument::SpineName(size_t index) const
{
    return index < m_spine.size() ? m_spine[index] : std::wstring{};
}

std::wstring EpubDocument::ChapterDir(size_t index) const
{
    if (index >= m_spine.size()) return {};
    const std::wstring& chapter = m_spine[index];
    const size_t slash = chapter.rfind(L'\\');
    return slash == std::wstring::npos ? std::wstring{} : chapter.substr(0, slash);
}

int EpubDocument::ChapterIndex(const std::wstring& file_name) const
{
    // file_name is an archive-relative path using backslashes.
    std::wstring key = file_name;
    std::replace(key.begin(), key.end(), L'/', L'\\');
    const auto it = m_chapter_index.find(key);
    return it == m_chapter_index.end() ? -1 : it->second;
}

void EpubDocument::Close()
{
    if (!m_root.empty())
    {
        std::error_code ec;
        std::filesystem::remove_all(m_root, ec);
        m_root.clear();
    }
    m_chapters.clear();
    m_chapter_index.clear();
    m_spine.clear();
    m_extracted_resources.clear();
    m_cover_inserted = false;
    m_epub_path.clear();
    m_title.clear();
}
