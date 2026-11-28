#include "pch.h"
#include "AutoStart.h"

namespace
{
    constexpr wchar_t kRunKeyPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    constexpr wchar_t kRunnerName[] = L"PowerToys.exe";

    // Extracts the path of a command line like "\"C:\Program Files\Peek\Peek.exe\" --settings".
    std::wstring CommandPath(const std::wstring& command)
    {
        size_t start = 0;
        if (!command.empty() && command.front() == L'"')
        {
            start = 1;
            const size_t end = command.find(L'"', start);
            if (end == std::wstring::npos)
            {
                return {};
            }

            return command.substr(start, end - start);
        }

        const size_t end = command.find(L' ');
        return command.substr(0, end);
    }

    bool SamePath(const std::wstring& left, const std::wstring& right)
    {
        if (left.empty() || right.empty())
        {
            return false;
        }

        return _wcsicmp(left.c_str(), right.c_str()) == 0;
    }
}

std::wstring autostart::TargetExecutable()
{
    wchar_t path[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, path, ARRAYSIZE(path)) == 0)
    {
        return {};
    }

    const std::filesystem::path current{ path };
    const std::filesystem::path directory = current.parent_path();

    // The runner lives in the directory above the preview executable and is the process that
    // keeps the hotkey and the tray icon alive.
    std::error_code ec;
    const std::filesystem::path runner = directory.parent_path() / kRunnerName;
    if (std::filesystem::exists(runner, ec))
    {
        return runner.wstring();
    }

    return current.wstring();
}

std::wstring autostart::TargetCommand()
{
    const std::wstring executable = TargetExecutable();
    if (executable.empty())
    {
        return {};
    }

    return L"\"" + executable + L"\"";
}

bool autostart::IsEnabled()
{
    const std::wstring command = TargetCommand();
    if (command.empty())
    {
        return false;
    }

    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKeyPath, 0, KEY_READ, &key) != ERROR_SUCCESS)
    {
        return false;
    }

    DWORD type = 0;
    DWORD size = 0;
    if (RegQueryValueExW(key, kValueName, nullptr, &type, nullptr, &size) != ERROR_SUCCESS ||
        (type != REG_SZ && type != REG_EXPAND_SZ) || size == 0)
    {
        RegCloseKey(key);
        return false;
    }

    std::wstring value(size / sizeof(wchar_t) + 1, L'\0');
    DWORD written = static_cast<DWORD>((value.size()) * sizeof(wchar_t));
    if (RegQueryValueExW(key,
                         kValueName,
                         nullptr,
                         &type,
                         reinterpret_cast<LPBYTE>(value.data()),
                         &written) != ERROR_SUCCESS)
    {
        RegCloseKey(key);
        return false;
    }

    RegCloseKey(key);

    value.resize(wcslen(value.c_str()));
    return SamePath(CommandPath(value), TargetExecutable());
}

bool autostart::SetEnabled(bool enabled)
{
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER,
                        kRunKeyPath,
                        0,
                        nullptr,
                        REG_OPTION_NON_VOLATILE,
                        KEY_SET_VALUE,
                        nullptr,
                        &key,
                        nullptr) != ERROR_SUCCESS)
    {
        return false;
    }

    LSTATUS status = ERROR_SUCCESS;
    if (enabled)
    {
        const std::wstring command = TargetCommand();
        if (command.empty())
        {
            RegCloseKey(key);
            return false;
        }

        status = RegSetValueExW(key,
                                kValueName,
                                0,
                                REG_SZ,
                                reinterpret_cast<const BYTE*>(command.c_str()),
                                static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
    }
    else
    {
        status = RegDeleteValueW(key, kValueName);
        if (status == ERROR_FILE_NOT_FOUND)
        {
            status = ERROR_SUCCESS;
        }
    }

    RegCloseKey(key);
    return status == ERROR_SUCCESS;
}
