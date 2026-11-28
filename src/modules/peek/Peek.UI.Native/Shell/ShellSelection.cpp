#include "pch.h"
#include "ShellSelection.h"

namespace
{
    bool IsDesktopWindow(HWND window)
    {
        wchar_t class_name[64]{};
        if (GetClassNameW(window, class_name, ARRAYSIZE(class_name)) == 0)
        {
            return false;
        }

        if (_wcsicmp(class_name, L"Progman") != 0 && _wcsicmp(class_name, L"WorkerW") != 0)
        {
            return false;
        }

        return FindWindowExW(window, nullptr, L"SHELLDLL_DefView", nullptr) != nullptr;
    }

    HWND GetRootWindow(HWND window)
    {
        return GetAncestor(window, GA_ROOT);
    }

    // On Windows 11 each Explorer tab hosts its content in a ShellTabWindowClass (newer builds) or
    // TabWindowClass (older builds) child window. If neither exists this is a classic, un-tabbed
    // Explorer window and the root handle itself identifies the shell browser.
    HWND FindTabWindow(HWND root)
    {
        if (HWND tab = FindWindowExW(root, nullptr, L"ShellTabWindowClass", nullptr))
        {
            return tab;
        }

        if (HWND tab = FindWindowExW(root, nullptr, L"TabWindowClass", nullptr))
        {
            return tab;
        }

        return root;
    }

    bool ContainsIgnoreCase(const wchar_t* text, const wchar_t* needle)
    {
        const size_t needle_length = wcslen(needle);
        for (const wchar_t* cursor = text; *cursor != L'\0'; ++cursor)
        {
            if (_wcsnicmp(cursor, needle, needle_length) == 0)
            {
                return true;
            }
        }

        return false;
    }

    // Suppresses Peek while the user is typing in the foreground window (search box, rename edit, ...).
    bool IsUserTyping(HWND foreground_window)
    {
        GUITHREADINFO info{};
        info.cbSize = sizeof(info);

        const DWORD thread_id = GetWindowThreadProcessId(foreground_window, nullptr);
        if (!GetGUIThreadInfo(thread_id, &info))
        {
            info = {};
            info.cbSize = sizeof(info);
            if (!GetGUIThreadInfo(0, &info))
            {
                return false;
            }
        }

        if (info.hwndActive != GetRootWindow(foreground_window))
        {
            return false;
        }

        if (!info.hwndFocus)
        {
            return false;
        }

        wchar_t class_name[96]{};
        if (GetClassNameW(info.hwndFocus, class_name, ARRAYSIZE(class_name)) != 0)
        {
            if (ContainsIgnoreCase(class_name, L"Edit") || ContainsIgnoreCase(class_name, L"Input"))
            {
                return true;
            }
        }

        return (info.flags & GUI_CARETBLINKING) != 0;
    }

