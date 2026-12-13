#include "pch.h"
#include "EpubPreviewer.h"
#include "EpubParser.h"
#include "Trace.h"
#include "common/utils/webview2.h"

#include <algorithm>
#include <functional>
#include <fstream>
#include <sstream>

namespace
{
    constexpr const wchar_t* kVirtualHost = L"peek2.local";

    // Extracts only the <body> content of a chapter. Embedding a full XHTML
    // document (with <html>/<head>/<link>) inside another document makes the
    // browser promote those tags and breaks the outer layout.
    std::wstring ExtractChapterBody(std::wstring html)
    {
        const size_t body_start = html.find(L"<body");
        if (body_start == std::wstring::npos)
        {
            return html;
        }
        const size_t content_start = html.find(L'>', body_start);
        const size_t body_end = html.find(L"</body>", content_start);
        if (content_start == std::wstring::npos || body_end == std::wstring::npos)
        {
            return html;
        }
        // Remove <link>/<style>/<script> from the body: the reader owns layout.
        std::wstring content = html.substr(content_start + 1, body_end - content_start - 1);
        const wchar_t* strip_tags[] = { L"link", L"style", L"script" };
        for (const wchar_t* tag : strip_tags)
        {
            const std::wstring open = std::wstring(L"<") + tag;
            const std::wstring close = std::wstring(L"</") + tag + L">";
            size_t pos = 0;
            while ((pos = content.find(open, pos)) != std::wstring::npos)
            {
                const size_t tag_end = content.find(L'>', pos);
                if (tag_end == std::wstring::npos) break;
                const bool self_closing = content[pos + open.size()] == L'/' ||
                                          content[tag_end - 1] == L'/';
                size_t remove_end = tag_end + 1;
                if (!self_closing)
                {
                    const size_t c = content.find(close, remove_end);
                    if (c != std::wstring::npos) remove_end = c + close.size();
                }
                content.erase(pos, remove_end - pos);
            }
        }

        // Strip every inline style attribute: the reader's CSS is the only
        // layout authority. Book-supplied colors/sizes would override it.
        size_t sp = 0;
        while ((sp = content.find(L" style=", sp)) != std::wstring::npos)
        {
            const size_t quote = sp + 7;
            if (quote >= content.size() || (content[quote] != L'"' && content[quote] != L'\''))
            {
                ++sp;
                continue;
            }
            const wchar_t q = content[quote];
            const size_t end = content.find(q, quote + 1);
            if (end == std::wstring::npos) break;
            content.erase(sp, end - sp + 1);
        }
        return content;
    }

    // Resolves a relative path against a base directory inside the archive,
    // collapsing "." and ".." components. Returns a forward-slash path.
    std::wstring NormalizeArchivePath(const std::wstring& base, const std::wstring& relative)
    {
        std::wstring combined = base.empty() ? relative : base + L"/" + relative;
        std::replace(combined.begin(), combined.end(), L'\\', L'/');
        std::vector<std::wstring> parts;
        size_t start = 0;
        while (start <= combined.size())
        {
            const size_t end = combined.find(L'/', start);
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
            if (!result.empty()) result += L"/";
            result += part;
        }
        return result;
    }

    // Decodes chapter bytes: UTF-8 first, then GB18030 for Chinese epubs
    // whose XHTML is encoded in GBK/GB2312.
    std::wstring DecodeChapterBytes(const std::string& bytes)
    {
        if (bytes.empty()) return {};
        const char* data = bytes.data();
        int length = static_cast<int>(bytes.size());
        if (length >= 3 && static_cast<unsigned char>(data[0]) == 0xEF &&
            static_cast<unsigned char>(data[1]) == 0xBB &&
            static_cast<unsigned char>(data[2]) == 0xBF)
        {
            data += 3;
            length -= 3;
        }
        for (const UINT cp : std::vector<UINT>{ CP_UTF8, 936u })
        {
            const DWORD flags = cp == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0;
            const int wide = MultiByteToWideChar(cp, flags, data, length, nullptr, 0);
            if (wide <= 0) continue;
            std::wstring result(static_cast<size_t>(wide), L'\0');
            if (MultiByteToWideChar(cp, flags, data, length, result.data(), wide) > 0)
            {
                return result;
            }
        }
        return {};
    }

    // Escapes a wide string for embedding in a JavaScript double-quoted
    // literal. Non-ASCII characters become \uXXXX so the script handed to
    // ExecuteScript is pure ASCII and cannot be mangled by codepage handling.
    std::wstring JsEscape(const std::wstring& value)
    {
        static const wchar_t hex[] = L"0123456789abcdef";
        std::wstring out;
        for (const wchar_t c : value)
        {
            switch (c)
            {
            case L'\\': out += L"\\\\"; break;
            case L'"': out += L"\\\""; break;
            case L'\n': out += L"\\n"; break;
            case L'\r': out += L"\\r"; break;
            default:
                if (c >= 0x20 && c < 0x7f)
                {
                    out += c;
                }
                else
                {
                    out += L"\\u";
                    out += hex[(c >> 12) & 0xF];
                    out += hex[(c >> 8) & 0xF];
                    out += hex[(c >> 4) & 0xF];
                    out += hex[c & 0xF];
                }
            }
        }
        return out;
    }

