#pragma once

// Installs a WH_KEYBOARD_LL hook so Peek keeps working while a child window owns
// keyboard focus (for example a shell preview handler hosted out-of-process).
// Only Ctrl+W, Escape, and Alt+Left/Right are intercepted, and only while Peek is
// the foreground window.
class LowLevelKeyboardHook
{
public:
    LowLevelKeyboardHook() = default;
    ~LowLevelKeyboardHook();

    LowLevelKeyboardHook(const LowLevelKeyboardHook&) = delete;
    LowLevelKeyboardHook& operator=(const LowLevelKeyboardHook&) = delete;

    bool Install(HWND target);
    void Uninstall();
    void SetBlocked(bool blocked) { m_blocked = blocked; }

private:
    static LRESULT CALLBACK HookProc(int code, WPARAM wparam, LPARAM lparam);

    static LowLevelKeyboardHook* s_active;
    HWND m_target = nullptr;
    HHOOK m_hook = nullptr;
    bool m_blocked = false;
};
