#pragma once

#include "IPreviewer.h"
#include "EpubParser.h"

#include <atlbase.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <string>

#include <WebView2.h>

struct EpubWebViewState;

// Renders .epub books with WebView2. The archive is extracted to a temporary
// folder, its OPF spine determines the reading order, and the chapters are
// laid out in CSS columns so that PageUp/PageDown turn discrete pages. The
// view shows one page at a time or two pages side by side.
class EpubPreviewer final : public IPreviewer
{
public:
    static bool IsSupported(const FileItem& item);

    ~EpubPreviewer() override;

    bool Load(const FileItem& item) override;
    void SetFont(const std::wstring& family, int size) override;
    SIZE PreferredSize() const override { return { 794, 1123 }; } // A4 portrait @96dpi

    // Keep the window at A4 portrait proportions while fitting the available area.
    SIZE FitToArea(SIZE available) const override;

    bool RequiresHost() const override { return true; }
    HWND CreateHost(HWND parent, const RECT& bounds) override;
    void ResizeHost(const RECT& bounds) override;
    void DestroyHost() override;

    bool Scroll(int steps, POINT cursor) override;
    bool Zoom(int steps, POINT cursor) override;
    bool ResetZoom() override;

private:
    void UpdateLayout();
    void UpdateZoom();
    void LoadMoreAndRefresh();
    void HandleNavigate(const std::wstring& uri);
    bool LoadSvg(const FileItem& item);

    FileItem m_item;
    HWND m_parent = nullptr;
    HWND m_host = nullptr;
    std::wstring m_font_family;
    std::wstring m_pending_page;
    std::function<void(int)> m_xbutton_handler;
    std::function<void()> m_deferred_load;
    std::function<void(const std::wstring&)> m_navigate_handler;
    int m_font_size = 15;
    int m_zoom_percent = 100;

    bool m_is_svg = false;
    bool m_two_page = false;
    int m_page = 0;
    int m_page_count = 1;

    std::unique_ptr<class EpubDocument> m_document;
    std::shared_ptr<bool> m_alive;
    std::shared_ptr<EpubWebViewState> m_session;
};
