#include "pch.h"
#include "trace.h"

#include <common/Telemetry/TraceBase.h>

TRACELOGGING_DEFINE_PROVIDER(
    g_hProvider,
    "anpho.Peek2",
    // {EAE10ED3-5349-40D0-A76F-A87440E4F2D1}
    (0xeae10ed3, 0x5349, 0x40d0, 0xa7, 0x6f, 0xa8, 0x74, 0x40, 0xe4, 0xf2, 0xd1),
    TraceLoggingOptionProjectTelemetry());

// Log if the user has Peek enabled or disabled
void Trace::EnablePeek(const bool enabled) noexcept
{
    TraceLoggingWriteWrapper(
        g_hProvider,
        "Peek_EnablePeek",
        ProjectTelemetryPrivacyDataTag(ProjectTelemetryTag_ProductAndServicePerformance),
        TraceLoggingKeyword(PROJECT_KEYWORD_MEASURE),
        TraceLoggingBoolean(enabled, "Enabled"));
}

// Log if the user has invoked Peek
void Trace::PeekInvoked() noexcept
{
    TraceLoggingWriteWrapper(
        g_hProvider,
        "Peek_InvokePeek",
        ProjectTelemetryPrivacyDataTag(ProjectTelemetryTag_ProductAndServicePerformance),
        TraceLoggingKeyword(PROJECT_KEYWORD_MEASURE));
}

// Event to send settings telemetry.
void Trace::SettingsTelemetry(PowertoyModuleIface::Hotkey& hotkey) noexcept
{
    std::wstring hotKeyStr =
        std::wstring(hotkey.win ? L"Win + " : L"") +
        std::wstring(hotkey.ctrl ? L"Ctrl + " : L"") +
        std::wstring(hotkey.shift ? L"Shift + " : L"") +
        std::wstring(hotkey.alt ? L"Alt + " : L"") +
        std::wstring(L"VK ") + std::to_wstring(hotkey.key);

    TraceLoggingWriteWrapper(
        g_hProvider,
        "Peek_Settings",
        ProjectTelemetryPrivacyDataTag(ProjectTelemetryTag_ProductAndServicePerformance),
        TraceLoggingKeyword(PROJECT_KEYWORD_MEASURE),
        TraceLoggingWideString(hotKeyStr.c_str(), "HotKey"));
}

void Trace::SpaceModeEnabled(bool enabled) noexcept
{
    TraceLoggingWriteWrapper(
        g_hProvider,
        "Peek_SpaceModeEnabled",
        ProjectTelemetryPrivacyDataTag(ProjectTelemetryTag_ProductAndServicePerformance),
        TraceLoggingKeyword(PROJECT_KEYWORD_MEASURE),
        TraceLoggingBoolean(enabled, "Enabled"));
}