    CComPtr<IShellBrowser> QueryTopLevelShellBrowser(IUnknown* unknown)
    {
        if (!unknown)
        {
            return nullptr;
        }

        CComQIPtr<IServiceProvider> service_provider(unknown);
        if (!service_provider)
        {
            return nullptr;
        }

        CComPtr<IShellBrowser> browser;
        if (FAILED(service_provider->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser))))
        {
            return nullptr;
        }

        return browser;
    }

    // Resolves the IShellBrowser hosting the active Explorer tab (or the desktop) of the foreground window.
    CComPtr<IShellBrowser> FindShellBrowser(HWND foreground_window)
    {
        CComPtr<IShellWindows> shell_windows;
        if (FAILED(shell_windows.CoCreateInstance(CLSID_ShellWindows)))
        {
            return nullptr;
        }

        if (IsDesktopWindow(foreground_window))
        {
            // Match upstream PowerToys: both location arguments must be empty.
            // FindWindowSW documents pvarLoc as VT_VARIANT|VT_BYREF to an absolute
            // PIDL (or empty for SWC_DESKTOP) and pvarLocRoot as NULL/VT_EMPTY.
            // Passing VT_I4/CSIDL_DESKTOP here makes the call return S_FALSE on
            // current Windows, which FAILED() does not catch, leaving 'desktop'
            // null and hiding the preview immediately with no selected items.
            CComPtr<IDispatch> desktop;
            VARIANT location{};
            VARIANT root{};
            long desktop_hwnd = 0;
            const HRESULT hr = shell_windows->FindWindowSW(&location, &root, SWC_DESKTOP,
                                                           &desktop_hwnd, SWFO_NEEDDISPATCH, &desktop);
            if (hr != S_OK || !desktop)
            {
                return nullptr;
            }

            return QueryTopLevelShellBrowser(desktop);
        }

        const HWND root = GetRootWindow(foreground_window);
        const HWND active_tab = FindTabWindow(root);

        CComPtr<IUnknown> enumerator_unknown;
        if (FAILED(shell_windows->_NewEnum(&enumerator_unknown)) || !enumerator_unknown)
        {
            return nullptr;
        }

        CComQIPtr<IEnumVARIANT> enumerator(enumerator_unknown);
        if (!enumerator)
        {
            return nullptr;
        }

        CComVariant item;
        while (true)
        {
            item.Clear();
            if (enumerator->Next(1, &item, nullptr) != S_OK)
            {
                break;
            }

            if (item.vt != VT_DISPATCH || !item.pdispVal)
            {
                continue;
            }

            CComQIPtr<IWebBrowserApp> browser(item.pdispVal);
            if (!browser)
            {
                continue;
            }

            SHANDLE_PTR browser_hwnd = 0;
            if (FAILED(browser->get_HWND(&browser_hwnd)) || reinterpret_cast<HWND>(browser_hwnd) != root)
            {
                continue;
            }

            if (active_tab == root)
            {
                // Un-tabbed Explorer: no tab child window, so the root window is the browser window.
                return QueryTopLevelShellBrowser(item.pdispVal);
            }

            CComPtr<IShellBrowser> shell_browser = QueryTopLevelShellBrowser(item.pdispVal);
            if (!shell_browser)
            {
                continue;
            }

            HWND content_window = nullptr;
            if (FAILED(shell_browser->GetWindow(&content_window)))
            {
                continue;
            }

            if (content_window == active_tab)
            {
                return shell_browser;
            }
        }

        return nullptr;
    }

    CComPtr<IFolderView> GetActiveFolderView(HWND foreground_window)
    {
        CComPtr<IShellBrowser> browser = FindShellBrowser(foreground_window);
        if (!browser)
        {
            return nullptr;
        }

        CComPtr<IShellView> view;
        if (FAILED(browser->QueryActiveShellView(&view)) || !view)
        {
            return nullptr;
        }

        return CComQIPtr<IFolderView>(view);
    }

    std::vector<FileItem> ReadItems(IFolderView* view, int flags)
    {
        std::vector<FileItem> result;
        if (!view)
        {
            return result;
        }

        CComPtr<IShellItemArray> items;
        if (FAILED(view->Items(static_cast<UINT>(flags), IID_PPV_ARGS(&items))) || !items)
        {
            return result;
        }

        DWORD count = 0;
        if (FAILED(items->GetCount(&count)))
        {
            return result;
        }

        for (DWORD index = 0; index < count; ++index)
        {
            CComPtr<IShellItem> item;
            if (FAILED(items->GetItemAt(index, &item)) || !item)
            {
                continue;
            }

            LPWSTR path = nullptr;
            if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) || !path)
            {
                continue;
            }

            result.push_back(FileItem::FromPath(path));
            CoTaskMemFree(path);
        }

        return result;
    }
}

std::vector<FileItem> shell_selection::GetSelectedItems(HWND foreground_window)
{
    if (!foreground_window || IsUserTyping(foreground_window))
    {
        return {};
    }

    return ReadItems(GetActiveFolderView(foreground_window), SVGIO_SELECTION);
}

std::vector<FileItem> shell_selection::GetAllItems(HWND foreground_window)
{
    if (!foreground_window || IsUserTyping(foreground_window))
    {
        return {};
    }

    return ReadItems(GetActiveFolderView(foreground_window), SVGIO_ALLVIEW | SVGIO_FLAG_VIEWORDER);
}
