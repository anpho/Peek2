#pragma once

#include <string>

// Start at login.
//
// The entry is written to the "Run" key of the current user, so it does not need any
// privileges and does not affect the other users of the machine.
namespace autostart
{
    // The name of the registry value under HKEY_CURRENT_USER\...\Run.
    inline constexpr wchar_t kValueName[] = L"PowerToys.Peek";

    // The executable that is started when the user logs on.
    //
    // The preview itself is started by the runner, which also owns the tray icon and the
    // hotkey. The runner is started when it can be found next to the preview executable,
    // otherwise the preview executable is used.
    std::wstring TargetExecutable();

    // The command line of the entry, ready to be written to the registry.
    std::wstring TargetCommand();

    // Whether the entry exists and points to the current installation.
    bool IsEnabled();

    // Adds or removes the entry.
    bool SetEnabled(bool enabled);
}
