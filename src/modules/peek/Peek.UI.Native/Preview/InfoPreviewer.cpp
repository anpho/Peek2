#include "pch.h"
#include "InfoPreviewer.h"
#include "FileTypeDetector.h"

#include <array>
#include <fstream>
#include <functional>
#include <sstream>

namespace
{
    // Report progress every N files. Batching keeps the message queue from
    // filling up on a folder with hundreds of thousands of entries.
    constexpr unsigned long long kProgressBatchSize = 64;

    std::wstring HexHeaderLine(const std::vector<uint8_t>& bytes, size_t row)
    {
        wchar_t offset[32]{};
        swprintf_s(offset, L"%08zX  ", row * 16);

        std::wstring line = offset;
        for (size_t i = 0; i < 16; ++i)
        {
            const size_t index = row * 16 + i;
            if (index < bytes.size())
            {
                wchar_t value[8]{};
                swprintf_s(value, L"%02X ", bytes[index]);
                line += value;
            }
            else
            {
                line += L"   ";
            }

            if (i == 7)
            {
                line += L' ';
            }
        }

        line += L" |";
        for (size_t i = 0; i < 16; ++i)
        {
            const size_t index = row * 16 + i;
            if (index >= bytes.size())
            {
                line += L' ';
                continue;
            }

            const uint8_t value = bytes[index];
            line += (value >= 0x20 && value <= 0x7E) ? static_cast<wchar_t>(value) : L'.';
        }
        line += L'|';
        return line;
    }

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

    // Creates a font of the interface. The height is given at 96dpi and is turned into
    // the resolution of the screen the preview is shown on.
    HFONT CreateUiFont(UINT dpi, int height, int weight, const wchar_t* face)
    {
        return CreateFontW(-MulDiv(height, static_cast<int>(dpi), 96),
                           0,
                           0,
                           0,
                           weight,
                           FALSE,
                           FALSE,
                           FALSE,
                           DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS,
                           CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY,
                           DEFAULT_PITCH | FF_DONTCARE,
                           face);
    }

    std::wstring FormatFileTime(const FILETIME& file_time)
    {
        FILETIME local{};
        if (!FileTimeToLocalFileTime(&file_time, &local))
        {
            return {};
        }

        SYSTEMTIME system_time{};
        if (!FileTimeToSystemTime(&local, &system_time))
        {
            return {};
        }

        wchar_t buffer[128]{};
        swprintf_s(buffer,
                   L"%04u-%02u-%02u %02u:%02u",
                   system_time.wYear,
                   system_time.wMonth,
                   system_time.wDay,
                   system_time.wHour,
                   system_time.wMinute);
        return buffer;
    }
}

// Counts files and sums their logical sizes under a directory. Iterating with
// std::filesystem::recursive_directory_iterator keeps handles scoped per entry;
// access failures on individual files are skipped rather than aborting the scan.
// The progress callback is invoked periodically so the UI can update while the
// scan is still running on a large tree.
void ScanFolder(const std::filesystem::path& root,
                unsigned int generation,
                const std::atomic<unsigned int>& stats_generation,
                const std::function<void(unsigned long long, unsigned long long)>& on_progress,
                unsigned long long& out_count,
                unsigned long long& out_bytes,
                bool& out_failed)
{
    out_count = 0;
    out_bytes = 0;
    out_failed = false;

    std::error_code ec;
    std::filesystem::recursive_directory_iterator it(root, ec);
    const std::filesystem::recursive_directory_iterator end;

    unsigned long long next_report = kProgressBatchSize;
    for (; !ec && it != end; it.increment(ec))
    {
        // A newer preview has taken over; abandon this scan.
        if (generation != stats_generation.load())
        {
            return;
        }

        if (it->is_directory(ec))
        {
            ec.clear();
            continue;
        }

        const auto size = it->file_size(ec);
        if (!ec)
        {
            ++out_count;
            out_bytes += size;
            if (out_count >= next_report)
            {
                on_progress(out_count, out_bytes);
                next_report = out_count + kProgressBatchSize;
            }
        }
        ec.clear();
    }

    if (ec)
    {
        out_failed = true;
    }
    on_progress(out_count, out_bytes);
}

