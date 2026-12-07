#pragma once

#include <optional>
#include <string>
#include <filesystem>
#include <variant>
#include <winrt/Windows.Foundation.h>
#include <expected>

#include <common/version/helper.h>
#include <wil/coroutine.h>

namespace updating
{
    using winrt::Windows::Foundation::Uri;
    struct version_up_to_date
    {
    };
    struct new_version_download_info
    {
        Uri release_page_uri = nullptr;
        VersionHelper version{ 0, 0, 0, 0 };
        Uri installer_download_url = nullptr;
        std::wstring installer_filename;
        bool is_prerelease = false;
    };
    using github_version_info = std::variant<new_version_download_info, version_up_to_date>;
    using github_version_result = std::expected<github_version_info, std::wstring>;

    wil::task<github_version_result> get_github_version_info_async(bool include_prerelease = false);
    wil::task<std::optional<std::filesystem::path>> download_new_version_async(new_version_download_info new_version);
    std::filesystem::path get_pending_updates_path();
    void cleanup_updates();

    // non-localized
    // The release ships a single setup executable for every install scope, so both names
    // resolve to it. The architecture is matched separately by the caller.
    constexpr inline std::wstring_view INSTALLER_FILENAME_PATTERN = L"peek2_setup";
    constexpr inline std::wstring_view INSTALLER_FILENAME_PATTERN_USER = L"peek2_setup";
}
