#pragma once

#include <string>

// Start at login.
//
// The logon entry is a Task Scheduler task owned by the runner: it is the only place that
// knows how to register it (silent switch, run level, security descriptor). The settings
// dialog forwards the request to the runner instead of writing an entry of its own, so a
// machine has exactly one auto-start mechanism and no per-user "Run" key to keep in sync.
namespace autostart
{
    // Appended to the logon command so the runner starts without opening a window.
    inline constexpr wchar_t kSilentArgument[] = L"-silent";

    // The runner executable, which owns the logon task, the tray icon and the hotkey.
    //
    // The runner lives in the directory above the preview executable. The preview is used as
    // a fallback when the runner cannot be found.
    std::wstring RunnerExecutable();

    // Whether the logon task exists and is enabled.
    bool IsEnabled();

    // Asks the runner to create or remove the logon task.
    bool SetEnabled(bool enabled);
}
