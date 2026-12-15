#include "pch.h"
#include "WebViewMarkdownPreviewer.h"

#include "MarkdownToHtml.h"
#include "HighlightJs.h"
#include "FileTypeDetector.h"
#include "TextFile.h"
#include "Trace.h"
#include "Localization.h"
#include "common/utils/webview2.h"

namespace
{
    constexpr const wchar_t* kVirtualHost = L"peek2.local";

    // A NavigateToString document lives at about:blank, so following a relative
    // "#id" link would navigate the web view to about:blank#id and drop the
    // rendered page. Resolve those links in place instead; the original href is
    // read as written, which also avoids percent-decoding the fragment here.
    constexpr const wchar_t* kAnchorScript = LR"(
(function () {
    // Heading ids use hyphens for spaces; hand-written links often use
    // underscores. Try both spellings before giving up.
    window.__peekScrollTo = function (id) {
        if (!id) { return; }
        var variants = [id, id.replace(/_/g, '-'), id.replace(/-/g, '_')];
        for (var i = 0; i < variants.length; i++) {
            var target = document.getElementById(variants[i]) ||
                         document.getElementsByName(variants[i])[0];
            if (target) {
                target.scrollIntoView({ block: 'start' });
                return true;
            }
        }
        return false;
    };
    document.addEventListener('click', function (e) {
        var node = e.target;
        while (node && node.tagName !== 'A') { node = node.parentElement; }
        if (!node) { return; }
        var href = node.getAttribute('href') || '';
        if (href.charAt(0) !== '#') { return; }
        if (window.__peekScrollTo(href.slice(1))) {
            e.preventDefault();
        }
    });
})();
)";

    // Runs after the document is created; highlights only code blocks that
    // carry an explicit language class, so plain text and markdown pages are
    // unaffected.
    constexpr const wchar_t* kHighlightDriverScript = LR"(
(function () {
    function apply() {
        if (!window.hljs) return;
        var blocks = document.querySelectorAll('pre[class*="language-"], code[class*="language-"]');
        for (var i = 0; i < blocks.length; i++) {
            var el = blocks[i];
            var lang = el.className.match(/language-([\w-]+)/);
            try {
                if (lang && hljs.getLanguage(lang[1])) {
                    hljs.highlightElement(el);
                } else if (el.tagName === 'PRE') {
                    hljs.highlightElement(el);
                }
            } catch (e) {}
        }
    }
    if (document.readyState === 'loading') {
        document.addEventListener('DOMContentLoaded', apply);
    } else {
        apply();
    }
})();
)";

    std::wstring Utf8ToWide(const std::string_view bytes)
    {
        if (bytes.empty()) return {};
        const int size = MultiByteToWideChar(CP_UTF8, 0, bytes.data(),
                                             static_cast<int>(bytes.size()), nullptr, 0);
        std::wstring result(static_cast<size_t>(size), L'\0');
        if (size > 0)
        {
            MultiByteToWideChar(CP_UTF8, 0, bytes.data(),
                                static_cast<int>(bytes.size()), result.data(), size);
        }
        return result;
    }

    // Navigation URIs percent-encode non-ASCII fragment characters. Convert
    // them back before looking up the element id in the document.
    std::wstring DecodeUriFragment(const std::wstring& value)
    {
        std::string bytes;
        bytes.reserve(value.size());
        for (size_t i = 0; i < value.size(); ++i)
        {
            if (value[i] == L'%' && i + 2 < value.size())
            {
                const auto hex = [](wchar_t c) -> int {
                    if (c >= L'0' && c <= L'9') return c - L'0';
                    if (c >= L'a' && c <= L'f') return c - L'a' + 10;
                    if (c >= L'A' && c <= L'F') return c - L'A' + 10;
                    return -1;
                };
                const int high = hex(value[i + 1]);
                const int low = hex(value[i + 2]);
                if (high >= 0 && low >= 0)
                {
                    bytes.push_back(static_cast<char>(high * 16 + low));
                    i += 2;
                    continue;
                }
            }
            bytes.push_back(value[i] < 0x80 ? static_cast<char>(value[i]) : '?');
        }

        const int length = MultiByteToWideChar(CP_UTF8, 0, bytes.data(),
                                               static_cast<int>(bytes.size()), nullptr, 0);
        if (length <= 0)
        {
            return L"";
        }
        std::wstring result(static_cast<size_t>(length), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(bytes.size()),
                            result.data(), length);
        return result;
    }

    std::wstring JsString(const std::wstring& value)
    {
        std::wstring result = L"\"";
        for (const wchar_t c : value)
        {
            if (c == L'\\' || c == L'"')
            {
                result += L"\\";
            }
            result += c;
        }
        result += L"\"";
        return result;
    }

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
        return extension == L".html" || extension == L".htm";
    }

    // Minimal WTL host for the WebView2 child window.
    class WebViewHostWindow : public CWindowImpl<WebViewHostWindow>
    {
    public:
        DECLARE_WND_CLASS_EX(L"Peek.WebViewHost", CS_HREDRAW | CS_VREDRAW, COLOR_WINDOW)

        BEGIN_MSG_MAP(WebViewHostWindow)
        END_MSG_MAP()
    };
}

