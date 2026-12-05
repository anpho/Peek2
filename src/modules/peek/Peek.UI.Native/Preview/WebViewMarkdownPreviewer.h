#pragma once

#include "IPreviewer.h"

#include <atlbase.h>

#include <filesystem>
#include <string>

#include <WebView2.h>

// Renders Markdown and HTML documents with the WebView2 runtime. When the
// runtime is not installed Load() fails, so PreviewHost falls back to the
// built-in HtmlPreviewer.
class WebViewMarkdownPreviewer final : public IPreviewer
{
public:
    static bool IsSupported(const FileItem& item);

    ~WebViewMarkdownPreviewer() override;

    bool Load(const FileItem& item) override;
    SIZE PreferredSize() const override { return { 1000, 700 }; }

    bool RequiresHost() const override { return true; }
    HWND CreateHost(HWND parent, const RECT& bounds) override;
    void ResizeHost(const RECT& bounds) override;
    void DestroyHost() override;

    bool Scroll(int steps, POINT cursor) override;
    bool Zoom(int steps, POINT cursor) override;
    bool ResetZoom() override;

private:
    bool CreateWebView(HWND parent, const RECT& bounds);
    void Navigate();
    void UpdateZoom();

    FileItem m_item;
    HWND m_parent = nullptr;
    HWND m_host = nullptr;
    std::wstring m_page;
    std::filesystem::path m_base;
    int m_zoom_percent = 100;
    float m_zoom_factor = 1.0f;

    CComPtr<ICoreWebView2Environment> m_environment;
    CComPtr<ICoreWebView2Controller> m_controller;
    CComPtr<ICoreWebView2> m_webview;
};
