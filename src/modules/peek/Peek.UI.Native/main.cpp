#include "pch.h"

#include "AutoStart.h"
#include "Localization.h"
#include "PeekWindow.h"
#include "Settings/PeekSettings.h"
#include "SettingsWindow.h"
#include "Trace.h"


#include <roapi.h>

#include <shellapi.h>
#include <stop_token>
#include <thread>

namespace
{
    class NamedEventWaiter
    {
    public:
        NamedEventWaiter(HWND target, const wchar_t* event_name, UINT message) :
            m_target(target),
            m_event(CreateEventW(nullptr, FALSE, FALSE, event_name)),
            m_message(message)
        {
            if (m_event)
            {
                m_thread = std::jthread([this](std::stop_token token) {
                    while (!token.stop_requested())
                    {
                        if (WaitForSingleObject(m_event, 200) == WAIT_OBJECT_0)
                        {
                            PostMessageW(m_target, m_message, 0, 0);
                        }
                    }
                });
            }
        }

        NamedEventWaiter(const NamedEventWaiter&) = delete;
        NamedEventWaiter& operator=(const NamedEventWaiter&) = delete;

        ~NamedEventWaiter()
        {
            if (m_thread.joinable())
            {
                m_thread.request_stop();
                m_thread.join();
            }

            if (m_event)
            {
                CloseHandle(m_event);
            }
        }

    private:
        HWND m_target = nullptr;
        HANDLE m_event = nullptr;
        UINT m_message = 0;
        std::jthread m_thread;
    };

    class RunnerWatcher
    {
    public:
        RunnerWatcher(HWND target, DWORD process_id) :
            m_target(target),
            m_process(OpenProcess(SYNCHRONIZE, FALSE, process_id))
        {
            if (m_process)
            {
                m_thread = std::jthread([this](std::stop_token token) {
                    while (!token.stop_requested())
                    {
                        if (WaitForSingleObject(m_process, 200) == WAIT_OBJECT_0)
                        {
                            PostMessageW(m_target, WM_APP_RUNNER_EXIT, 0, 0);
                            return;
                        }
                    }
                });
            }
        }

        RunnerWatcher(const RunnerWatcher&) = delete;
        RunnerWatcher& operator=(const RunnerWatcher&) = delete;

        ~RunnerWatcher()
        {
            if (m_thread.joinable())
            {
                m_thread.request_stop();
                m_thread.join();
            }

            if (m_process)
            {
                CloseHandle(m_process);
            }
        }

        bool IsValid() const
        {
            return m_process != nullptr;
        }

    private:
        HWND m_target = nullptr;
        HANDLE m_process = nullptr;
        std::jthread m_thread;
    };

    struct CommandLine
    {
        bool runner_mode = false;
        bool settings_mode = false;
        bool set_start_at_login = false;
        bool clear_start_at_login = false;
        DWORD runner_pid = 0;
        std::vector<FileItem> items;
    };

