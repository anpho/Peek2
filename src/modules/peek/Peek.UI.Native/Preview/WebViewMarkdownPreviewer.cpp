#include "pch.h"
#include "WebViewMarkdownPreviewer.h"

#include "MarkdownToHtml.h"
#include "TextFile.h"
#include "common/utils/webview2.h"

namespace
{
    constexpr const wchar_t* kVirtualHost = L"peek2.local";

    bool IsMarkdown(const std::wstring& extension)
    {
        static constexpr const wchar_t* extensions[] =
            { L".md", L".markdown", L".mdown", L".mkd", L".mkdn", L".mdwn", L".mdtxt" };
        for (const auto* candidate : extensions)
        {
            if (_wcsicmp(extension.c_str(), candidate) == 0)
            {
                return true;
            }
        }
        return false;
    }

    bool IsHtml(const std::wstring& extension)
    {
        const std::wstring lower = extension;
        return lower == L".html" || lower == L".htm";
    }

    // Waits for an asynchronous WebView2 creation callback. The callback completes
    // on the UI thread, so the wait must keep pumping COM messages.
    bool WaitForCompletion(HANDLE event)
    {
        return CoWaitForMultipleHandles(0, INFINITE, 1, &event, nullptr) == S_OK;
    }

    class EnvironmentCreatedHandler : public CComObjectRootEx<CComSingleThreadModel>,
                                            public ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler
    {
    public:
        BEGIN_COM_MAP(EnvironmentCreatedHandler)
            COM_INTERFACE_ENTRY(ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler)
        END_COM_MAP()

        STDMETHOD(Invoke)(HRESULT result, ICoreWebView2Environment* environment) override
        {
            m_result = result;
            m_environment = environment;
            SetEvent(m_event);
            return S_OK;
        }

        HANDLE m_event = nullptr;
        HRESULT m_result = E_FAIL;
        CComPtr<ICoreWebView2Environment> m_environment;
    };

    class ControllerCreatedHandler : public CComObjectRootEx<CComSingleThreadModel>,
                                           public ICoreWebView2CreateCoreWebView2ControllerCompletedHandler
    {
    public:
        BEGIN_COM_MAP(ControllerCreatedHandler)
            COM_INTERFACE_ENTRY(ICoreWebView2CreateCoreWebView2ControllerCompletedHandler)
        END_COM_MAP()

        STDMETHOD(Invoke)(HRESULT result, ICoreWebView2Controller* controller) override
        {
            m_result = result;
            m_controller = controller;
            SetEvent(m_event);
            return S_OK;
        }

        HANDLE m_event = nullptr;
        HRESULT m_result = E_FAIL;
        CComPtr<ICoreWebView2Controller> m_controller;
    };

    // Minimal WTL host for the WebView2 child window.
    class WebViewHostWindow : public CWindowImpl<WebViewHostWindow>
    {
    public:
        DECLARE_WND_CLASS_EX(L"Peek.WebViewHost", CS_HREDRAW | CS_VREDRAW, COLOR_WINDOW)

        BEGIN_MSG_MAP(WebViewHostWindow)
        END_MSG_MAP()
    };
}

bool WebViewMarkdownPreviewer::IsSupported(const FileItem& item)
{
    if (item.is_folder || !webview2::IsRuntimeAvailable())
    {
        return false;
    }

    const std::wstring extension = item.path.extension().wstring();
    return IsMarkdown(extension) || IsHtml(extension);
}

WebViewMarkdownPreviewer::~WebViewMarkdownPreviewer()
{
    DestroyHost();
}

bool WebViewMarkdownPreviewer::Load(const FileItem& item)
{
    if (item.is_folder || !webview2::IsRuntimeAvailable())
    {
        return false;
    }

    const std::wstring content = preview::ReadTextFile(item.path);
    if (content.empty())
    {
        return false;
    }

    m_item = item;
    m_base = item.path.parent_path();
    m_page = IsMarkdown(item.path.extension().wstring())
                 ? markdown::ToHtml(content, item.name)
                 : content;
    m_zoom_percent = 100;
    m_zoom_factor = 1.0f;
    return true;
}

HWND WebViewMarkdownPreviewer::CreateHost(HWND parent, const RECT& bounds)
{
    if (m_host || m_page.empty())
    {
        return m_host;
    }

    if (!CreateWebView(parent, bounds))
    {
        DestroyHost();
        return nullptr;
    }

    Navigate();
    return m_host;
}

