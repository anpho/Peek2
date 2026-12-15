#include "pch.h"
#include "PeekSettings.h"
#include "JsonValue.h"

#include <cstdlib>
#include <fstream>
#include <iterator>

namespace
{
    bool ReadUtf8File(const std::wstring& path, std::wstring& text)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file.is_open())
        {
            return false;
        }

        const std::string bytes{ std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
        if (bytes.empty())
        {
            return false;
        }

        const int length = MultiByteToWideChar(CP_UTF8,
                                               0,
                                               bytes.data(),
                                               static_cast<int>(bytes.size()),
                                               nullptr,
                                               0);
        if (length <= 0)
        {
            return false;
        }

        text.resize(static_cast<size_t>(length));
        MultiByteToWideChar(CP_UTF8,
                            0,
                            bytes.data(),
                            static_cast<int>(bytes.size()),
                            text.data(),
                            length);
        return true;
    }

    bool WriteUtf8File(const std::wstring& path, const std::wstring& text)
    {
        const int length = WideCharToMultiByte(CP_UTF8,
                                               0,
                                               text.c_str(),
                                               static_cast<int>(text.size()),
                                               nullptr,
                                               0,
                                               nullptr,
                                               nullptr);
        if (length <= 0)
        {
            return false;
        }

        std::string bytes(static_cast<size_t>(length), '\0');
        WideCharToMultiByte(CP_UTF8,
                            0,
                            text.c_str(),
                            static_cast<int>(text.size()),
                            bytes.data(),
                            length,
                            nullptr,
                            nullptr);

        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        if (!file.is_open())
        {
            return false;
        }

        file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        return file.good();
    }

    const JsonValue* PropertyValue(const JsonValue& root, const wchar_t* name)
    {
        const JsonValue* properties = root.Find(L"properties");
        if (!properties || properties->type != JsonValue::Type::Object)
        {
            return nullptr;
        }

        const JsonValue* property = properties->Find(name);
        if (!property || property->type != JsonValue::Type::Object)
        {
            return nullptr;
        }

        return property->Find(L"value");
    }

    bool ReadBoolProperty(const JsonValue& root, const wchar_t* name, bool fallback)
    {
        const JsonValue* value = PropertyValue(root, name);
        if (!value || value->type != JsonValue::Type::Boolean)
        {
            return fallback;
        }

        return value->boolean;
    }

    int ReadIntProperty(const JsonValue& root,
                        const wchar_t* name,
                        int fallback,
                        int minimum,
                        int maximum)
    {
        const JsonValue* value = PropertyValue(root, name);
        if (!value || value->type != JsonValue::Type::Number || value->number.empty())
        {
            return fallback;
        }

        wchar_t* end = nullptr;
        const long parsed = std::wcstol(value->number.c_str(), &end, 10);
        if (end == value->number.c_str() || (end && *end != L'\0'))
        {
            return fallback;
        }

        return std::clamp(static_cast<int>(parsed), minimum, maximum);
    }

    std::wstring ReadStringProperty(const JsonValue& root, const wchar_t* name)
    {
        const JsonValue* value = PropertyValue(root, name);
        if (!value || value->type != JsonValue::Type::String)
        {
            return {};
        }

        return value->string;
    }

    JsonValue& EnsureObjectMember(JsonValue& parent, const wchar_t* name, JsonValue::Type type)
    {
        JsonValue& member = parent.EnsureMember(name);
        if (member.type != type)
        {
            member = JsonValue{};
            member.type = type;
        }

        return member;
    }

    void SetBoolProperty(JsonValue& properties, const wchar_t* name, bool value)
    {
        JsonValue& property = EnsureObjectMember(properties, name, JsonValue::Type::Object);
        property.EnsureMember(L"value") = JsonValue::MakeBoolean(value);
    }

    void SetNumberProperty(JsonValue& properties, const wchar_t* name, int value)
    {
        JsonValue& property = EnsureObjectMember(properties, name, JsonValue::Type::Object);
        JsonValue& member = property.EnsureMember(L"value");
        member = JsonValue{};
        member.type = JsonValue::Type::Number;
        member.number = std::to_wstring(value);
    }

    void SetStringProperty(JsonValue& properties, const wchar_t* name, const wchar_t* value)
    {
        JsonValue& property = EnsureObjectMember(properties, name, JsonValue::Type::Object);
        JsonValue& member = property.EnsureMember(L"value");
        member = JsonValue{};
        member.type = JsonValue::Type::String;
        member.string = value;
    }
}

