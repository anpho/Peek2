#pragma once

#include "IPreviewer.h"

#include <atlbase.h>

#include <filesystem>
#include <memory>
#include <string>

#include <WebView2.h>

struct WebViewSessionState;

// Renders Markdown and HTML documents with the WebView2 runtime. When the
// runtime is not installed Load() fails, so PreviewHost falls back to the
// built-in HtmlPreviewer.
class WebViewMarkdownPreviewer final : public IPreviewer
{
public:
    static bool IsSupported(const FileItem& item);

    ~WebViewMarkdownPreviewer() override;

    bool Load(const FileItem& item) override;
    void SetFont(const std::wstring& family, int size) override;
    void SetHighlightTheme(int theme) { m_highlight_theme = theme; }
    SIZE PreferredSize() const override { return { 1000, 700 }; }

    bool RequiresHost() const override { return true; }
    HWND CreateHost(HWND parent, const RECT& bounds) override;
    void ResizeHost(const RECT& bounds) override;
    void DestroyHost() override;

    bool Scroll(int steps, POINT cursor) override;
    bool Zoom(int steps, POINT cursor) override;
    bool ResetZoom() override;

private:
    void UpdateZoom();

    FileItem m_item;
    HWND m_parent = nullptr;
    HWND m_host = nullptr;
    std::wstring m_page;
    std::wstring m_font_family;
    int m_font_size = 15;
    int m_highlight_theme = 0;
    std::filesystem::path m_base;
    int m_zoom_percent = 100;
    float m_zoom_factor = 1.0f;

    std::shared_ptr<bool> m_alive;
    std::shared_ptr<WebViewSessionState> m_session;
};