    CommandLine ParseCommandLine()
    {
        CommandLine result;

        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (!argv)
        {
            return result;
        }

        std::vector<std::wstring> arguments;
        for (int index = 1; index < argc; ++index)
        {
            arguments.emplace_back(argv[index]);
        }

        LocalFree(argv);

        if (arguments.size() == 1 && _wcsicmp(arguments[0].c_str(), L"--settings") == 0)
        {
            result.settings_mode = true;
            return result;
        }

        // The auto start entry can be switched from the command line, which is handy for the
        // installer and for testing.
        if (arguments.size() == 1 && _wcsicmp(arguments[0].c_str(), L"--start-at-login") == 0)
        {
            result.set_start_at_login = true;
            return result;
        }

        if (arguments.size() == 1 && _wcsicmp(arguments[0].c_str(), L"--no-start-at-login") == 0)
        {
            result.clear_start_at_login = true;
            return result;
        }

        if (arguments.size() == 2 && _wcsicmp(arguments[0].c_str(), L"--runner-pid") == 0)
        {
            wchar_t* end = nullptr;
            const unsigned long pid = wcstoul(arguments[1].c_str(), &end, 10);
            if (end && *end == L'\0' && pid != 0)
            {
                result.runner_mode = true;
                result.runner_pid = static_cast<DWORD>(pid);
                return result;
            }

            return result;
        }

        for (const auto& argument : arguments)
        {
            std::error_code ec;
            const std::filesystem::path path = std::filesystem::absolute(argument, ec);
            if (ec || !std::filesystem::exists(path, ec))
            {
                continue;
            }

            result.items.push_back(FileItem::FromPath(path));
        }

        return result;
    }
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int)
{
    // The language of the user interface has to be set before the first window is created,
    // otherwise the system loads the strings of the wrong language.
    i18n::ApplyLanguage();

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    const HRESULT com_result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(com_result))
    {
        return 1;
    }

    // The Windows Runtime is used by the PDF preview (Windows.Data.Pdf). It shares the
    // apartment with COM, so it is initialized on the same thread.
    const HRESULT winrt_result = RoInitialize(RO_INIT_SINGLETHREADED);
    const bool winrt_initialized = SUCCEEDED(winrt_result);

    INITCOMMONCONTROLSEX controls{ sizeof(controls), ICC_WIN95_CLASSES | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&controls);

    _Module.Init(nullptr, instance);

    const auto command_line = ParseCommandLine();
    const bool cli_mode = !command_line.items.empty();

    if (command_line.set_start_at_login || command_line.clear_start_at_login)
    {
        const bool enabled = command_line.set_start_at_login;
        const bool updated = autostart::SetEnabled(enabled);
        _Module.Term();
        if (winrt_initialized)
        {
            RoUninitialize();
        }

        CoUninitialize();
        return updated ? 0 : 1;
    }

    if (command_line.settings_mode)
    {
        // Only one settings window may exist. A named mutex outlives the modal
        // loop (the handle is deliberately left open; Windows releases it when
        // the process exits), so a second launch sees ERROR_ALREADY_EXISTS and
        // quits instead of opening another window.
        HANDLE singleton = CreateMutexW(nullptr, TRUE, L"Local\\Peek2.Settings.SingleInstance");
        if (!singleton || GetLastError() == ERROR_ALREADY_EXISTS)
        {
            if (singleton)
            {
                CloseHandle(singleton);
            }
            _Module.Term();
            if (winrt_initialized)
            {
                RoUninitialize();
            }

            CoUninitialize();
            return 0;
        }

        SettingsWindow settings_window;
        settings_window.ShowModal(nullptr);
        _Module.Term();
        if (winrt_initialized)
        {
            RoUninitialize();
        }

        CoUninitialize();
        return 0;
    }

    if (command_line.runner_mode == false && cli_mode == false && GetCommandLineW())
    {
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        const bool has_arguments = argv && argc > 1;
        if (argv)
        {
            LocalFree(argv);
        }

        if (has_arguments)
        {
            _Module.Term();
            if (winrt_initialized)
            {
                RoUninitialize();
            }

            CoUninitialize();
            return 2;
        }
    }

    int result = 0;
    {
        PeekSettings settings = PeekSettings::Load();
        PeekWindow window;
        if (!window.Create(settings))
        {
            _Module.Term();
            if (winrt_initialized)
            {
                RoUninitialize();
            }

            CoUninitialize();
            return 1;
        }


        std::optional<NamedEventWaiter> show_waiter;
        std::optional<NamedEventWaiter> terminate_waiter;
        std::optional<RunnerWatcher> runner_watcher;

        if (cli_mode)
        {
            window.ShowItems(command_line.items, 0, true);
        }
        else
        {
            show_waiter.emplace(window.m_hWnd, CommonSharedConstants::SHOW_PEEK_SHARED_EVENT, WM_APP_SHOW_PEEK);
            terminate_waiter.emplace(window.m_hWnd, CommonSharedConstants::TERMINATE_PEEK_SHARED_EVENT, WM_APP_TERMINATE_PEEK);

            if (command_line.runner_mode)
            {
                runner_watcher.emplace(window.m_hWnd, command_line.runner_pid);
                if (!runner_watcher->IsValid())
                {
                    result = 2;
                }
            }
        }

        if (result == 0)
        {
            CMessageLoop loop;
            _Module.AddMessageLoop(&loop);
            result = loop.Run();
            _Module.RemoveMessageLoop();
        }

        runner_watcher.reset();
        terminate_waiter.reset();
        show_waiter.reset();
    }

    _Module.Term();
    if (winrt_initialized)
    {
        RoUninitialize();
    }

    CoUninitialize();
    return result;
}