std::wstring PeekSettings::FilePath()
{
    PWSTR local_app_data = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local_app_data)))
    {
        return {};
    }

    std::wstring path{ local_app_data };
    CoTaskMemFree(local_app_data);

    path += L"\\anpho\\Peek2";

    std::error_code ec;
    std::filesystem::create_directories(path, ec);

    path += L"\\settings.json";
    return path;
}

PeekSettings PeekSettings::Load()
{
    PeekSettings result;

    const std::wstring path = FilePath();
    if (path.empty())
    {
        return result;
    }

    std::wstring text;
    if (!ReadUtf8File(path, text))
    {
        return result;
    }

    JsonValue root;
    if (!JsonValue::Parse(text, root) || root.type != JsonValue::Type::Object)
    {
        return result;
    }

    result.always_on_top = ReadBoolProperty(root, L"AlwaysOnTop", result.always_on_top);
    result.show_taskbar_icon = ReadBoolProperty(root, L"ShowTaskbarIcon", result.show_taskbar_icon);
    result.close_after_losing_focus = ReadBoolProperty(root, L"CloseAfterLosingFocus", result.close_after_losing_focus);
    result.confirm_file_delete = ReadBoolProperty(root, L"ConfirmFileDelete", result.confirm_file_delete);
    result.show_file_preview_tooltip = ReadBoolProperty(root, L"ShowFilePreviewTooltip", result.show_file_preview_tooltip);
    result.auto_play_media = ReadBoolProperty(root, L"AutoPlayMedia", result.auto_play_media);
    result.log_enabled = ReadBoolProperty(root, L"LogEnabled", result.log_enabled);
    result.text_font_family = ReadStringProperty(root, L"TextFontFamily");
    result.text_font_size = ReadIntProperty(root, L"TextFontSize", result.text_font_size, 8, 72);
    result.highlight_theme = ReadIntProperty(root, L"HighlightTheme", result.highlight_theme, 0, 5);
    result.default_window_size_percent = ReadIntProperty(
        root, L"DefaultWindowSizePercent", result.default_window_size_percent, 10, 100);
    return result;
}

void PeekSettings::Save() const
{
    const std::wstring path = FilePath();
    if (path.empty())
    {
        return;
    }

    std::wstring text;
    JsonValue root;
    if (!ReadUtf8File(path, text) || !JsonValue::Parse(text, root) || root.type != JsonValue::Type::Object)
    {
        // Missing or malformed file: recreate the minimal Peek schema rather than failing
        // the save, so the settings window can always be used to repair it.
        root = JsonValue{};
        root.type = JsonValue::Type::Object;
        EnsureObjectMember(root, L"properties", JsonValue::Type::Object);
    }

    JsonValue& properties = EnsureObjectMember(root, L"properties", JsonValue::Type::Object);
    SetBoolProperty(properties, L"AlwaysOnTop", always_on_top);
    SetBoolProperty(properties, L"ShowTaskbarIcon", show_taskbar_icon);
    SetBoolProperty(properties, L"CloseAfterLosingFocus", close_after_losing_focus);
    SetBoolProperty(properties, L"ConfirmFileDelete", confirm_file_delete);
    SetBoolProperty(properties, L"ShowFilePreviewTooltip", show_file_preview_tooltip);
    SetBoolProperty(properties, L"AutoPlayMedia", auto_play_media);
    SetBoolProperty(properties, L"LogEnabled", log_enabled);
    SetStringProperty(properties, L"TextFontFamily", text_font_family.c_str());
    SetNumberProperty(properties, L"TextFontSize", std::clamp(text_font_size, 8, 72));
    SetNumberProperty(properties, L"HighlightTheme", std::clamp(highlight_theme, 0, 5));
    SetNumberProperty(properties,
                      L"DefaultWindowSizePercent",
                      std::clamp(default_window_size_percent, 10, 100));

    if (!root.Find(L"name"))
    {
        SetStringProperty(root, L"name", L"Peek");
    }

    if (!root.Find(L"version"))
    {
        SetStringProperty(root, L"version", L"1.0");
    }

    WriteUtf8File(path, root.Serialize());
}
