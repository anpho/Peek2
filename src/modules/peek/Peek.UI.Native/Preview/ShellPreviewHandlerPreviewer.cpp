#include "pch.h"
#include "ShellPreviewHandlerPreviewer.h"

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

    for (int attempt = 0; attempt < 2 && !m_handler; ++attempt)
    {
        if (!factory)
        {
            const HRESULT class_hr = CoGetClassObject(clsid,
                                                      CLSCTX_LOCAL_SERVER,
                                                      nullptr,
                                                      __uuidof(IClassFactory),
                                                      reinterpret_cast<void**>(&factory));
            if (FAILED(class_hr) || !factory)
            {
                return false;
            }

            factory->LockServer(TRUE);
            cache.emplace(cache_key, factory);
        }

        const HRESULT create_hr = factory->CreateInstance(nullptr,
                                                          __uuidof(IPreviewHandler),
                                                          reinterpret_cast<void**>(&m_handler));
        if (SUCCEEDED(create_hr) && m_handler)
        {
            m_factory = factory;
            break;
        }

        // The surrogate process is likely gone. Drop the cached factory and retry once.
        m_handler.Release();
        factory.Release();
        if (const auto stale = cache.find(cache_key); stale != cache.end())
        {
            if (stale->second)
            {
                stale->second->LockServer(FALSE);
            }

            cache.erase(stale);
        }
    }

    if (!m_handler)
    {
        return false;
    }

    HRESULT init_hr = E_NOINTERFACE;
    CComQIPtr<IInitializeWithStream> with_stream(m_handler);
    CComQIPtr<IInitializeWithItem> with_item(m_handler);
    CComQIPtr<IInitializeWithFile> with_file(m_handler);

    if (with_stream)
    {
        CComPtr<IStream> stream;
        if (SUCCEEDED(SHCreateStreamOnFileEx(item.path.c_str(), STGM_READ, FILE_ATTRIBUTE_NORMAL, FALSE, nullptr, &stream)) && stream)
        {
            init_hr = with_stream->Initialize(stream, kStgmRead);
            if (SUCCEEDED(init_hr))
            {
                m_stream = stream;
            }
        }
    }
    else if (with_item)
    {
        if (SUCCEEDED(SHCreateItemFromParsingName(item.path.c_str(),
                                                  nullptr,
                                                  IID_IShellItem,
                                                  reinterpret_cast<void**>(&m_shell_item))) &&
            m_shell_item)
        {
            init_hr = with_item->Initialize(m_shell_item, kStgmRead);
        }
    }
    else if (with_file)
    {
        init_hr = with_file->Initialize(item.path.c_str(), kStgmRead);
    }
    else
    {
        return false;
    }

    if (FAILED(init_hr))
    {
        m_handler.Release();
        m_factory.Release();
        m_shell_item.Release();
        return false;
    }

    return true;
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