// Owns the asynchronous WebView2 creation. Callbacks run on the UI thread
// through the normal message pump; the previewer clears alive on destruction.
struct WebViewSessionState : std::enable_shared_from_this<WebViewSessionState>
{
    std::shared_ptr<bool> alive;
    HWND host = nullptr;
    std::wstring page;
    std::filesystem::path base;
    int zoom_percent = 100;

    CComPtr<ICoreWebView2Environment> environment;
    CComPtr<ICoreWebView2Controller> controller;
    CComPtr<ICoreWebView2> webview;
    CComPtr<ICoreWebView2NavigationStartingEventHandler> nav_handler;
    EventRegistrationToken nav_token{};

    void Start();
    void OnEnvironment(HRESULT result, ICoreWebView2Environment* created);
    void OnController(HRESULT result, ICoreWebView2Controller* created);
};

namespace
{
    class EnvironmentCreatedHandler : public CComObjectRootEx<CComSingleThreadModel>,
                                      public ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler
    {
    public:
        BEGIN_COM_MAP(EnvironmentCreatedHandler)
            COM_INTERFACE_ENTRY(ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler)
        END_COM_MAP()

        STDMETHOD(Invoke)(HRESULT result, ICoreWebView2Environment* environment) override
        {
            if (session)
            {
                session->OnEnvironment(result, environment);
            }
            return S_OK;
        }

        std::shared_ptr<WebViewSessionState> session;
    };

    // Intercepts link clicks. Same-document anchors stay inside WebView2;
    // external links are confirmed and opened in the default browser.
    class NavigationStartingHandler : public CComObjectRootEx<CComSingleThreadModel>,
                                      public ICoreWebView2NavigationStartingEventHandler
    {
    public:
        BEGIN_COM_MAP(NavigationStartingHandler)
            COM_INTERFACE_ENTRY(ICoreWebView2NavigationStartingEventHandler)
        END_COM_MAP()

        std::shared_ptr<bool> alive;
        HWND owner = nullptr;
        ICoreWebView2* webview = nullptr;

        STDMETHOD(Invoke)(ICoreWebView2* sender, ICoreWebView2NavigationStartingEventArgs* args) override
        {
            if (!args || (alive && !*alive))
            {
                return S_OK;
            }

            LPWSTR uri_raw = nullptr;
            if (FAILED(args->get_Uri(&uri_raw)) || !uri_raw)
            {
                return S_OK;
            }
            std::wstring target(uri_raw);
            CoTaskMemFree(uri_raw);

            // A relative anchor on a NavigateToString page resolves against
            // about:blank. Following it would replace the rendered document.
            // Cancel it and perform the scroll with script instead.
            if (target.starts_with(L"about:blank#"))
            {
                args->put_Cancel(TRUE);
                const std::wstring id = DecodeUriFragment(
                    target.substr(std::wstring(L"about:blank#").size()));
                ICoreWebView2* view = webview ? webview : sender;
                if (view && !id.empty())
                {
                    const std::wstring script =
                        L"if(window.__peekScrollTo){window.__peekScrollTo(" + JsString(id) + L");}";
                    view->ExecuteScript(script.c_str(), nullptr);
                }
                return S_OK;
            }

            // The initial about:blank navigation and the virtual host used for
            // local images stay in the view.
            if (target.empty() || target[0] == L'#' ||
                target.starts_with(L"about:") || target.starts_with(L"https://peek2.local/"))
            {
                return S_OK;
            }

            if (!target.starts_with(L"http:") && !target.starts_with(L"https:"))
            {
                return S_OK;
            }

            args->put_Cancel(TRUE);

            const std::wstring prompt = i18n::Format(StringId::OpenExternalLinkPrompt, target);
            if (MessageBoxW(owner, prompt.c_str(), i18n::Get(StringId::AppName).c_str(),
                            MB_YESNO | MB_ICONQUESTION | MB_SETFOREGROUND) == IDYES)
            {
                ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
            return S_OK;
        }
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
            if (session)
            {
                session->OnController(result, controller);
            }
            return S_OK;
        }

        std::shared_ptr<WebViewSessionState> session;
    };
}

