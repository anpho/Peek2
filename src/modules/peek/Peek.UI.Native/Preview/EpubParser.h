#pragma once

#include <filesystem>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Extracts an epub (a ZIP container) into a temporary folder and reads its
// OPF spine to obtain the reading order of the XHTML documents.
class EpubDocument
{
public:
    // Extracts the epub into a private temporary directory and resolves the
    // chapter list. Returns false on a malformed or unreadable container.
    // Opens the archive and extracts only the first (cover) chapter so the
    // preview can appear quickly. Returns false on a malformed container.
    bool Open(const std::filesystem::path& epub_path);

    // Extracts up to chapter_count spine documents (plus their resources).
    // Called after Open() to fill in the rest in the background. Returns the
    // total number of chapters now available.
    size_t LoadMore(size_t chapter_count);

    // Total number of documents declared in the spine (may exceed what is
    // currently extracted).
    size_t SpineSize() const { return m_spine.size(); }

    // Extracts a single chapter by its archive-relative name (with '/' or '\'),
    // appends it to the chapter list, and returns its index, or -1 if unknown.
    int LoadChapterByName(const std::wstring& chapter_name);

    // Archive-relative directory (backslashes) for the chapter at index,
    // used to resolve relative resource URLs when injecting into the DOM.
    std::wstring ChapterDir(size_t index) const;

    // Archive-relative name (backslashes) of the spine document at index.
    std::wstring SpineName(size_t index) const;

    // The extracted folder. WebView2 maps it as the virtual host root so
    // relative images and styles inside chapters resolve correctly.
    const std::filesystem::path& Root() const { return m_root; }

    // Absolute paths (inside Root) of the spine documents in reading order.
    const std::vector<std::filesystem::path>& Chapters() const { return m_chapters; }

    // The title declared in the OPF metadata, or the file name when absent.
    const std::wstring& Title() const { return m_title; }

    // Maps a chapter file name (e.g. "part0002.xhtml") to its index in the
    // spine. Returns -1 when the name is not one of the previewed chapters.
    // Used to turn internal <a href> links into page jumps.
    int ChapterIndex(const std::wstring& file_name) const;

    void Close();

private:
    std::filesystem::path m_root;
    std::filesystem::path m_epub_path;
    std::vector<std::wstring> m_spine; // archive-relative chapter paths in reading order
    std::unordered_set<std::wstring> m_extracted_resources;
    bool m_cover_inserted = false;
    std::vector<std::filesystem::path> m_chapters;
    std::wstring m_title;
    std::unordered_map<std::wstring, int> m_chapter_index;
};
