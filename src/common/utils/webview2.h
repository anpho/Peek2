#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <string>

// Detects the machine-wide (Evergreen) WebView2 Runtime without loading the
// WebView2 loader. The installer uses the same registry keys, so all three
// consumers (installer, runner and preview) agree on whether the runtime is
// present.
namespace webview2
{
    // The component id of the WebView2 Runtime in EdgeUpdate.
    constexpr const wchar_t* kRuntimeClientId =
        L"SOFTWARE\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}";

    inline bool ReadRuntimeVersion(HKEY root, REGSAM view, std::wstring& version)
    {
        HKEY key = nullptr;
        if (RegOpenKeyExW(root, kRuntimeClientId, 0, KEY_READ | view, &key) != ERROR_SUCCESS)
        {
            return false;
        }

        wchar_t buffer[64]{};
        DWORD size = sizeof(buffer);
        const LONG result = RegQueryValueExW(key,
                                             L"pv",
                                             nullptr,
                                             nullptr,
                                             reinterpret_cast<BYTE*>(buffer),
                                             &size);
        RegCloseKey(key);

        if (result != ERROR_SUCCESS)
        {
            return false;
        }

        version = buffer;
        return !version.empty();
    }

    // Returns the version of the installed WebView2 Runtime, or an empty string
    // when no runtime is available. Checks both 64/32-bit machine views and the
    // per-user installation.
    inline std::wstring InstalledRuntimeVersion()
    {
        std::wstring version;
        if (ReadRuntimeVersion(HKEY_LOCAL_MACHINE, 0, version) ||
            ReadRuntimeVersion(HKEY_LOCAL_MACHINE, KEY_WOW64_32KEY, version) ||
            ReadRuntimeVersion(HKEY_CURRENT_USER, 0, version))
        {
            return version;
        }

        return {};
    }

    inline bool IsRuntimeAvailable()
    {
        return !InstalledRuntimeVersion().empty();
    }
}
