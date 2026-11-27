#pragma once

#include "Model/FileItem.h"

namespace shell_selection
{
    std::vector<FileItem> GetSelectedItems(HWND foreground_window);
    std::vector<FileItem> GetAllItems(HWND foreground_window);
}
