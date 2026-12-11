#pragma once

#include "IPreviewer.h"
#include "EmlParser.h"

#include <cstddef>
#include <string>
#include <vector>

// Draws a .eml directly into the preview surface: header fields, a selectable
// text body with inline images, and a native attachment bar with save buttons.
class EmlPreviewer final : public IPreviewer
{
public:
    struct LogicalLine
    {
        std::wstring text;
        std::wstring image;
    };

    struct VisualLine
    {
        size_t logical = 0;
        size_t text_start = 0;
        std::wstring text;
        std::wstring image;
        RECT rect{};
        // The size the image is actually drawn at, scaled uniformly in Layout
        // so that a large image keeps its aspect ratio.
        int draw_width = 0;
        int draw_height = 0;
    };

    static bool IsSupported(const FileItem& item);

    ~EmlPreviewer() override;

    bool Load(const FileItem& item) override;
    SIZE PreferredSize() const override { return { 1000, 700 }; }

    void Paint(HDC dc, const RECT& client) override;
    void SetHostWindow(HWND window) override;
    void SetFont(const std::wstring& family, int size) override;

    bool Scroll(int steps, POINT cursor) override;
    bool OnVScroll(UINT code, int position) override;
    bool ScrollMetrics(int& position, int& page, int& maximum) const override;
    bool OnPointerDown(POINT point) override;
    void OnPointerMove(POINT point) override;
    void OnPointerUp() override;
    bool CopySelection() override;
    bool OnContextMenu(POINT point) override;

private:
    bool OpenOne(size_t index);
    bool SaveOne(size_t index);
    bool SaveAll();
    bool HitAttachmentLink(POINT point, size_t& index) const;
    // Clicking an inline image opens the original file in the system viewer,
    // where it can be zoomed to its real size.
    bool OpenImageAt(POINT point);
    HFONT MakeFont(UINT dpi, int weight) const;
    void ReleaseImages();
    void BuildLines(const RECT& client, HDC dc, UINT dpi);
    void Layout(const RECT& client, UINT dpi, HDC dc);
    void ClampScroll();
    size_t HitTest(HDC dc, POINT point) const;

    eml::Message m_message;
    std::wstring m_size_text;
    std::wstring m_path;
    std::wstring m_body;
    std::wstring m_font_family;
    int m_font_size = 14;
    HWND m_owner = nullptr;

    std::vector<LogicalLine> m_lines;
    std::vector<VisualLine> m_visual_lines;
    std::wstring m_all_text;
    std::wstring m_selection;
    bool m_selecting = false;
    size_t m_anchor = 0;
    size_t m_focus = 0;

    int m_scroll = 0;
    int m_content_height = 0;
    int m_view_height = 0;
    RECT m_body_rect{};
    bool m_has_scrollbar = false;
    // One rectangle per visible attachment, laid out left to right as links.
    std::vector<RECT> m_link_rects;
    std::vector<size_t> m_attachment_indices;
    std::vector<std::wstring> m_temp_images;
};