void WebViewSessionState::Start()
{
    CComObject<EnvironmentCreatedHandler>* raw = nullptr;
    if (FAILED(CComObject<EnvironmentCreatedHandler>::CreateInstance(&raw)))
    {
        PEEK_TRACE("webview2: env handler creation failed");
        return;
    }

    CComPtr<EnvironmentCreatedHandler> handler(raw);
    handler->session = shared_from_this();
    const HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
        nullptr, nullptr, nullptr, handler);
    PEEK_TRACE("webview2: start environment hr=0x%08X", hr);
}

void WebViewSessionState::OnEnvironment(HRESULT result, ICoreWebView2Environment* created)
{
    if (!*alive)
    {
        return;
    }
    if (FAILED(result) || !created)
    {
        PEEK_TRACE("webview2: environment failed hr=0x%08X", result);
        return;
    }
    environment = created;

    CComObject<ControllerCreatedHandler>* raw = nullptr;
    if (FAILED(CComObject<ControllerCreatedHandler>::CreateInstance(&raw)))
    {
        PEEK_TRACE("webview2: controller handler creation failed");
        return;
    }

    CComPtr<ControllerCreatedHandler> handler(raw);
    handler->session = shared_from_this();
    const HRESULT hr = environment->CreateCoreWebView2Controller(host, handler);
    PEEK_TRACE("webview2: start controller hr=0x%08X", hr);
}

void WebViewSessionState::OnController(HRESULT result, ICoreWebView2Controller* created)
{
    if (!*alive)
    {
        if (created)
        {
            created->Close();
        }
        return;
    }
    if (FAILED(result) || !created)
    {
        PEEK_TRACE("webview2: controller failed hr=0x%08X", result);
        return;
    }

    controller = created;
    if (FAILED(controller->get_CoreWebView2(&webview)))
    {
        PEEK_TRACE("webview2: get_CoreWebView2 failed");
        controller.Release();
        return;
    }

    RECT local{};
    ::GetClientRect(host, &local);
    controller->put_Bounds(local);
    controller->put_IsVisible(TRUE);
    controller->put_ZoomFactor(static_cast<float>(zoom_percent) / 100.0f);

    CComPtr<ICoreWebView2_3> webview3;
    if (SUCCEEDED(webview->QueryInterface(&webview3)))
    {
        webview3->SetVirtualHostNameToFolderMapping(
            kVirtualHost,
            base.wstring().c_str(),
            COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW);
    }

    CComObject<NavigationStartingHandler>* nav_raw = nullptr;
    if (SUCCEEDED(CComObject<NavigationStartingHandler>::CreateInstance(&nav_raw)))
    {
        nav_handler = nav_raw;
        auto* nav = static_cast<NavigationStartingHandler*>(nav_raw);
        nav->alive = alive;
        nav->owner = ::GetAncestor(host, GA_ROOT);
        nav->webview = webview;
        webview->add_NavigationStarting(nav_handler, &nav_token);
    }

    webview->AddScriptToExecuteOnDocumentCreated(kAnchorScript, nullptr);
    // highlight.js is embedded in the binary (BSD-3-Clause) so syntax
    // highlighting works offline with no CDN or extra file to ship.
    const std::wstring hljs_script = Utf8ToWide(hljs_embedded::kHighlightJs);
    if (!hljs_script.empty())
    {
        webview->AddScriptToExecuteOnDocumentCreated(hljs_script.c_str(), nullptr);
    }
    webview->AddScriptToExecuteOnDocumentCreated(kHighlightDriverScript, nullptr);

    // Rewrite relative image URLs to the virtual host mapped to the document's
    // folder. A <base> tag does not work reliably for a NavigateToString page
    // (its document URL is about:blank), so each src is made absolute.
    std::wstring html = page;
    constexpr wchar_t kSrc[] = L"src=\"";
    size_t pos = 0;
    while ((pos = html.find(kSrc, pos)) != std::wstring::npos)
    {
        const size_t value_start = pos + std::size(kSrc) - 1;
        const size_t value_end = html.find(L'"', value_start);
        if (value_end == std::wstring::npos)
        {
            break;
        }

        const std::wstring url = html.substr(value_start, value_end - value_start);
        const bool is_absolute = url.starts_with(L"http:") || url.starts_with(L"https:") ||
                                 url.starts_with(L"data:") || url.starts_with(L"file:");
        if (!is_absolute)
        {
            html.replace(value_start, value_end - value_start,
                         std::wstring(L"https://peek2.local/") + url);
            pos = value_start + std::wstring(L"https://peek2.local/").size() + url.size();
        }
        else
        {
            pos = value_end;
        }
    }

    webview->NavigateToString(html.c_str());
    PEEK_TRACE("webview2: navigated, page length=%zu", page.size());
}

