#include "pch.h"
#include "ShellPreviewHandlerPreviewer.h"
#include "Trace.h"

#include <map>

namespace
{
    // {8895b1c6-b41f-4c1c-a562-0d564250836f} is the shell preview handler subkey.
    constexpr wchar_t kPreviewHandlerKey[] = L"shellex\\{8895B1C6-B41F-4C1C-A562-0D564250836F}";
    constexpr DWORD kStgmRead = 0;

    std::map<std::wstring, CComPtr<IClassFactory>>& CachedFactories()
    {
        static std::map<std::wstring, CComPtr<IClassFactory>> cache;
        return cache;
    }

    bool ReadDefaultRegistryString(HKEY root, const std::wstring& subkey, std::wstring& value)
    {
        HKEY key = nullptr;
        if (RegOpenKeyExW(root, subkey.c_str(), 0, KEY_READ, &key) != ERROR_SUCCESS)
        {
            return false;
        }

        DWORD type = 0;
        DWORD size = 0;
        LSTATUS status = RegGetValueW(key, nullptr, nullptr, RRF_RT_REG_SZ, &type, nullptr, &size);
        if (status != ERROR_SUCCESS || size < sizeof(wchar_t))
        {
            RegCloseKey(key);
            return false;
        }

        std::wstring buffer(size / sizeof(wchar_t), L'\0');
        status = RegGetValueW(key, nullptr, nullptr, RRF_RT_REG_SZ, &type, buffer.data(), &size);
        RegCloseKey(key);
        if (status != ERROR_SUCCESS)
        {
            return false;
        }

        buffer.resize(wcslen(buffer.c_str()));
        if (buffer.empty())
        {
            return false;
        }

        value = std::move(buffer);
        return true;
    }

    std::wstring GuidToString(const CLSID& clsid)
    {
        wchar_t buffer[64]{};
        const int length = StringFromGUID2(clsid, buffer, ARRAYSIZE(buffer));
        return length > 0 ? std::wstring(buffer) : std::wstring();
    }

    bool ParseClsid(const std::wstring& text, CLSID& clsid)
    {
        if (text.empty())
        {
            return false;
        }

        if (text.front() == L'{')
        {
            return SUCCEEDED(CLSIDFromString(text.c_str(), &clsid));
        }

        const std::wstring braced = L"{" + text + L"}";
        return SUCCEEDED(CLSIDFromString(braced.c_str(), &clsid));
    }

    bool FindPreviewHandlerClsid(const std::wstring& extension, CLSID& clsid)
    {
        if (extension.empty())
        {
            return false;
        }

        std::wstring value;
        if (ReadDefaultRegistryString(HKEY_CLASSES_ROOT, extension + L"\\" + kPreviewHandlerKey, value))
        {
            return ParseClsid(value, clsid);
        }

        // Fall back to the file class registered for the extension (e.g. ".txt" -> "txtfile").
        std::wstring class_name;
        if (ReadDefaultRegistryString(HKEY_CLASSES_ROOT, extension, class_name) &&
            ReadDefaultRegistryString(HKEY_CLASSES_ROOT, class_name + L"\\" + kPreviewHandlerKey, value))
        {
            return ParseClsid(value, clsid);
        }

        return false;
    }

    // Minimal site handed to a handler through IObjectWithSite::SetSite. Many handlers
    // (including Excel's) query their site for IPreviewHandlerFrame; expose a conservative
    // frame with no accelerators and decline accelerator translation.
    class PreviewHandlerSite : public CComObjectRootEx<CComSingleThreadModel>,
                               public IObjectWithSite,
                               public IPreviewHandlerFrame
    {
    public:
        BEGIN_COM_MAP(PreviewHandlerSite)
            COM_INTERFACE_ENTRY(IObjectWithSite)
            COM_INTERFACE_ENTRY(IPreviewHandlerFrame)
            COM_INTERFACE_ENTRY_IID(IID_IUnknown, IObjectWithSite)
        END_COM_MAP()

        STDMETHOD(SetSite)(IUnknown* site) override
        {
            m_site = site;
            return S_OK;
        }

        STDMETHOD(GetSite)(REFIID riid, void** site) override
        {
            if (!site)
            {
                return E_POINTER;
            }
            *site = nullptr;
            return m_site ? m_site->QueryInterface(riid, site) : E_NOINTERFACE;
        }

        STDMETHOD(GetWindowContext)(PREVIEWHANDLERFRAMEINFO* info) override
        {
            if (!info)
            {
                return E_POINTER;
            }
            info->haccel = nullptr;
            info->cAccelEntries = 0;
            return S_OK;
        }

        STDMETHOD(TranslateAccelerator)(MSG*) override
        {
            return S_FALSE;
        }

    private:
        CComPtr<IUnknown> m_site;
    };
}

