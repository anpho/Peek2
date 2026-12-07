#include "pch.h"
#include "AutoStart.h"

namespace
{
    constexpr wchar_t kRunnerName[] = L"Peek2.exe";

    // Runner switches. The runner handles them before its single-instance check, so the
    // request takes effect whether or not it is already running.
    constexpr wchar_t kEnableSwitch[] = L"--set-autostart";
    constexpr wchar_t kDisableSwitch[] = L"--clear-autostart";
    constexpr wchar_t kStatusSwitch[] = L"--autostart-status";

    // How long the dialog waits for the runner to answer before giving up.
    constexpr DWORD kRunnerTimeoutMs = 20000;

    // Runs the runner with a single switch and returns its exit code, or -1 when the process
    // could not be started or did not finish in time.
    int RunRunner(const wchar_t* argument)
    {
        const std::wstring executable = autostart::RunnerExecutable();
        if (executable.empty())
        {
            return -1;
        }

        std::wstring command = L"\"" + executable + L"\" " + argument;

        STARTUPINFOW startup{ sizeof(startup) };
        startup.dwFlags = STARTF_USESHOWWINDOW;
        startup.wShowWindow = SW_HIDE;

        PROCESS_INFORMATION process{};
        if (!CreateProcessW(nullptr,
                            command.data(),
                            nullptr,
                            nullptr,
                            FALSE,
                            CREATE_NO_WINDOW,
                            nullptr,
                            nullptr,
                            &startup,
                            &process))
        {
            return -1;
        }

        const DWORD wait = WaitForSingleObject(process.hProcess, kRunnerTimeoutMs);

        DWORD exit_code = static_cast<DWORD>(-1);
        if (wait == WAIT_OBJECT_0)
        {
            GetExitCodeProcess(process.hProcess, &exit_code);
        }

        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);

        return static_cast<int>(exit_code);
    }
}

std::wstring autostart::RunnerExecutable()
{
    wchar_t path[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, path, ARRAYSIZE(path)) == 0)
    {
        return {};
    }

    const std::filesystem::path current{ path };
    const std::filesystem::path directory = current.parent_path();

    // The runner lives in the directory above the preview executable and is the process that
    // keeps the hotkey and the tray icon alive, so it is the one that must start at logon.
    std::error_code ec;
    const std::filesystem::path runner = directory.parent_path() / kRunnerName;
    if (std::filesystem::exists(runner, ec))
    {
        return runner.wstring();
    }

    return current.wstring();
}

bool autostart::IsEnabled()
{
    return RunRunner(kStatusSwitch) == 0;
}

bool autostart::SetEnabled(bool enabled)
{
    return RunRunner(enabled ? kEnableSwitch : kDisableSwitch) == 0;
}