bool WebViewMarkdownPreviewer::CreateWebView(HWND parent, const RECT& bounds)
{
    m_parent = parent;

    auto host = std::make_unique<WebViewHostWindow>();
    RECT host_rect = bounds;
    if (!host->Create(parent, host_rect, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS))
    {
        return false;
    }

    HANDLE env_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE controller_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!env_event || !controller_event)
    {
        if (env_event) CloseHandle(env_event);
        if (controller_event) CloseHandle(controller_event);
        host->DestroyWindow();
        return false;
    }

    CComObject<EnvironmentCreatedHandler>* env_raw = nullptr;
    if (FAILED(CComObject<EnvironmentCreatedHandler>::CreateInstance(&env_raw)))
    {
        CloseHandle(env_event);
        CloseHandle(controller_event);
        host->DestroyWindow();
        return false;
    }
    CComPtr<EnvironmentCreatedHandler> env_handler(env_raw);
    env_handler->m_event = env_event;

    const HRESULT env_result = CreateCoreWebView2EnvironmentWithOptions(
        nullptr, nullptr, nullptr, env_handler);
    const bool env_ok = SUCCEEDED(env_result) && WaitForCompletion(env_event) &&
                        SUCCEEDED(env_handler->m_result);
    CloseHandle(env_event);
    if (!env_ok)
    {
        CloseHandle(controller_event);
        host->DestroyWindow();
        return false;
    }
    m_environment = env_handler->m_environment;

    CComObject<ControllerCreatedHandler>* controller_raw = nullptr;
    if (FAILED(CComObject<ControllerCreatedHandler>::CreateInstance(&controller_raw)))
    {
        CloseHandle(controller_event);
        host->DestroyWindow();
        return false;
    }
    CComPtr<ControllerCreatedHandler> controller_handler(controller_raw);
    controller_handler->m_event = controller_event;

    const HRESULT controller_result =
        m_environment->CreateCoreWebView2Controller(host->m_hWnd, controller_handler);
    const bool controller_ok = SUCCEEDED(controller_result) && WaitForCompletion(controller_event) &&
                               SUCCEEDED(controller_handler->m_result);
    CloseHandle(controller_event);
    if (!controller_ok)
    {
        host->DestroyWindow();
        return false;
    }
    m_controller = controller_handler->m_controller;

    if (FAILED(m_controller->get_CoreWebView2(&m_webview)))
    {
        m_controller.Release();
        host->DestroyWindow();
        return false;
    }

    RECT local{ 0, 0, bounds.right - bounds.left, bounds.bottom - bounds.top };
    m_controller->put_Bounds(local);
    m_controller->put_IsVisible(TRUE);

    // Map the document's folder to a virtual host so relative images work.
    CComPtr<ICoreWebView2_3> webview3;
    if (SUCCEEDED(m_webview->QueryInterface(&webview3)))
    {
        webview3->SetVirtualHostNameToFolderMapping(
            kVirtualHost,
            m_base.wstring().c_str(),
            COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW);
    }

    // The window is owned by us now; let the unique_ptr go without destroying it.
    m_host = host->m_hWnd;
    host.release();
    return true;
}

void WebViewMarkdownPreviewer::Navigate()
{
    if (!m_webview)
    {
        return;
    }

    // Inject a base href so that relative image URLs resolve against the
    // virtual host mapped to the document's folder.
    std::wstring page = m_page;
    constexpr wchar_t kHead[] = L"<head>";
    constexpr wchar_t kBase[] = L"<head><base href=\"https://peek2.local/\">";
    const size_t head = page.find(kHead);
    if (head != std::wstring::npos)
    {
        page.replace(head, std::size(kHead) - 1, kBase);
    }

    m_webview->NavigateToString(page.c_str());
}

void WebViewMarkdownPreviewer::ResizeHost(const RECT& bounds)
{
    if (!m_host || !::IsWindow(m_host))
    {
        return;
    }

    ::MoveWindow(m_host, bounds.left, bounds.top,
                 bounds.right - bounds.left, bounds.bottom - bounds.top, TRUE);
    if (m_controller)
    {
        RECT local{ 0, 0, bounds.right - bounds.left, bounds.bottom - bounds.top };
        m_controller->put_Bounds(local);
    }
}

void WebViewMarkdownPreviewer::DestroyHost()
{
    m_webview.Release();
    m_controller.Release();
    m_environment.Release();

    if (m_host && ::IsWindow(m_host))
    {
        ::DestroyWindow(m_host);
    }
    m_host = nullptr;
    m_parent = nullptr;
}

bool WebViewMarkdownPreviewer::Scroll(int steps, POINT)
{
    if (!m_webview || steps == 0)
    {
        return false;
    }

    std::wstring script = L"window.scrollBy(0, " + std::to_wstring(steps * 60) + L");";
    m_webview->ExecuteScript(script.c_str(), nullptr);
    return true;
}

bool WebViewMarkdownPreviewer::Zoom(int, POINT)
{
    m_zoom_percent = std::clamp(m_zoom_percent + 10, 50, 200);
    UpdateZoom();
    return true;
}

bool WebViewMarkdownPreviewer::ResetZoom()
{
    m_zoom_percent = 100;
    UpdateZoom();
    return true;
}

void WebViewMarkdownPreviewer::UpdateZoom()
{
    if (!m_controller)
    {
        return;
    }

    m_zoom_factor = static_cast<float>(m_zoom_percent) / 100.0f;
    m_controller->put_ZoomFactor(m_zoom_factor);
}