    // Rewrites resource URLs to the virtual host and chapter links to
    // in-page jumps handled by the reader script.
    void RewriteUrls(std::wstring& html,
                     const std::wstring& chapter_dir,
                     const EpubDocument& document,
                     const std::wstring& virtual_base)
    {
        const auto rewrite_attr = [&](const wchar_t* attribute, bool is_link) {
            const std::wstring needle = std::wstring(attribute) + L"=\"";
            size_t pos = 0;
            while ((pos = html.find(needle, pos)) != std::wstring::npos)
            {
                const size_t vs = pos + needle.size();
                const size_t ve = html.find(L'"', vs);
                if (ve == std::wstring::npos) break;
                const std::wstring url = html.substr(vs, ve - vs);
                std::wstring replacement;

                if (url.empty() || url[0] == L'#' ||
                    url.starts_with(L"http:") || url.starts_with(L"https:") ||
                    url.starts_with(L"data:"))
                {
                    // Keep anchors and external URLs; the click handler deals with them.
                    pos = ve;
                    continue;
                }
                if (is_link && (url.ends_with(L".xhtml") || url.ends_with(L".html") ||
                                url.find(L".xhtml#") != std::wstring::npos ||
                                url.find(L".html#") != std::wstring::npos))
                {
                    // Resolve href against the current chapter's directory.
                    std::wstring target = url;
                    const size_t fragment = target.find(L'#');
                    std::wstring anchor;
                    if (fragment != std::wstring::npos)
                    {
                        anchor = target.substr(fragment);
                        target.erase(fragment);
                    }
                    const std::wstring resolved = NormalizeArchivePath(chapter_dir, target);
                    const int index = document.ChapterIndex(resolved);
                    if (index >= 0)
                    {
                        // Use a fragment href rather than a javascript: URL:
                        // the latter triggers navigation in WebView2 and blanks
                        // the NavigateToString document when clicked. The index
                        // is encoded after '#' and handled by the click listener.
                        (void)anchor;
                        replacement = L"#peek" + std::to_wstring(index);
                    }
                    else
                    {
                        // Chapter outside the extracted range: emit a real
                        // virtual-host URL. NavigationStarting intercepts it,
                        // extracts the chapter on demand, and injects it.
                        std::wstring virt = resolved;
                        std::replace(virt.begin(), virt.end(), L'\\', L'/');
                        replacement = virtual_base + virt + anchor;
                    }
                }
                if (replacement.empty())
                {
                    // Resolve relative resource paths against the chapter dir so
                    // virtual-host URLs never contain "..".
                    const std::wstring resolved = NormalizeArchivePath(chapter_dir, url);
                    replacement = virtual_base + resolved;
                }
                html.replace(vs, ve - vs, replacement);
                pos = vs + replacement.size();
            }
        };
        rewrite_attr(L"src", false);
        rewrite_attr(L"href", true);
    }

