#pragma once

#include "IPreviewer.h"

class PreviewHandlerHostWindow;

// Hosts a registered shell preview handler (the same handlers Explorer uses) inside
// Peek's preview area. Handlers are activated out-of-process in prevhost.exe through
// CLSCTX_LOCAL_SERVER and initialized with a stream, shell item, or file path.
class ShellPreviewHandlerPreviewer : public IPreviewer
{
public:
    ShellPreviewHandlerPreviewer();
    ~ShellPreviewHandlerPreviewer() override;

    static bool IsSupported(const FileItem& item);

    // Releases the cached class factories (and their LockServer holds) so the
    // surrogate processes can shut down when Peek exits.
    static void ReleaseCachedFactories();

    bool Load(const FileItem& item) override;
    SIZE PreferredSize() const override;
    bool RequiresHost() const override { return true; }
    HWND CreateHost(HWND parent, const RECT& bounds) override;
    void ResizeHost(const RECT& bounds) override;
    void DestroyHost() override;
    void SetFocusToPreview() override;
    bool Zoom(int steps, POINT cursor) override;

private:
    bool CreateHandler(const FileItem& item);

    CComPtr<IPreviewHandler> m_handler;
    CComPtr<IClassFactory> m_factory;
    CComPtr<IObjectWithSite> m_site;
    CComPtr<IStream> m_stream;
    CComPtr<IShellItem> m_shell_item;

    std::unique_ptr<PreviewHandlerHostWindow> m_host_window;
    HWND m_host = nullptr;
    HWND m_parent = nullptr;
    bool m_preview_started = false;
};