InfoPreviewer::InfoPreviewer(StringId message) :
    m_message(message)
{
}

InfoPreviewer::~InfoPreviewer()
{
    StopStats();
    ReleaseIcon();
}

void InfoPreviewer::StopStats()
{
    // Detach the notification target first: a worker that is still running must
    // not post into a window handle that Windows may already have reused.
    m_notify_hwnd = nullptr;
    ++m_stats_generation;

    if (m_stats_thread.joinable())
    {
        m_stats_thread.join();
    }
}

void InfoPreviewer::StartFolderStats()
{
    const unsigned int generation = m_stats_generation.load();
    m_file_count = 0;
    m_total_bytes = 0;
    m_stats_failed = false;
    m_stats_done = false;

    const std::filesystem::path root = m_item.path;
    m_stats_thread = std::thread([this, root, generation]() {
        auto publish = [this](unsigned long long count, unsigned long long bytes) {
            m_file_count.store(count);
            m_total_bytes.store(bytes);

            const HWND window = m_notify_hwnd.load();
            if (window && ::IsWindow(window))
            {
                ::PostMessageW(window, PreviewRenderCompletedMessage(), 0, 0);
            }
        };

        unsigned long long count = 0;
        unsigned long long bytes = 0;
        bool failed = false;
        ScanFolder(root, generation, m_stats_generation, publish, count, bytes, failed);

        m_stats_failed.store(failed);
        m_stats_done.store(true);
        // The final publish above already posted a refresh; nothing extra needed.
    });
}

void InfoPreviewer::SetHostWindow(HWND window)
{
    m_notify_hwnd = window;
}

void InfoPreviewer::OnRenderCompleted()
{
    // Progress is read directly from the atomics in Paint(). The host invalidates
    // the surface after this call, so no explicit repaint is needed here.
}