    // Builds the reader HTML. Each chapter is one viewport-wide page in a
    // horizontal track; PageUp/PageDown move the track, internal links jump
    // to a chapter, and long chapters scroll inside their page.
    std::wstring BuildReaderHtml(const std::vector<std::filesystem::path>& chapters,
                                 const std::wstring& title,
                                 const std::wstring& font_family,
                                 int font_size,
                                 bool two_page,
                                 const EpubDocument& document)
    {
        (void)title;
        const std::wstring virtual_base = L"https://peek2.local/";
        std::wstring body;
        for (const auto& chapter_path : chapters)
        {
            std::ifstream in(chapter_path, std::ios::binary);
            if (!in) continue;
            std::ostringstream buffer;
            buffer << in.rdbuf();
            const std::string bytes = buffer.str();

            std::wstring html = DecodeChapterBytes(bytes);
            if (html.empty()) continue;

            html = ExtractChapterBody(html);
            // Chapter directory relative to the extracted root (for link resolution).
            std::wstring chapter_dir = chapter_path.parent_path().wstring();
            const std::wstring root = document.Root().wstring();
            if (chapter_dir.starts_with(root))
            {
                chapter_dir.erase(0, root.size());
                if (!chapter_dir.empty() && chapter_dir[0] == L'\\')
                {
                    chapter_dir.erase(0, 1);
                }
            }
            RewriteUrls(html, chapter_dir, document, virtual_base);
            body += L"<section class='chapter'>" + html + L"</section>";
        }

        const std::wstring family = font_family.empty() ? L"system-ui, sans-serif" : font_family;
        const int page_width = two_page ? 50 : 100;
        const int step = two_page ? 2 : 1;

        return std::wstring(LR"(<!DOCTYPE html><html><head><meta charset="utf-8"><style>)") +
            L"html,body{margin:0;padding:0;height:100%;overflow:hidden;background:#fff;color:#000;"
            L"writing-mode:horizontal-tb;text-orientation:mixed;"
            L"font-family:" + family + L";font-size:" + std::to_wstring(font_size) + L"px;line-height:1.6;} "
            L"#track{display:flex;height:100%;transition:transform .18s ease;} "
            L".chapter{height:100%;flex:0 0 " + std::to_wstring(page_width) +
            L"vw;width:" + std::to_wstring(page_width) +
            L"vw;overflow-y:auto;overflow-x:hidden;padding:16px 28px;box-sizing:border-box;"
            L"border-right:1px solid #e5e5e5;} "
            L".chapter img{max-width:100%;height:auto;} "
            L"h1,h2,h3{line-height:1.25;} "
            L"a{color:#2f6fd0;} "
            LR"(</style></head><body><div id="track">)" + body + LR"(</div>)" +
            L"<script>(function(){"
            L"var track=document.getElementById('track');"
            L"var pages=track.children.length;var step=" + std::to_wstring(step) + L";"
            L"var pageWidth=" + std::to_wstring(page_width) + L";"
            L"window.peekPageCount=pages;window.peekPage=0;"
            L"var hist=[0],histPos=0;"
            L"window.peekApply=function(){"
            L"track.style.transform='translateX(' + (-window.peekPage*pageWidth) + 'vw)';"
            L"if(track.children[window.peekPage])track.children[window.peekPage].scrollTop=0;};"
            L"function record(){if(hist[histPos]!==window.peekPage){"
            L"hist=hist.slice(0,histPos+1);hist.push(window.peekPage);histPos=hist.length-1;}}"
            L"window.peekTurn=function(delta){"
            L"var next=window.peekPage+delta*step;"
            L"if(next<0||next>=window.peekPageCount){return false;}"
            L"window.peekPage=next;window.peekApply();record();return true;};"
            L"window.peekGoto=function(index,noRecord){"
            L"if(index<0||index>=window.peekPageCount)return false;"
            L"window.peekPage=index-window.peekPage%step;window.peekApply();"
            L"if(!noRecord)record();return true;};"
            L"window.peekBack=function(){if(histPos>0){histPos--;"
            L"window.peekGoto(hist[histPos],true);return true;}return false;};"
            L"window.peekForward=function(){if(histPos<hist.length-1){histPos++;"
            L"window.peekGoto(hist[histPos],true);return true;}return false;};"
            L"window.peekSetTwoPage=function(on){"
            L"step=on?2:1;pageWidth=on?50:100;"
            L"for(var i=0;i<window.peekPageCount;i++){var p=track.children[i];"
            L"p.style.flexBasis=pageWidth+'vw';p.style.width=pageWidth+'vw';}"
            L"if(window.peekPage>=window.peekPageCount){window.peekPage=window.peekPageCount-1;}"
            L"window.peekApply();};"
            L"document.addEventListener('click',function(e){"
            L"var a=e.target;while(a&&a.tagName!=='A')a=a.parentElement;"
            L"var h=a?(a.getAttribute('href')||''):'';"
            L"if(h){"
            L"if(h==='#peek-unavailable'){e.preventDefault();"
            L"alert('该章节超出预览范围（仅加载前 40 章）。');return;}"
            L"if(h.indexOf('#peek')===0){e.preventDefault();"
            L"var n=parseInt(h.substring(5),10);"
            L"if(!isNaN(n)){window.peekGoto(n);}return;}"
            L"if(h.charAt(0)==='#'){e.preventDefault();return;}"
            L"if(h.indexOf('http')===0){"
            L"if(h.indexOf('peek2.local')<0&&"
            L"!confirm('Open external link? '+h)){e.preventDefault();}"
            L"return;}}"
            L"window.peekTurn(e.clientX<window.innerWidth/3?-1:1);});"
            // WebView2 holds focus, so keys/wheel never bubble to the host
            // window. Handle page turning inside the document instead.
            L"document.addEventListener('keydown',function(e){"
            L"if(e.key==='PageDown'||e.key==='PageUp'){"
            L"e.preventDefault();window.peekTurn(e.key==='PageDown'?1:-1);}});"
            // Two wheel notches at a page boundary are required to turn, so an
            // single incidental scroll at the end does not jump the page.
            L"var wheelCount=0,wheelDir=0;"
            L"window.addEventListener('wheel',function(e){"
            L"var p=track.children[window.peekPage];"
            L"if(!p)return;var atBottom=p.scrollTop+p.clientHeight>=p.scrollHeight-2;"
            L"var atTop=p.scrollTop<=2;"
            L"var d=e.deltaY>0?1:(e.deltaY<0?-1:0);"
            L"var atEdge=(d>0&&atBottom)||(d<0&&atTop);"
            L"if(!atEdge||d!==wheelDir){wheelCount=0;wheelDir=d;}"
            L"if(atEdge){e.preventDefault();wheelCount++;"
            L"if(wheelCount>=2){wheelCount=0;window.peekTurn(d);}}},"
            L"{passive:false});"
            L"window.peekApply();})();</script></body></html>)";
    }

