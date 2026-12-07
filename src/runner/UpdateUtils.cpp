#include "pch.h"

#include "Generated Files/resource.h"

#include "ActionRunnerUtils.h"
#include "general_settings.h"
#include "trace.h"
#include "tray_icon.h"
#include "UpdateUtils.h"

#include <common/logger/logger.h>
#include <common/notifications/notifications.h>
#include <common/updating/installer.h>
#include <common/updating/updating.h>
#include <common/updating/updateState.h>
#include <common/utils/HttpClient.h>
#include <common/utils/process_path.h>
#include <common/utils/resources.h>
#include <common/utils/timeutil.h>
#include <common/version/version.h>

namespace
{
    constexpr int64_t UPDATE_CHECK_INTERVAL_MINUTES = 60 * 24;
    constexpr int64_t UPDATE_CHECK_AFTER_FAILED_INTERVAL_MINUTES = 60 * 2;

    // How many minor versions to suspend the toast notification (example: installed=0.60.0, suspend=2, next notification=0.63.*)
    // Attention: When changing this value please update the ADML file to.
    const int UPDATE_NOTIFICATION_TOAST_SUSPEND_MINOR_VERSION_COUNT = 2;

    // The per-user "include prerelease updates" opt-in. Stable updates are unaffected.
    bool effective_include_prerelease_updates()
    {
        return get_general_settings().includePrereleaseUpdates;
    }
}
using namespace notifications;
using namespace updating;

std::wstring AvailableVersionToWstring(const new_version_download_info& info)
{
    auto result = info.version.toWstring();
    if (info.is_prerelease)
    {
        result += L"-preview";
    }

    return result;
}

std::wstring CurrentVersionToNextVersion(const new_version_download_info& info)
{
    auto result = VersionHelper{ VERSION_MAJOR, VERSION_MINOR, VERSION_REVISION }.toWstring();
    result += L" \u2192 "; // Right arrow
    result += AvailableVersionToWstring(info);
    return result;
}

std::wstring UpdateAvailableMessage(const new_version_download_info& info)
{
    return info.is_prerelease ?
               GET_RESOURCE_STRING(IDS_GITHUB_NEW_PREVIEW_VERSION_AVAILABLE) :
               GET_RESOURCE_STRING(IDS_GITHUB_NEW_VERSION_AVAILABLE);
}

void ShowNewVersionAvailable(const new_version_download_info& info)
{
    remove_toasts_by_tag(UPDATING_PROCESS_TOAST_TAG);

    toast_params toast_params{ UPDATING_PROCESS_TOAST_TAG, false };
    std::wstring contents = UpdateAvailableMessage(info);
    contents += L'\n';
    contents += CurrentVersionToNextVersion(info);

    show_toast_with_activations(std::move(contents),
                                GET_RESOURCE_STRING(IDS_TOAST_TITLE),
                                {},
                                { link_button{ GET_RESOURCE_STRING(IDS_GITHUB_NEW_VERSION_UPDATE_NOW),
                                               L"peek2://update_now/" },
                                  link_button{ GET_RESOURCE_STRING(IDS_GITHUB_NEW_VERSION_MORE_INFO),
                                               L"peek2://open_overview/" } },
                                std::move(toast_params),
                                L"peek2://open_overview/");
}

void ShowOpenSettingsForUpdate(const new_version_download_info& info)
{
    remove_toasts_by_tag(UPDATING_PROCESS_TOAST_TAG);

    toast_params toast_params{ UPDATING_PROCESS_TOAST_TAG, false };

    std::vector<action_t> actions = {
        link_button{ GET_RESOURCE_STRING(IDS_GITHUB_NEW_VERSION_MORE_INFO),
                     L"peek2://open_overview/" },
    };
    auto contents = UpdateAvailableMessage(info);
    contents += L'\n';
    contents += AvailableVersionToWstring(info);
    show_toast_with_activations(std::move(contents),
                                GET_RESOURCE_STRING(IDS_TOAST_TITLE),
                                {},
                                std::move(actions),
                                std::move(toast_params),
                                L"peek2://open_overview/");
}

