#pragma once

#include <filesystem>
#include <string>

namespace preview
{
    // Reads a text file and turns it into text.
    //
    // The encoding is taken from the bytes of the file: a mark of the byte order
    // tells whether the file is written in utf-16 (little or big endian), otherwise
    // utf-8 is assumed and the code page of the system is used when the file is not
    // valid utf-8.
    // When the status is given, it holds the reason why the file could not be
    // read.
    std::wstring ReadTextFile(const std::filesystem::path& path, std::wstring* status = nullptr);
}