    constexpr UINT kEpubXButtonMessage = WM_APP + 0x40;
    constexpr UINT kEpubDeferredLoad = WM_APP + 0x41;

    // WebView2 never delivers XButton presses to the DOM. A thread-scoped
    // mouse hook is the only reliable way to see them; it posts to the host
    // window so the WebView is touched outside the hook callback.
    HHOOK g_mouse_hook = nullptr;
    HWND g_host_hwnd = nullptr;

    // True when the given HWND is our preview host or one of its descendants.
    static bool IsInPreviewWindow(HWND hwnd)
    {
        while (hwnd)
        {
            if (hwnd == g_host_hwnd) return true;
            hwnd = ::GetAncestor(hwnd, GA_PARENT);
        }
        return false;
    }

    // WH_MOUSE_LL runs at the input layer, before Chromium can turn an XButton
    // into a browser back/forward navigation. A thread-scoped WH_MOUSE hook
    // misses those because WebView2 handles them in its browser process.
    LRESULT CALLBACK EpubMouseHook(int code, WPARAM wparam, LPARAM lparam)
    {
        if (code == HC_ACTION && g_host_hwnd && ::IsWindow(g_host_hwnd) &&
            (wparam == WM_XBUTTONDOWN || wparam == WM_XBUTTONUP ||
             wparam == WM_XBUTTONDBLCLK))
        {
            const auto* mouse = reinterpret_cast<MSLLHOOKSTRUCT*>(lparam);
            const POINT pt{ mouse->pt.x, mouse->pt.y };
            HWND under = ::WindowFromPoint(pt);
            if (IsInPreviewWindow(under))
            {
                const UINT button = HIWORD(mouse->mouseData);
                if (wparam == WM_XBUTTONDOWN)
                {
                    ::PostMessageW(g_host_hwnd, kEpubXButtonMessage, button, 0);
                }
                // Swallow so Chromium never sees a browser back/forward.
                return 1;
            }
        }
        return ::CallNextHookEx(g_mouse_hook, code, wparam, lparam);
    }

    std::wstring g_pending_navigation;
    constexpr UINT kEpubNavigateMessage = WM_APP + 0x42;

    class WebViewHostWindow : public CWindowImpl<WebViewHostWindow>
    {
    public:
        DECLARE_WND_CLASS_EX(L"Peek.EpubWebViewHost", CS_HREDRAW | CS_VREDRAW, COLOR_WINDOW)
        BEGIN_MSG_MAP(WebViewHostWindow)
            MESSAGE_HANDLER(kEpubXButtonMessage, OnXButton)
            MESSAGE_HANDLER(kEpubDeferredLoad, OnDeferredLoad)
            MESSAGE_HANDLER(kEpubNavigateMessage, OnNavigate)
        END_MSG_MAP()

        std::function<void(int)> on_xbutton;
        std::function<void()> on_deferred_load;
        std::function<void(const std::wstring&)> on_navigate;

    private:
        LRESULT OnXButton(UINT, WPARAM wparam, LPARAM, BOOL& handled)
        {
            handled = TRUE;
            if (on_xbutton)
            {
                on_xbutton(static_cast<int>(wparam)); // 1 = back, 2 = forward
            }
            return 0;
        }
        LRESULT OnDeferredLoad(UINT, WPARAM, LPARAM, BOOL& handled)
        {
            handled = TRUE;
            if (on_deferred_load) on_deferred_load();
            return 0;
        }
        LRESULT OnNavigate(UINT, WPARAM, LPARAM, BOOL& handled)
        {
            handled = TRUE;
            if (on_navigate) on_navigate(g_pending_navigation);
            g_pending_navigation.clear();
            return 0;
        }
    };
}

    // Tracks a pending in-book navigation target. The handler must not call
    // WebView APIs from inside NavigationStarting (re-entrancy), so it posts
    // a message to the host window and stores the target here.
    class NavigationHandler : public CComObjectRootEx<CComSingleThreadModel>,
                              public ICoreWebView2NavigationStartingEventHandler
    {
    public:
        BEGIN_COM_MAP(NavigationHandler)
            COM_INTERFACE_ENTRY(ICoreWebView2NavigationStartingEventHandler)
        END_COM_MAP()

        std::shared_ptr<bool> alive;
        HWND host = nullptr;

        STDMETHOD(Invoke)(ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) override
        {
            if (!args || (alive && !*alive)) return S_OK;
            LPWSTR raw = nullptr;
            if (FAILED(args->get_Uri(&raw)) || !raw) return S_OK;
            const std::wstring uri(raw);
            CoTaskMemFree(raw);

            // Intercept in-book chapter links. Books use both .xhtml and
            // .html; letting a .html link through makes WebView2 load the
            // raw file itself (no charset declaration -> mojibake) and
            // corrupts the reader's history. Cancel both.
            const bool chapter = uri.ends_with(L".xhtml") || uri.ends_with(L".html") ||
                                 uri.find(L".xhtml#") != std::wstring::npos ||
                                 uri.find(L".html#") != std::wstring::npos;
            if (uri.starts_with(L"https://peek2.local/") && chapter)
            {
                args->put_Cancel(TRUE);
                PEEK_TRACE("epub: nav intercepted %ls", uri.c_str());
                g_pending_navigation = uri;
                if (host) ::PostMessageW(host, kEpubNavigateMessage, 0, 0);
            }
            return S_OK;
        }
    };