// The release ships a WiX bootstrapper instead of a separate updater executable, so the
// downloaded installer is launched directly. The per-user bundle does not need elevation.
// When nothing has been downloaded yet, the release page is opened instead of leaving the
// click without feedback.
void LaunchPeekUpdate()
{
    const std::filesystem::path updates = updating::get_pending_updates_path();
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(updates, ec))
    {
        const std::wstring installer = entry.path().wstring();
        std::wstring lower = installer;
        std::transform(lower.begin(), lower.end(), lower.begin(), ::towlower);
        if (!lower.ends_with(L".exe") || lower.find(L"peek2_setup") == std::wstring::npos)
        {
            continue;
        }

        // The updates folder is user-writable, so verify the exact bytes about to be launched and
        // keep the handle open (sharing denies write/delete) across the launch itself, so nothing
        // can swap the file between the check and the execution.
        wil::unique_hfile locked{ CreateFileW(installer.c_str(),
                                             GENERIC_READ,
                                             FILE_SHARE_READ,
                                             nullptr,
                                             OPEN_EXISTING,
                                             FILE_ATTRIBUTE_NORMAL,
                                             nullptr) };
        if (!locked)
        {
            Logger::error(L"Couldn't open the downloaded installer '{}' for verification (error {:#x})", installer, GetLastError());
            continue;
        }

        if (!verify_installer_trust(installer, locked.get()))
        {
            Logger::error(L"Refusing to launch the downloaded installer '{}'", installer);
            continue;
        }

        SHELLEXECUTEINFOW sei{ sizeof(sei) };
        sei.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
        sei.lpFile = installer.c_str();
        sei.nShow = SW_SHOWNORMAL;
        if (ShellExecuteExW(&sei))
        {
            return;
        }

        Logger::error(L"Couldn't launch the downloaded installer '{}' (error {:#x})", installer, GetLastError());
    }

    std::wstring url = UpdateState::read().releasePageUrl;
    if (url.empty())
    {
        url = L"https://github.com/anpho/Peek2/releases/latest";
    }

    SHELLEXECUTEINFOW sei{ sizeof(sei) };
    sei.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
    sei.lpFile = url.c_str();
    sei.nShow = SW_SHOWNORMAL;
    ShellExecuteExW(&sei);
}

bool IsMeteredConnection()
{
    using namespace winrt::Windows::Networking::Connectivity;
    ConnectionProfile internetConnectionProfile = NetworkInformation::GetInternetConnectionProfile();
    if (!internetConnectionProfile)
    {
        return false;
    }

    if (internetConnectionProfile.IsWwanConnectionProfile())
    {
        return true;
    }

    ConnectionCost connectionCost = internetConnectionProfile.GetConnectionCost();
    if (connectionCost.Roaming()
        || connectionCost.OverDataLimit()
        || connectionCost.NetworkCostType() == NetworkCostType::Fixed
        || connectionCost.NetworkCostType() == NetworkCostType::Variable)
    {
        return true;
    }

    return false;
}

void ProcessNewVersionInfo(const github_version_info& version_info,
                           UpdateState& state,
                           const bool download_update,
                           bool show_notifications)
{
    state.githubUpdateLastCheckedDate.emplace(timeutil::now());
    if (std::holds_alternative<version_up_to_date>(version_info))
    {
        state.state = UpdateState::upToDate;
        state.releasePageUrl = {};
        state.downloadedInstallerFilename = {};
        state.isPrerelease = false;
        Logger::trace(L"Version is up to date");
        dispatch_run_on_main_ui_thread([](PVOID) { set_tray_icon_update_available(false); }, nullptr);
        return;
    }
    const auto new_version_info = std::get<new_version_download_info>(version_info);
    state.releasePageUrl = new_version_info.release_page_uri.ToString().c_str();
    state.isPrerelease = new_version_info.is_prerelease;
    Logger::trace(L"Discovered new version {}", new_version_info.version.toWstring());

    const bool already_downloaded = state.state == UpdateState::readyToInstall && state.downloadedInstallerFilename == new_version_info.installer_filename;
    if (already_downloaded)
    {
        Logger::trace(L"New version is already downloaded");
        return;
    }

    // The toast notification is only shown when it is allowed. (We check only if
    // notifications are allowed. This is the case if we are triggered by the periodic check.)
    const bool disable_notification_setting = get_general_settings().showNewUpdatesToastNotification == false;
    if (show_notifications && disable_notification_setting)
    {
        Logger::info(L"There is a new update available or ready to install. But the toast notification is disabled by the setting.");
        show_notifications = false;
    }

    if (download_update)
    {
        Logger::trace(L"Downloading installer for a new version");

        // Cleanup old updates before downloading the latest
        updating::cleanup_updates();

        auto downloaded_installer = std::move(download_new_version_async(new_version_info)).get();
        if (downloaded_installer)
        {
            state.state = UpdateState::readyToInstall;
            state.downloadedInstallerFilename = new_version_info.installer_filename;
            Trace::UpdateDownloadCompleted(true, new_version_info.version.toWstring());
            dispatch_run_on_main_ui_thread([](PVOID) { set_tray_icon_update_available(true); }, nullptr);
            if (show_notifications)
            {
                ShowNewVersionAvailable(new_version_info);
            }
        }
        else
        {
            state.state = UpdateState::errorDownloading;
            state.downloadedInstallerFilename = {};
            Trace::UpdateDownloadCompleted(false, new_version_info.version.toWstring());
            Logger::error("Couldn't download new installer");
        }
    }
    else
    {
        Logger::trace(L"New version is ready to download, showing notification");
        state.state = UpdateState::readyToDownload;
        state.downloadedInstallerFilename = {};
        dispatch_run_on_main_ui_thread([](PVOID) { set_tray_icon_update_available(true); }, nullptr);
        if (show_notifications)
        {
            ShowOpenSettingsForUpdate(new_version_info);
        }
    }
}

