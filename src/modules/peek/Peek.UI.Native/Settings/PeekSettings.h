#pragma once

struct PeekSettings
{
    bool always_on_top = false;
    bool show_taskbar_icon = true;
    bool close_after_losing_focus = false;
    bool confirm_file_delete = true;
    bool show_file_preview_tooltip = true;
    bool auto_play_media = true;
    bool log_enabled = false;

    static PeekSettings Load();

    // Full path of the Peek settings file (created on demand by Save).
    static std::wstring FilePath();

    // Writes every known property back, preserving unrelated keys and the surrounding schema.
    void Save() const;
};