// Owns the asynchronous WebView2 creation; callbacks hop on the UI thread.
struct EpubWebViewState : std::enable_shared_from_this<EpubWebViewState>
{
    std::shared_ptr<bool> alive;
    HWND host = nullptr;
    std::wstring page;
    std::filesystem::path base;
    int zoom_percent = 100;
    bool initial_two_page = false;

    CComPtr<ICoreWebView2Environment> environment;
    CComPtr<ICoreWebView2Controller> controller;
    CComPtr<ICoreWebView2> webview;
    CComPtr<ICoreWebView2NavigationStartingEventHandler> nav_handler;
    EventRegistrationToken nav_token{};

    void Start();
    void OnEnvironment(HRESULT, ICoreWebView2Environment*);
    void OnController(HRESULT, ICoreWebView2Controller*);
};

namespace
{
    class EnvHandler : public CComObjectRootEx<CComSingleThreadModel>,
                       public ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler
    {
    public:
        BEGIN_COM_MAP(EnvHandler)
            COM_INTERFACE_ENTRY(ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler)
        END_COM_MAP()
        STDMETHOD(Invoke)(HRESULT result, ICoreWebView2Environment* env) override
        {
            if (session) session->OnEnvironment(result, env);
            return S_OK;
        }
        std::shared_ptr<EpubWebViewState> session;
    };

    class ControllerHandler : public CComObjectRootEx<CComSingleThreadModel>,
                              public ICoreWebView2CreateCoreWebView2ControllerCompletedHandler
    {
    public:
        BEGIN_COM_MAP(ControllerHandler)
            COM_INTERFACE_ENTRY(ICoreWebView2CreateCoreWebView2ControllerCompletedHandler)
        END_COM_MAP()
        STDMETHOD(Invoke)(HRESULT result, ICoreWebView2Controller* controller) override
        {
            if (session) session->OnController(result, controller);
            return S_OK;
        }
        std::shared_ptr<EpubWebViewState> session;
    };
}

void EpubWebViewState::Start()
{
    CComObject<EnvHandler>* raw = nullptr;
    if (FAILED(CComObject<EnvHandler>::CreateInstance(&raw))) return;
    CComPtr<EnvHandler> handler(raw);
    handler->session = shared_from_this();
    CreateCoreWebView2EnvironmentWithOptions(nullptr, nullptr, nullptr, handler);
}

void EpubWebViewState::OnEnvironment(HRESULT result, ICoreWebView2Environment* created)
{
    if (!*alive || FAILED(result) || !created) return;
    environment = created;
    CComObject<ControllerHandler>* raw = nullptr;
    if (FAILED(CComObject<ControllerHandler>::CreateInstance(&raw))) return;
    CComPtr<ControllerHandler> handler(raw);
    handler->session = shared_from_this();
    environment->CreateCoreWebView2Controller(host, handler);
}

void EpubWebViewState::OnController(HRESULT result, ICoreWebView2Controller* created)
{
    if (!*alive)
    {
        if (created) created->Close();
        return;
    }
    if (FAILED(result) || !created) return;

    controller = created;
    if (FAILED(controller->get_CoreWebView2(&webview)))
    {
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
            kVirtualHost, base.wstring().c_str(),
            COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW);
    }

    CComObject<NavigationHandler>* nav_raw = nullptr;
    if (SUCCEEDED(CComObject<NavigationHandler>::CreateInstance(&nav_raw)))
    {
        nav_handler = nav_raw;
        auto* nav = static_cast<NavigationHandler*>(nav_raw);
        nav->alive = alive;
        nav->host = host;
        webview->add_NavigationStarting(nav_handler, &nav_token);
    }

    webview->NavigateToString(page.c_str());
    if (initial_two_page)
    {
        webview->ExecuteScript(L"window.peekSetTwoPage(true);", nullptr);
    }
    PEEK_TRACE("epub: webview navigated, page length=%zu", page.size());
}

