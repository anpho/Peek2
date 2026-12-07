#pragma once

bool is_auto_start_task_active_for_this_user();
bool create_auto_start_task_for_this_user(bool runElevated);
bool delete_auto_start_task_for_this_user();

// Removes the logon entry that older versions wrote to the per-user Run key. The Task
// Scheduler task is the only auto-start mechanism now; keeping both would start a second
// runner at every logon.
void remove_legacy_run_key_auto_start();
