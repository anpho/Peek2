#include "pch.h"
#include "PeekSettings.h"

#include <common/utils/json.h>

namespace
{
    bool ReadBool(const json::JsonObject& properties, const wchar_t* name, bool fallback)
    {
        try
        {
            if (!properties.HasKey(name))
            {
                return fallback;
            }

            const auto property = properties.GetNamedObject(name);
            if (!property.HasKey(L"value"))
            {
                return fallback;
            }

            return property.GetNamedBoolean(L"value");
        }
        catch (...)
        {
            return fallback;
        }
    }

    json::JsonObject MakeBoolProperty(bool value)
    {
        json::JsonObject property;
        property.SetNamedValue(L"value", json::JsonValue::CreateBooleanValue(value));
        return property;
    }
}

PeekSettings PeekSettings::Load()
{
    PeekSettings result;

    try
    {
        const auto settings = PTSettingsHelper::load_module_settings(L"Peek");
        if (!settings.HasKey(L"properties"))
        {
            return result;
        }

        const auto properties = settings.GetNamedObject(L"properties");
        result.always_on_top = ReadBool(properties, L"AlwaysOnTop", result.always_on_top);
        result.show_taskbar_icon = ReadBool(properties, L"ShowTaskbarIcon", result.show_taskbar_icon);
        result.close_after_losing_focus = ReadBool(properties, L"CloseAfterLosingFocus", result.close_after_losing_focus);
        result.confirm_file_delete = ReadBool(properties, L"ConfirmFileDelete", result.confirm_file_delete);
        result.show_file_preview_tooltip = ReadBool(properties, L"ShowFilePreviewTooltip", result.show_file_preview_tooltip);
    }
    catch (...)
    {
        // Missing or malformed settings file: keep defaults.
    }

    return result;
}

void PeekSettings::SaveConfirmFileDelete(bool value) const
{
    try
    {
        auto settings = PTSettingsHelper::load_module_settings(L"Peek");
        if (!settings.HasKey(L"properties"))
        {
            return;
        }

        auto properties = settings.GetNamedObject(L"properties");
        properties.SetNamedValue(L"ConfirmFileDelete", MakeBoolProperty(value));
        settings.SetNamedValue(L"properties", properties);
        PTSettingsHelper::save_module_settings(L"Peek", settings);
    }
    catch (...)
    {
        // Settings are best-effort; do not fail the preview window.
    }
}