bool EpubPreviewer::IsSupported(const FileItem& item)
{
    if (item.is_folder) return false;
    const std::wstring ext = item.path.extension().wstring();
    const bool epub = _wcsicmp(ext.c_str(), L".epub") == 0;
    const bool svg = _wcsicmp(ext.c_str(), L".svg") == 0;
    if (!epub && !svg) return false;
    const std::wstring version = webview2::InstalledRuntimeVersion();
    PEEK_TRACE("epub: IsSupported ext=%ls runtime=[%ls]",
               item.path.extension().c_str(), version.c_str());
    return !version.empty();
}

bool EpubPreviewer::LoadSvg(const FileItem& item)
{
    std::ifstream in(item.path, std::ios::binary);
    if (!in) return false;
    std::ostringstream buffer;
    buffer << in.rdbuf();
    std::wstring svg = DecodeChapterBytes(buffer.str());
    if (svg.empty()) return false;

    // Strip the XML declaration / doctype so the markup can be embedded in
    // an HTML5 document; WebView2 renders the <svg> subtree natively.
    const auto strip = [&svg](const wchar_t* marker) {
        const size_t p = svg.find(marker);
        if (p == std::wstring::npos) return;
        const size_t e = svg.find(L'>', p);
        if (e != std::wstring::npos) svg.erase(p, e - p + 1);
    };
    strip(L"<?xml");
    strip(L"<!DOCTYPE");

    m_item = item;
    m_page = 0;
    m_page_count = 1;
    m_zoom_percent = 100;

    // Scale the vector to fit the window while preserving aspect ratio.
    const std::wstring html =
        std::wstring(LR"(<!DOCTYPE html><html><head><meta charset="utf-8"><style>)") +
        L"html,body{margin:0;padding:0;width:100%;height:100%;background:#fff;"
        L"display:flex;align-items:center;justify-content:center;overflow:auto;} "
        L"svg{max-width:100%;max-height:100%;width:auto;height:auto;} "
        LR"(</style></head><body>)" + svg + LR"(</body></html>)";
    m_pending_page = html;
    if (m_session) m_session->page = html;
    return true;
}

EpubPreviewer::~EpubPreviewer()
{
    DestroyHost();
    if (m_document) m_document->Close();
}

void EpubPreviewer::SetFont(const std::wstring& family, int size)
{
    m_font_family = family;
    m_font_size = size;
}

bool EpubPreviewer::Load(const FileItem& item)
{
    if (item.is_folder || !webview2::IsRuntimeAvailable()) return false;

    m_is_svg = _wcsicmp(item.path.extension().c_str(), L".svg") == 0;
    if (m_is_svg)
    {
        return LoadSvg(item);
    }

    m_document = std::make_unique<EpubDocument>();
    if (!m_document->Open(item.path))
    {
        m_document.reset();
        return false;
    }

    m_item = item;
    m_page = 0;
    m_page_count = static_cast<int>(m_document->Chapters().size());
    m_zoom_percent = 100;
    UpdateLayout();
    return true;
}

void EpubPreviewer::UpdateLayout()
{
    if (m_is_svg) return; // SVG page is self-contained; no epub layout.
    if (!m_document) return;
    m_two_page = false; // single-page layout; dual-page can be enabled by resizing logic
    const std::wstring html = BuildReaderHtml(
        m_document->Chapters(), m_document->Title(), m_font_family, m_font_size,
        m_two_page, *m_document);
    // Store in session if already created; otherwise used at host creation.
    if (m_session) m_session->page = html;
    else m_pending_page = html;
}

SIZE EpubPreviewer::FitToArea(SIZE available) const
{
    if (m_is_svg)
    {
        // The SVG scales to fit whatever window we give it, so use a generous
        // square-ish area instead of the A4 page proportions used for books.
        long side = std::min<long>(available.cx, available.cy);
        side = std::max<long>(side, kMinPreviewWidth);
        side = std::min<long>(side, std::min<long>(available.cx, available.cy));
        return { side, side };
    }

    // A4 portrait is 210:297. Fit the largest such rectangle into the area,
    // then honour the minimum usable preview size without breaking the ratio.
    constexpr long kA4Width = 210;
    constexpr long kA4Height = 297;
    constexpr long kMinWidth = kMinPreviewWidth;
    constexpr long kMinHeight = 720; // tall enough to keep a portrait page usable

    long width = available.cx;
    long height = static_cast<long>(
        (static_cast<int64_t>(width) * kA4Height) / kA4Width);
    if (height > available.cy)
    {
        height = available.cy;
        width = static_cast<long>(
            (static_cast<int64_t>(height) * kA4Width) / kA4Height);
    }

    // Grow to the minimum portrait size, then clamp to the area again.
    if (width < kMinWidth || height < kMinHeight)
    {
        width = kMinWidth;
        height = static_cast<long>(
            (static_cast<int64_t>(width) * kA4Height) / kA4Width);
        if (height > available.cy)
        {
            height = available.cy;
            width = static_cast<long>(
                (static_cast<int64_t>(height) * kA4Width) / kA4Height);
        }
    }

    return { std::max<long>(1, width), std::max<long>(1, height) };
}