bool WebViewMarkdownPreviewer::IsSupported(const FileItem& item)
{
    if (item.is_folder)
    {
        return false;
    }

    const std::wstring extension = item.path.extension().wstring();
    // Plain text (by extension or by content sniffing) is rendered here too:
    // unlike GDI, WebView2 wraps long lines and draws color glyphs in color.
    if (!IsMarkdown(extension) && !IsHtml(extension) &&
        !preview::IsPlainTextFile(item.path))
    {
        return false;
    }

    const std::wstring version = webview2::InstalledRuntimeVersion();
    PEEK_TRACE("webview2: ext=%ls runtime=[%ls]", extension.c_str(), version.c_str());
    return !version.empty();
}

WebViewMarkdownPreviewer::~WebViewMarkdownPreviewer()
{
    DestroyHost();
}

void WebViewMarkdownPreviewer::SetFont(const std::wstring& family, int size)
{
    m_font_family = family;
    m_font_size = size;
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
    const std::wstring extension = item.path.extension().wstring();
    if (IsMarkdown(extension))
    {
        m_page = markdown::ToHtml(content, item.name, m_font_family, m_font_size);
    }
    else if (IsHtml(extension))
    {
        m_page = content;
    }
    else
    {
        const std::wstring language = markdown::LanguageClassForExtension(extension);
        m_page = markdown::ToPlainTextHtml(content, item.name, m_font_family,
                                           m_font_size, language);
    }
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

    m_parent = parent;
    auto host = std::make_unique<WebViewHostWindow>();
    RECT host_rect = bounds;
    if (!host->Create(parent, host_rect, nullptr,
                      WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS))
    {
        return nullptr;
    }

    m_host = host->m_hWnd;
    host.release();

    m_alive = std::make_shared<bool>(true);
    m_session = std::make_shared<WebViewSessionState>();
    m_session->alive = m_alive;
    m_session->host = m_host;
    m_session->page = m_page;
    m_session->base = m_base;
    m_session->zoom_percent = m_zoom_percent;
    m_session->Start();

    return m_host;
}

void WebViewMarkdownPreviewer::ResizeHost(const RECT& bounds)
{
    if (!m_host || !::IsWindow(m_host))
    {
        return;
    }

    ::MoveWindow(m_host, bounds.left, bounds.top,
                 bounds.right - bounds.left, bounds.bottom - bounds.top, TRUE);
    if (m_session && m_session->controller)
    {
        RECT local{ 0, 0, bounds.right - bounds.left, bounds.bottom - bounds.top };
        m_session->controller->put_Bounds(local);
    }
}

void WebViewMarkdownPreviewer::DestroyHost()
{
    if (m_alive)
    {
        *m_alive = false;
    }
    m_session.reset();
    m_alive.reset();

    if (m_host && ::IsWindow(m_host))
    {
        ::DestroyWindow(m_host);
    }
    m_host = nullptr;
    m_parent = nullptr;
}

bool WebViewMarkdownPreviewer::Scroll(int steps, POINT)
{
    if (!m_session || !m_session->webview || steps == 0)
    {
        return false;
    }

    std::wstring script = L"window.scrollBy(0, " + std::to_wstring(steps * 60) + L");";
    m_session->webview->ExecuteScript(script.c_str(), nullptr);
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
    if (!m_session || !m_session->controller)
    {
        return;
    }

    m_zoom_factor = static_cast<float>(m_zoom_percent) / 100.0f;
    m_session->controller->put_ZoomFactor(m_zoom_factor);
}
