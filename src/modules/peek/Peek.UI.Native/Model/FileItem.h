#pragma once

#include <filesystem>
#include <string>

struct FileItem
{
    std::filesystem::path path;
    std::wstring name;
    bool is_folder = false;

    static FileItem FromPath(const std::filesystem::path& path)
    {
        FileItem item;
        item.path = path;
        item.name = path.filename().wstring();
        if (item.name.empty())
        {
            item.name = path.wstring();
        }

        std::error_code ec;
        item.is_folder = std::filesystem::is_directory(path, ec);
        return item;
    }

    bool IsValid() const
    {
        return !path.empty();
    }
};