void EpubPreviewer::LoadMoreAndRefresh()
{
    if (!m_document || !m_session || !m_session->webview)
    {
        return;
    }

    const size_t before = m_document->Chapters().size();
    const size_t after = m_document->LoadMore(40);
    if (after <= before)
    {
        return; // nothing new (small book or already loaded)
    }

    // Append the newly extracted chapters to the existing DOM instead of
    // re-navigating: NavigateToString would reset the reader's current page
    // and navigation history, which made clicks appear to jump back to the
    // cover and broke back/forward buttons.
    const auto& chapters = m_document->Chapters();
    for (size_t i = before; i < after && i < chapters.size(); ++i)
    {
        const auto& path = chapters[i];
        if (path.empty()) continue;
        std::ifstream in(path, std::ios::binary);
        if (!in) continue;
        std::ostringstream buffer;
        buffer << in.rdbuf();
        std::wstring html = DecodeChapterBytes(buffer.str());
        if (html.empty()) continue;
        html = ExtractChapterBody(html);
        const std::wstring name = path.filename().wstring();
        RewriteUrls(html, m_document->ChapterDir(i), *m_document, L"https://peek2.local/");

        const std::wstring script =
            L"(function(){var t=document.getElementById('track');"
            L"if(!t)return;var s=document.createElement('section');"
            L"s.className='chapter';s.innerHTML=\"" + JsEscape(html) + L"\";"
            L"t.appendChild(s);window.peekPageCount=t.children.length;})();";
        m_session->webview->ExecuteScript(script.c_str(), nullptr);
    }
}

void EpubPreviewer::HandleNavigate(const std::wstring& uri)
{
    if (!m_document || !m_session || !m_session->webview || uri.empty())
    {
        return;
    }

    // Strip virtual host and any fragment/query to get the archive path.
    constexpr const wchar_t* prefix = L"https://peek2.local/";
    if (!uri.starts_with(prefix))
    {
        return;
    }
    std::wstring chapter = uri.substr(std::wstring(prefix).size());
    const size_t fragment = chapter.find_first_of(L"#?");
    if (fragment != std::wstring::npos)
    {
        chapter.erase(fragment);
    }
    std::replace(chapter.begin(), chapter.end(), L'/', L'\\');

    const int index = m_document->LoadChapterByName(chapter);
    if (index < 0)
    {
        return;
    }

    // A single injected chapter would strand the reader: it lands on the
    // last page with no "next" to turn. Load a run of consecutive chapters
    // so the reader can keep paging forward from the requested one.
    constexpr int kFollowCount = 20;
    const auto& chapters = m_document->Chapters();
    const size_t spine_size = m_document->SpineSize();

    std::wstring sections_html;
    for (int n = 0; n < kFollowCount && index + n < static_cast<int>(spine_size); ++n)
    {
        // Ensure this spine entry is extracted.
        std::wstring name = m_document->SpineName(static_cast<size_t>(index) + static_cast<size_t>(n));
        if (name.empty()) continue;
        int loaded = m_document->LoadChapterByName(name);
        if (loaded < 0 || loaded >= static_cast<int>(chapters.size()) || chapters[loaded].empty())
        {
            continue;
        }
        std::ifstream in(chapters[loaded], std::ios::binary);
        if (!in) continue;
        std::ostringstream buffer;
        buffer << in.rdbuf();
        std::wstring html = DecodeChapterBytes(buffer.str());
        if (html.empty()) continue;
        html = ExtractChapterBody(html);
        const std::wstring chapter_dir = name.substr(0, name.rfind(L'\\'));
        RewriteUrls(html, chapter_dir, *m_document, L"https://peek2.local/");
        sections_html += L"<section class='chapter'>" + html + L"</section>";
    }
    if (sections_html.empty())
    {
        return;
    }

    // Append the run to the track and jump to its first page. Record where
    // the run starts so subsequent jumps can reuse these DOM nodes.
    const std::wstring script =
        L"(function(){var t=document.getElementById('track');"
        L"var base=t.children.length;var d=document.createElement('div');"
        L"d.innerHTML=\"" + JsEscape(sections_html) + L"\";"
        L"while(d.firstChild)t.appendChild(d.firstChild);"
        L"window.peekPageCount=t.children.length;"
        L"window.peekGoto(base);})();";
    m_session->webview->ExecuteScript(script.c_str(), nullptr);
}

