#include "pch.h"
#include "KeyboardHook.h"

#include "AppMessages.h"

LowLevelKeyboardHook* LowLevelKeyboardHook::s_active = nullptr;

namespace
{
    bool IsKeyDown(int key)
    {
        return (GetAsyncKeyState(key) & 0x8000) != 0;
    }
}

LowLevelKeyboardHook::~LowLevelKeyboardHook()
{
    Uninstall();
}

bool LowLevelKeyboardHook::Install(HWND target)
{
    if (m_hook)
    {
        return true;
    }

    m_target = target;
    s_active = this;
    m_hook = SetWindowsHookExW(WH_KEYBOARD_LL, HookProc, GetModuleHandleW(nullptr), 0);
    if (!m_hook)
    {
        s_active = nullptr;
        m_target = nullptr;
        return false;
    }

    return true;
}

void LowLevelKeyboardHook::Uninstall()
{
    if (m_hook)
    {
        UnhookWindowsHookEx(m_hook);
        m_hook = nullptr;
    }

    if (s_active == this)
    {
        s_active = nullptr;
    }

    m_target = nullptr;
}

LRESULT CALLBACK LowLevelKeyboardHook::HookProc(int code, WPARAM wparam, LPARAM lparam)
{
    LowLevelKeyboardHook* self = s_active;
    if (!self || code < 0 || !lparam)
    {
        return CallNextHookEx(nullptr, code, wparam, lparam);
    }

    if (wparam != WM_KEYDOWN && wparam != WM_SYSKEYDOWN)
    {
        return CallNextHookEx(self->m_hook, code, wparam, lparam);
    }

    if (self->m_blocked || GetForegroundWindow() != self->m_target)
    {
        return CallNextHookEx(self->m_hook, code, wparam, lparam);
    }

    const auto* info = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lparam);
    const bool control = IsKeyDown(VK_CONTROL);
    const bool alt = (info->flags & LLKHF_ALTDOWN) != 0 || IsKeyDown(VK_MENU);
    const bool shift = IsKeyDown(VK_SHIFT);
    const bool windows = IsKeyDown(VK_LWIN) || IsKeyDown(VK_RWIN);

    WPARAM command = 0;
    if (control && !alt && !shift && !windows && info->vkCode == 'W')
    {
        command = KEY_COMMAND_CLOSE;
    }
    else if (!control && !alt && !shift && !windows && info->vkCode == VK_ESCAPE)
    {
        command = KEY_COMMAND_CLOSE;
    }
    else if (!control && !alt && !shift && !windows && info->vkCode == VK_SPACE)
    {
        // Space toggles the preview off while it is the foreground window, matching the
        // Explorer-side hotkey. The key is swallowed so child preview windows never see it.
        command = KEY_COMMAND_CLOSE;
    }
    else if (!control && alt && !shift && !windows && info->vkCode == VK_LEFT)
    {
        command = KEY_COMMAND_PREVIOUS;
    }
    else if (!control && alt && !shift && !windows && info->vkCode == VK_RIGHT)
    {
        command = KEY_COMMAND_NEXT;
    }
    else if (!control && !alt && !shift && !windows && info->vkCode == VK_DELETE)
    {
        command = KEY_COMMAND_DELETE;
    }

    if (command != 0)
    {
        PostMessageW(self->m_target, WM_APP_KEY_COMMAND, command, 0);
        return 1;
    }

    return CallNextHookEx(self->m_hook, code, wparam, lparam);
}