void PeriodicUpdateWorker()
{
    for (;;)
    {
        auto state = UpdateState::read();
        int64_t sleep_minutes_till_next_update = UPDATE_CHECK_AFTER_FAILED_INTERVAL_MINUTES;
        if (state.githubUpdateLastCheckedDate.has_value())
        {
            int64_t last_checked_minutes_ago = timeutil::diff::in_minutes(timeutil::now(), *state.githubUpdateLastCheckedDate);
            if (last_checked_minutes_ago < 0)
            {
                last_checked_minutes_ago = UPDATE_CHECK_INTERVAL_MINUTES;
            }
            sleep_minutes_till_next_update = max(0, UPDATE_CHECK_INTERVAL_MINUTES - last_checked_minutes_ago);
        }

        std::this_thread::sleep_for(std::chrono::minutes{ sleep_minutes_till_next_update });

        // Auto download setting.
        const bool download_update = !IsMeteredConnection() && get_general_settings().downloadUpdatesAutomatically;

        bool version_info_obtained = false;
        try
        {
            const auto new_version_info = std::move(get_github_version_info_async(effective_include_prerelease_updates())).get();
            if (new_version_info.has_value())
            {
                version_info_obtained = true;
                bool updateAvailable = std::holds_alternative<new_version_download_info>(*new_version_info);
                std::wstring fromVersion = get_product_version();
                std::wstring toVersion = updateAvailable ? std::get<new_version_download_info>(*new_version_info).version.toWstring() : L"";
                Trace::UpdateCheckCompleted(true, updateAvailable, fromVersion, toVersion);
                ProcessNewVersionInfo(*new_version_info, state, download_update, true);
            }
            else
            {
                Trace::UpdateCheckCompleted(false, false, get_product_version(), L"");
                Logger::error(L"Couldn't obtain version info from github: {}", new_version_info.error());
            }
        }
        catch (...)
        {
            Logger::error("periodic_update_worker: error while processing version info");
        }

        if (version_info_obtained)
        {
            UpdateState::store([&](UpdateState& v) {
                v = std::move(state);
            });
        }
        else
        {
            std::this_thread::sleep_for(std::chrono::minutes{ UPDATE_CHECK_AFTER_FAILED_INTERVAL_MINUTES });
        }
    }
}

void CheckForUpdatesCallback()
{
    Logger::trace(L"Check for updates callback invoked");
    auto state = UpdateState::read();
    try
    {
        auto new_version_info = std::move(get_github_version_info_async(effective_include_prerelease_updates())).get();
        if (!new_version_info)
        {
            // We couldn't get a new version from github for some reason, log error
            state.state = UpdateState::networkError;
            Trace::UpdateCheckCompleted(false, false, get_product_version(), L"");
            Logger::error(L"Couldn't obtain version info from github: {}", new_version_info.error());
        }
        else
        {
            // Auto download setting
            const bool download_update = !IsMeteredConnection() && get_general_settings().downloadUpdatesAutomatically;

            bool updateAvailable = std::holds_alternative<new_version_download_info>(*new_version_info);
            std::wstring fromVersion = get_product_version();
            std::wstring toVersion = updateAvailable ? std::get<new_version_download_info>(*new_version_info).version.toWstring() : L"";
            Trace::UpdateCheckCompleted(true, updateAvailable, fromVersion, toVersion);
            ProcessNewVersionInfo(*new_version_info, state, download_update, false);
        }

        UpdateState::store([&](UpdateState& v) {
            v = std::move(state);
        });
    }
    catch (...)
    {
        Logger::error("CheckForUpdatesCallback: error while processing version info");
    }
}
