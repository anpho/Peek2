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

    bool CaretVisible(HWND foreground_window)
    {
        GUITHREADINFO info{};
        info.cbSize = sizeof(info);
        if (!GetGUIThreadInfo(GetWindowThreadProcessId(foreground_window, nullptr), &info))
        {
            return false;
        }

        if ((info.flags & GUI_CARETBLINKING) == 0 || !info.hwndFocus)
        {
            return false;
        }

        wchar_t class_name[64]{};
        if (GetClassNameW(info.hwndFocus, class_name, ARRAYSIZE(class_name)) == 0)
        {
            return false;
        }

        return wcsstr(class_name, L"Edit") != nullptr || wcsstr(class_name, L"Input") != nullptr;
    }

    CComPtr<IDispatch> FindShellDispatch(HWND foreground_window)
    {
        CComPtr<IShellWindows> shell_windows;
        if (FAILED(shell_windows.CoCreateInstance(CLSID_ShellWindows)))
        {
            return nullptr;
        }

        if (IsDesktopWindow(foreground_window))
        {
            CComPtr<IDispatch> desktop;
            VARIANT location{};
            location.vt = VT_I4;
            location.lVal = CSIDL_DESKTOP;
            long hwnd = 0;
            if (SUCCEEDED(shell_windows->FindWindowSW(&location, nullptr, SWC_DESKTOP, &hwnd, SWFO_NEEDDISPATCH, &desktop)))
            {
                return desktop;
            }

            return nullptr;
        }

        const HWND root = GetRootWindow(foreground_window);
        CComPtr<IUnknown> enumerator_unknown;
        if (FAILED(shell_windows->_NewEnum(&enumerator_unknown)))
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

            CComQIPtr<IWebBrowserApp> browser(item.pdispVal);
            if (browser)
            {
                SHANDLE_PTR hwnd = 0;
                if (SUCCEEDED(browser->get_HWND(&hwnd)) && reinterpret_cast<HWND>(hwnd) == root)
                {
                    CComPtr<IDispatch> result = item.pdispVal;
                    return result;
                }
            }
        }

        return nullptr;
    }

    CComPtr<IFolderView> GetActiveFolderView(HWND foreground_window)
    {
        auto dispatch = FindShellDispatch(foreground_window);
        if (!dispatch)
        {
            return nullptr;
        }

        CComQIPtr<IServiceProvider> service_provider(dispatch);
        if (!service_provider)
        {
            return nullptr;
        }

        CComPtr<IShellBrowser> browser;
        if (FAILED(service_provider->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser))))
        {
            return nullptr;
        }

        CComPtr<IShellView> view;
        if (FAILED(browser->QueryActiveShellView(&view)))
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
    if (!foreground_window || CaretVisible(foreground_window))
    {
        return {};
    }

    return ReadItems(GetActiveFolderView(foreground_window), SVGIO_SELECTION);
}

std::vector<FileItem> shell_selection::GetAllItems(HWND foreground_window)
{
    if (!foreground_window || CaretVisible(foreground_window))
    {
        return {};
    }

    return ReadItems(GetActiveFolderView(foreground_window), SVGIO_ALLVIEW);
}