bool InfoPreviewer::Load(const FileItem& item)
{
    StopStats();
    ReleaseIcon();
    m_item = item;
    m_size_text.clear();
    m_modified_text.clear();
    m_type_text.clear();
    m_mime_text.clear();
    m_encoding_text.clear();
    m_detection_text.clear();
    m_show_binary_header = false;
    m_binary_header.clear();

    if (item.is_folder)
    {
        if (m_message == StringId::PreviewUnavailable)
        {
            m_message = StringId::FolderPreview;
        }
        StartFolderStats();
    }
    else
    {
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (GetFileAttributesExW(item.path.c_str(), GetFileExInfoStandard, &data))
        {
            const unsigned long long size =
                (static_cast<unsigned long long>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
            m_size_text = FormatBytes(size);
            m_modified_text = FormatFileTime(data.ftLastWriteTime);
        }

        const auto detected = preview::Detect(item.path);
        if (!detected.type_name.empty())
        {
            m_type_text = i18n::Format(StringId::TypeFormat, detected.type_name);
        }
        if (!detected.mime.empty())
        {
            m_mime_text = i18n::Format(StringId::MimeFormat, detected.mime);
        }
        if (!detected.encoding.empty())
        {
            m_encoding_text = i18n::Format(StringId::EncodingFormat, detected.encoding);
        }
        if (!detected.detection.empty() && detected.detection != L"Binary data")
        {
            m_detection_text = i18n::Format(StringId::DetectedFormat, detected.detection);
        }

        if (detected.detection == L"Binary data")
        {
            m_show_binary_header = true;
            std::ifstream input(item.path, std::ios::binary);
            if (input)
            {
                std::array<char, 64> buffer{};
                input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
                const auto read = static_cast<size_t>(input.gcount());
                m_binary_header.assign(reinterpret_cast<const uint8_t*>(buffer.data()),
                                       reinterpret_cast<const uint8_t*>(buffer.data()) + read);
            }
        }
    }

    SHFILEINFOW info{};
    const DWORD flags = SHGFI_ICON | SHGFI_LARGEICON | (item.is_folder ? 0 : SHGFI_USEFILEATTRIBUTES);
    if (SHGetFileInfoW(item.path.c_str(), item.is_folder ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL, &info, sizeof(info), flags))
    {
        m_icon = info.hIcon;
    }

    return true;
}

SIZE InfoPreviewer::PreferredSize() const
{
    return { 960, 600 };
}

void InfoPreviewer::DrawBinaryHeader(HDC dc, const RECT& client, UINT dpi, int top) const
{
    if (!m_show_binary_header || m_binary_header.empty())
    {
        return;
    }

    const auto scale = [dpi](int value) { return MulDiv(value, static_cast<int>(dpi), 96); };
    const int padding = scale(32);
    const int inner = scale(14);
    const int title_height = scale(20);
    const int line_height = scale(21);
    const int gap = scale(8);
    const size_t rows = std::min<size_t>(4, (m_binary_header.size() + 15) / 16);

    const int left = client.left + padding;
    const int right = client.right - padding;
    const int panel_top = top + scale(10);
    const int panel_bottom = panel_top + inner * 2 + title_height + gap +
                             static_cast<int>(rows) * line_height + gap + title_height;

    HBRUSH panel = CreateSolidBrush(RGB(248, 248, 250));
    if (panel)
    {
        RECT panel_rect{ left, panel_top, right, panel_bottom };
        FillRect(dc, &panel_rect, panel);
        DeleteObject(panel);
    }

    HPEN border = CreatePen(PS_SOLID, 1, RGB(220, 220, 226));
    const HGDIOBJ old_pen = SelectObject(dc, border);
    const HGDIOBJ old_brush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    RoundRect(dc, left, panel_top, right, panel_bottom, scale(6), scale(6));
    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
    if (border)
    {
        DeleteObject(border);
    }

    HFONT title_font = CreateUiFont(dpi, 12, FW_SEMIBOLD, L"Segoe UI");
    const HGDIOBJ previous = SelectObject(dc, title_font);
    SetTextColor(dc, RGB(70, 70, 78));
    RECT title{ left + inner, panel_top + inner, right - inner, panel_top + inner + title_height };
    const std::wstring& heading = i18n::Get(StringId::FileHeaderInfo);
    DrawTextW(dc, heading.c_str(), -1, &title, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);

    HFONT mono = CreateUiFont(dpi, 11, FW_NORMAL, L"Consolas");
    SelectObject(dc, mono);
    SetTextColor(dc, RGB(45, 45, 52));

    int y = title.bottom + gap;
    for (size_t row = 0; row < rows; ++row)
    {
        const std::wstring line = HexHeaderLine(m_binary_header, row);
        RECT rect{ left + inner, y, right - inner, y + line_height };
        DrawTextW(dc, line.c_str(), -1, &rect, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
        y += line_height;
    }

    SelectObject(dc, title_font);
    SetTextColor(dc, RGB(120, 120, 128));
    y += gap;
    RECT ellipsis{ left + inner, y, right - inner, y + title_height };
    DrawTextW(dc, L"…", -1, &ellipsis, DT_CENTER | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);

    SelectObject(dc, previous);
    if (mono)
    {
        DeleteObject(mono);
    }
    if (title_font)
    {
        DeleteObject(title_font);
    }
}

void InfoPreviewer::Paint(HDC dc, const RECT& client)
{
    FillRect(dc, &client, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));

    // The preview is drawn into a memory device that carries no font of its own. Without
    // one the text would be drawn with the bitmap font of the system, so the fonts of the
    // interface are created here.
    const UINT dpi = m_dpi == 0 ? 96 : m_dpi;
    // Scale lengths with MulDiv rather than an integer divide by 96. At 120 or 144 dpi
    // the latter yields 1, so the layout would not follow the already scaled fonts.
    const auto scale = [dpi](int value) { return MulDiv(value, static_cast<int>(dpi), 96); };

    HFONT title_font = CreateUiFont(dpi, 20, FW_SEMIBOLD, L"Segoe UI");
    HFONT body_font = CreateUiFont(dpi, 14, FW_NORMAL, L"Segoe UI");
    const HGDIOBJ old_font = SelectObject(dc, title_font);

    const int padding = scale(32);
    const int icon_size = scale(64);
    int text_left = client.left + padding;

    if (m_icon)
    {
        DrawIconEx(dc, text_left, client.top + padding, m_icon, icon_size, icon_size, 0, nullptr, DI_NORMAL);
        text_left += icon_size + scale(20);
    }

    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(32, 32, 32));

    RECT title{ text_left, client.top + padding, client.right - padding, client.top + padding + scale(28) };
    DrawTextW(dc, m_item.name.c_str(), -1, &title, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);

    SelectObject(dc, body_font);

    SetTextColor(dc, RGB(90, 90, 90));
    RECT message{ text_left,
                  client.top + padding + scale(34),
                  client.right - padding,
                  client.top + padding + scale(58) };
    DrawTextW(dc,
              i18n::Get(m_message).c_str(),
              -1,
              &message,
              DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);

    int line = client.top + padding + scale(72);
    const auto draw_line = [&](const std::wstring& text) {
        if (text.empty())
        {
            return;
        }
        RECT line_rect{ text_left, line, client.right - padding, line + scale(22) };
        DrawTextW(dc, text.c_str(), -1, &line_rect,
                  DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
        line += scale(26);
    };

    if (m_item.is_folder)
    {
        const bool done = m_stats_done.load();
        const bool failed = m_stats_failed.load();
        const unsigned long long count = m_file_count.load();
        const unsigned long long bytes = m_total_bytes.load();

        if (failed)
        {
            const std::wstring& text = i18n::Get(StringId::PreviewUnavailable);
            RECT line_rect{ text_left, line, client.right - padding, line + scale(22) };
            DrawTextW(dc, text.c_str(), -1, &line_rect, DT_LEFT | DT_TOP | DT_SINGLELINE);
        }
        else
        {
            // Show intermediate values while scanning; the suffix marks the
            // numbers as still growing so the user knows the scan is running.
            const std::wstring count_text = i18n::Format(
                StringId::FileCountFormat, std::to_wstring(count));
            const std::wstring size_text = i18n::Format(
                StringId::FolderSizeFormat, FormatBytes(bytes));

            RECT count_rect{ text_left, line, client.right - padding, line + scale(22) };
            DrawTextW(dc, count_text.c_str(), -1, &count_rect, DT_LEFT | DT_TOP | DT_SINGLELINE);
            line += scale(26);

            RECT size_rect{ text_left, line, client.right - padding, line + scale(22) };
            DrawTextW(dc, size_text.c_str(), -1, &size_rect, DT_LEFT | DT_TOP | DT_SINGLELINE);

            if (!done)
            {
                const std::wstring& pending = i18n::Get(StringId::FolderStatsPending);
                line += scale(26);
                RECT pending_rect{ text_left, line, client.right - padding, line + scale(22) };
                DrawTextW(dc, pending.c_str(), -1, &pending_rect, DT_LEFT | DT_TOP | DT_SINGLELINE);
            }
        }

        // A completed scan can be joined here on the UI thread; the worker has
        // already published its final values and posted the last refresh.
        if (done && m_stats_thread.joinable())
        {
            m_stats_thread.join();
        }
    }
    else
    {
        draw_line(m_type_text);
        draw_line(m_mime_text);
        draw_line(m_encoding_text);
        draw_line(m_detection_text);
        if (!m_size_text.empty())
        {
            draw_line(i18n::Format(StringId::SizeFormat, m_size_text));
        }
    }

    if (!m_modified_text.empty())
    {
        draw_line(i18n::Format(StringId::ModifiedFormat, m_modified_text));
    }

    DrawBinaryHeader(dc, client, dpi, line);

    if (!m_item.path.empty())
    {
        SetTextColor(dc, RGB(120, 120, 120));
        RECT path_rect{ client.left + padding,
                        client.bottom - padding - scale(40),
                        client.right - padding,
                        client.bottom - padding };
        DrawTextW(dc, m_item.path.c_str(), -1, &path_rect, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_END_ELLIPSIS);
    }

    SelectObject(dc, old_font);
    if (title_font)
    {
        DeleteObject(title_font);
    }

    if (body_font)
    {
        DeleteObject(body_font);
    }
}

void InfoPreviewer::ReleaseIcon()
{
    if (m_icon)
    {
        DestroyIcon(m_icon);
        m_icon = nullptr;
    }
}