// Hosted preview handlers draw into this child window. It must be a complete type
// in this translation unit because the previewer owns it through std::unique_ptr.
class PreviewHandlerHostWindow : public CWindowImpl<PreviewHandlerHostWindow>
{
public:
    DECLARE_WND_CLASS_EX(L"Peek.PreviewHandlerHost", CS_HREDRAW | CS_VREDRAW, COLOR_WINDOW)

    BEGIN_MSG_MAP(PreviewHandlerHostWindow)
    END_MSG_MAP()
};

ShellPreviewHandlerPreviewer::ShellPreviewHandlerPreviewer() = default;

ShellPreviewHandlerPreviewer::~ShellPreviewHandlerPreviewer()
{
    DestroyHost();
    m_handler.Release();
    m_factory.Release();
    m_site.Release();
    m_stream.Release();
    m_shell_item.Release();
}

bool ShellPreviewHandlerPreviewer::IsSupported(const FileItem& item)
{
    if (item.is_folder)
    {
        return false;
    }

    CLSID clsid{};
    return FindPreviewHandlerClsid(item.path.extension().wstring(), clsid);
}

void ShellPreviewHandlerPreviewer::ReleaseCachedFactories()
{
    auto& cache = CachedFactories();
    for (auto& entry : cache)
    {
        if (entry.second)
        {
            entry.second->LockServer(FALSE);
        }
    }

    cache.clear();
}

bool ShellPreviewHandlerPreviewer::Load(const FileItem& item)
{
    if (item.is_folder)
    {
        return false;
    }

    return CreateHandler(item);
}

SIZE ShellPreviewHandlerPreviewer::PreferredSize() const
{
    return { 1120, 760 };
}