HWND EpubPreviewer::CreateHost(HWND parent, const RECT& bounds)
{
    if (m_host) return m_host;

    m_parent = parent;
    auto host = std::make_unique<WebViewHostWindow>();
    RECT host_rect = bounds;
    if (!host->Create(parent, host_rect, nullptr,
                      WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS))
    {
        return nullptr;
    }
    m_host = host->m_hWnd;

    m_alive = std::make_shared<bool>(true);
    m_session = std::make_shared<EpubWebViewState>();
    m_session->alive = m_alive;
    m_session->host = m_host;
    m_session->page = m_pending_page.empty() ? L"<html><body></body></html>" : m_pending_page;
    m_session->base = m_document ? m_document->Root() : m_item.path.parent_path();
    m_session->zoom_percent = m_zoom_percent;
    m_two_page = (bounds.right - bounds.left) >= 1100;
    m_session->initial_two_page = m_two_page;

    // Route mouse side buttons (XButton1 back / XButton2 forward) into the
    // document. WebView2 does not surface them to the DOM by itself.
    std::weak_ptr<bool> weak_alive = m_alive;
    std::weak_ptr<EpubWebViewState> weak_session = m_session;
    m_xbutton_handler = [weak_alive, weak_session](int button) {
        auto alive = weak_alive.lock();
        auto session = weak_session.lock();
        if (!alive || !*alive || !session || !session->webview) return;
        // XButton1 = browser back, XButton2 = browser forward.
        const wchar_t* script = button == 1 ? L"window.peekBack();" : L"window.peekForward();";
        session->webview->ExecuteScript(script, nullptr);
    };
    host->on_xbutton = m_xbutton_handler;
    m_deferred_load = [this]() { LoadMoreAndRefresh(); };
    host->on_deferred_load = m_deferred_load;
    m_navigate_handler = [this](const std::wstring& uri) { HandleNavigate(uri); };
    host->on_navigate = m_navigate_handler;
    host.release();
    g_host_hwnd = m_host;
    if (!g_mouse_hook)
    {
        g_mouse_hook = ::SetWindowsHookExW(WH_MOUSE_LL, EpubMouseHook, nullptr, 0);
    }

    m_session->Start();

    return m_host;
}

void EpubPreviewer::ResizeHost(const RECT& bounds)
{
    if (!m_host || !::IsWindow(m_host)) return;
    ::MoveWindow(m_host, bounds.left, bounds.top,
                 bounds.right - bounds.left, bounds.bottom - bounds.top, TRUE);
    if (m_session && m_session->controller)
    {
        RECT local{ 0, 0, bounds.right - bounds.left, bounds.bottom - bounds.top };
        m_session->controller->put_Bounds(local);

        // Wide windows show two pages side by side; narrow ones show one.
        const bool two_page = (bounds.right - bounds.left) >= 1100;
        if (two_page != m_two_page && m_session->webview)
        {
            m_two_page = two_page;
            const std::wstring script = std::wstring(L"window.peekSetTwoPage(") +
                                        (two_page ? L"true" : L"false") + L");";
            m_session->webview->ExecuteScript(script.c_str(), nullptr);
        }
    }
}

void EpubPreviewer::DestroyHost()
{
    if (m_alive) *m_alive = false;
    m_session.reset();
    m_alive.reset();

    if (m_host && ::IsWindow(m_host))
    {
        ::DestroyWindow(m_host);
    }
    m_xbutton_handler = nullptr;
    m_deferred_load = nullptr;
    m_navigate_handler = nullptr;
    m_host = nullptr;
    m_parent = nullptr;

    g_host_hwnd = nullptr;
    if (g_mouse_hook)
    {
        ::UnhookWindowsHookEx(g_mouse_hook);
        g_mouse_hook = nullptr;
    }
}

bool EpubPreviewer::Scroll(int steps, POINT)
{
    if (!m_session || !m_session->webview || steps == 0) return false;
    // PageUp/PageDown (and the wheel) turn pages in the reader.
    const int delta = steps > 0 ? 1 : -1;
    const std::wstring script = L"window.peekTurn(" + std::to_wstring(delta) + L");";
    m_session->webview->ExecuteScript(script.c_str(), nullptr);
    PEEK_TRACE("epub: turn page delta=%d", delta);
    return true;
}

bool EpubPreviewer::Zoom(int, POINT)
{
    m_zoom_percent = std::clamp(m_zoom_percent + 10, 50, 200);
    UpdateZoom();
    return true;
}

bool EpubPreviewer::ResetZoom()
{
    m_zoom_percent = 100;
    UpdateZoom();
    return true;
}

void EpubPreviewer::UpdateZoom()
{
    if (!m_session || !m_session->controller) return;
    m_session->controller->put_ZoomFactor(static_cast<float>(m_zoom_percent) / 100.0f);
}
