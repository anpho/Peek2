#pragma once

#include <common/updating/updating.h>

void PeriodicUpdateWorker();
void CheckForUpdatesCallback();

namespace cmdArg
{
    // Kept for the toast activation URI. There is no separate updater executable in this
    // build: the downloaded bootstrapper is launched directly.
    const inline wchar_t* UPDATE_NOW_LAUNCH_STAGE1 = L"-update_now";

    const inline wchar_t* UPDATE_REPORT_SUCCESS = L"-report_update_success";
}

// Runs the downloaded installer, or opens the release page when nothing was downloaded.
void LaunchPeekUpdate();