bool ShellPreviewHandlerPreviewer::CreateHandler(const FileItem& item)
{
    const std::wstring extension = item.path.extension().wstring();
    CLSID clsid{};
    if (!FindPreviewHandlerClsid(extension, clsid))
    {
        PEEK_TRACE("xlsx/preview handler: no CLSID for ext=%ls", extension.c_str());
        return false;
    }

    const std::wstring cache_key = GuidToString(clsid);
    if (cache_key.empty())
    {
        return false;
    }

    auto& cache = CachedFactories();
    CComPtr<IClassFactory> factory;
    if (const auto cached = cache.find(cache_key); cached != cache.end())
    {
        factory = cached->second;
    }

    // A cached factory can go stale when its surrogate process exits.
    const auto ensure_factory = [&]() -> bool {
        if (factory)
        {
            return true;
        }

        const HRESULT class_hr = CoGetClassObject(clsid,
                                                  CLSCTX_LOCAL_SERVER,
                                                  nullptr,
                                                  __uuidof(IClassFactory),
                                                  reinterpret_cast<void**>(&factory));
        if (FAILED(class_hr) || !factory)
        {
            PEEK_TRACE("xlsx/preview handler CoGetClassObject hr=0x%08X", static_cast<unsigned>(class_hr));
            return false;
        }

        factory->LockServer(TRUE);
        cache.emplace(cache_key, factory);
        return true;
    };

    const auto drop_factory = [&]() {
        if (const auto stale = cache.find(cache_key); stale != cache.end())
        {
            if (stale->second)
            {
                stale->second->LockServer(FALSE);
            }
            cache.erase(stale);
        }
        factory.Release();
    };

    if (!ensure_factory())
    {
        return false;
    }

    // The site is shared by all attempts and kept in m_site so that it outlives
    // SetWindow/DoPreview and the handler's use of IPreviewHandlerFrame.
    CComObject<PreviewHandlerSite>* raw_site = nullptr;
    const HRESULT site_hr = CComObject<PreviewHandlerSite>::CreateInstance(&raw_site);
    if (FAILED(site_hr) || !raw_site)
    {
        PEEK_TRACE("xlsx/preview handler site create hr=0x%08X", static_cast<unsigned>(site_hr));
        return false;
    }
    CComPtr<IObjectWithSite> site = static_cast<IObjectWithSite*>(raw_site);

    // Try the initialization interfaces in order. Every attempt gets a brand new
    // handler: a handler whose Initialize failed must not be reused for another
    // interface.
    static constexpr wchar_t kStrategyNames[3][8] = { L"stream", L"item", L"file" };
    for (int strategy = 0; strategy < 3; ++strategy)
    {
        CComPtr<IPreviewHandler> handler;
        for (int attempt = 0; attempt < 2 && !handler; ++attempt)
        {
            const HRESULT create_hr = factory->CreateInstance(nullptr,
                                                              __uuidof(IPreviewHandler),
                                                              reinterpret_cast<void**>(&handler));
            if (SUCCEEDED(create_hr) && handler)
            {
                break;
            }

            PEEK_TRACE("xlsx/preview handler CreateInstance(%d) hr=0x%08X",
                       attempt, static_cast<unsigned>(create_hr));
            handler.Release();
            drop_factory();
            if (!ensure_factory())
            {
                return false;
            }
        }

        if (!handler)
        {
            continue;
        }

        CComQIPtr<IObjectWithSite> with_site(handler);
        if (with_site)
        {
            const HRESULT set_site_hr = with_site->SetSite(site);
            PEEK_TRACE("xlsx/preview handler SetSite(%ls) hr=0x%08X",
                       kStrategyNames[strategy], static_cast<unsigned>(set_site_hr));
        }
        else
        {
            PEEK_TRACE("xlsx/preview handler: handler has no IObjectWithSite");
        }

        CComPtr<IStream> stream;
        CComPtr<IShellItem> shell_item;
        HRESULT init_hr = E_NOINTERFACE;

        switch (strategy)
        {
        case 0:
        {
            CComQIPtr<IInitializeWithStream> with_stream(handler);
            if (with_stream)
            {
                const HRESULT stream_hr = SHCreateStreamOnFileEx(item.path.c_str(),
                                                                 STGM_READ,
                                                                 FILE_ATTRIBUTE_NORMAL,
                                                                 FALSE,
                                                                 nullptr,
                                                                 &stream);
                if (FAILED(stream_hr) || !stream)
                {
                    PEEK_TRACE("xlsx/preview handler SHCreateStreamOnFileEx hr=0x%08X",
                               static_cast<unsigned>(stream_hr));
                    init_hr = stream_hr;
                }
                else
                {
                    init_hr = with_stream->Initialize(stream, kStgmRead);
                }
            }
            else
            {
                PEEK_TRACE("xlsx/preview handler: no IInitializeWithStream");
            }
            break;
        }

        case 1:
        {
            CComQIPtr<IInitializeWithItem> with_item(handler);
            if (with_item)
            {
                const HRESULT item_hr = SHCreateItemFromParsingName(item.path.c_str(),
                                                                    nullptr,
                                                                    IID_IShellItem,
                                                                    reinterpret_cast<void**>(&shell_item));
                if (FAILED(item_hr) || !shell_item)
                {
                    PEEK_TRACE("xlsx/preview handler SHCreateItemFromParsingName hr=0x%08X",
                               static_cast<unsigned>(item_hr));
                    init_hr = item_hr;
                }
                else
                {
                    init_hr = with_item->Initialize(shell_item, kStgmRead);
                }
            }
            else
            {
                PEEK_TRACE("xlsx/preview handler: no IInitializeWithItem");
            }
            break;
        }

        case 2:
        {
            CComQIPtr<IInitializeWithFile> with_file(handler);
            if (with_file)
            {
                init_hr = with_file->Initialize(item.path.c_str(), kStgmRead);
            }
            else
            {
                PEEK_TRACE("xlsx/preview handler: no IInitializeWithFile");
            }
            break;
        }
        }

        PEEK_TRACE("xlsx/preview handler Initialize(%ls) hr=0x%08X",
                   kStrategyNames[strategy], static_cast<unsigned>(init_hr));

        if (SUCCEEDED(init_hr))
        {
            m_handler = handler;
            m_factory = factory;
            m_stream = stream;
            m_shell_item = shell_item;
            m_site = site;
            return true;
        }

        // Detach this failed handler from the site before dropping it, so the next
        // strategy starts from a clean handler with no stale references.
        if (with_site)
        {
            with_site->SetSite(nullptr);
        }
        handler.Release();
    }

    PEEK_TRACE("xlsx/preview handler: all initialization strategies failed");
    m_site.Release();
    return false;
}

