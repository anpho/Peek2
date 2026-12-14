#pragma once

#include "Model/FileItem.h"

#include <string>

// Builds the text shown by the floating "i" button of the preview toolbars.
// Lines are separated by L'\n' so a standard tooltip control can display them
// without a dedicated popup window.
//
// The information is gathered once per file (the caller caches the result):
// name, path and size for every file, plus dimensions/duration, EXIF tags or
// digital signature data where the Shell and WinTrust can provide them.
namespace file_info_tip
{
    std::wstring Build(const FileItem& item);
}
