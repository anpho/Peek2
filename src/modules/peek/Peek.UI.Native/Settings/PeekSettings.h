#pragma once

struct PeekSettings
{
    bool always_on_top = false;
    bool show_taskbar_icon = true;
    bool close_after_losing_focus = false;
    bool confirm_file_delete = true;
    bool show_file_preview_tooltip = true;

    static PeekSettings Load();
    void SaveConfirmFileDelete(bool value) const;
};