HWND ShellPreviewHandlerPreviewer::CreateHost(HWND parent, const RECT& bounds)
{
    if (!m_handler || m_host)
    {
        return m_host;
    }

    m_parent = parent;

    auto host = std::make_unique<PreviewHandlerHostWindow>();
    RECT host_rect = bounds;
    if (!host->Create(parent, host_rect, nullptr, WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS))
    {
        return nullptr;
    }

    RECT local{ 0, 0, bounds.right - bounds.left, bounds.bottom - bounds.top };
    if (FAILED(m_handler->SetWindow(host->m_hWnd, &local)))
    {
        host->DestroyWindow();
        return nullptr;
    }

    CComQIPtr<IPreviewHandlerVisuals> visuals(m_handler);
    if (visuals)
    {
        visuals->SetBackgroundColor(GetSysColor(COLOR_WINDOW));
        visuals->SetTextColor(GetSysColor(COLOR_WINDOWTEXT));
    }

    if (FAILED(m_handler->SetRect(&local)) || FAILED(m_handler->DoPreview()))
    {
        m_handler->Unload();
        host->DestroyWindow();
        return nullptr;
    }

    m_host_window = std::move(host);
    m_host = m_host_window->m_hWnd;
    m_preview_started = true;
    return m_host;
}

void ShellPreviewHandlerPreviewer::ResizeHost(const RECT& bounds)
{
    if (!m_handler || !m_host_window || !m_host_window->IsWindow())
    {
        return;
    }

    m_host_window->SetWindowPos(nullptr,
                                0,
                                0,
                                bounds.right - bounds.left,
                                bounds.bottom - bounds.top,
                                SWP_NOZORDER | SWP_NOACTIVATE);

    RECT local{ 0, 0, bounds.right - bounds.left, bounds.bottom - bounds.top };
    m_handler->SetRect(&local);
}

void ShellPreviewHandlerPreviewer::DestroyHost()
{
    if (m_handler && m_preview_started)
    {
        m_handler->Unload();
        m_preview_started = false;
    }

    if (m_handler)
    {
        CComQIPtr<IObjectWithSite> with_site(m_handler);
        if (with_site)
        {
            with_site->SetSite(nullptr);
        }
    }

    if (m_host_window)
    {
        if (m_host_window->IsWindow())
        {
            m_host_window->DestroyWindow();
        }

        m_host_window.reset();
    }

    m_host = nullptr;
    m_stream.Release();
    m_shell_item.Release();
}

void ShellPreviewHandlerPreviewer::SetFocusToPreview()
{
    if (m_handler && m_preview_started)
    {
        m_handler->SetFocus();
    }
}

bool ShellPreviewHandlerPreviewer::Zoom(int steps, POINT cursor)
{
    if (!m_handler || !m_host || !m_preview_started || steps == 0)
    {
        return false;
    }

    // The handler draws the content itself, so the wheel is forwarded with the control key
    // set. Handlers that support zooming themselves - the PDF preview handler does - then
    // zoom in place.
    POINT screen{ cursor.x, cursor.y };
    if (m_parent)
    {
        ::ClientToScreen(m_parent, &screen);
    }

    // The handler may host its content in a chain of child windows (the PDF preview handler
    // uses a web view), so the deepest window below the pointer is addressed.
    HWND target = m_host;
    while (true)
    {
        POINT client{ screen.x, screen.y };
        ::ScreenToClient(target, &client);
        const HWND child = ::ChildWindowFromPointEx(target, client, CWP_SKIPINVISIBLE);
        if (!child || child == target)
        {
            break;
        }

        target = child;
    }

    POINT target_screen{ screen.x, screen.y };
    ::ClientToScreen(target, &target_screen);

    const long wheel_delta = static_cast<long>(steps) * WHEEL_DELTA;
    const WPARAM wheel = MAKEWPARAM(static_cast<WORD>(wheel_delta), static_cast<WORD>(MK_CONTROL));
    ::SendMessageW(target, WM_MOUSEWHEEL, wheel, MAKELPARAM(target_screen.x, target_screen.y));
    return true;
}
