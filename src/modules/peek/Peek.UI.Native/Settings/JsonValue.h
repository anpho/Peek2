#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Minimal JSON value used for reading and writing Peek's settings.json without
// pulling WinRT (Windows.Data.Json) into the native UI process.
class JsonValue
{
public:
    enum class Type
    {
        Null,
        Boolean,
        Number,
        String,
        Array,
        Object,
    };

    Type type = Type::Null;
    bool boolean = false;
    std::wstring number;
    std::wstring string;
    std::vector<JsonValue> array;
    std::vector<std::pair<std::wstring, JsonValue>> object;

    static bool Parse(std::wstring_view text, JsonValue& value);
    static JsonValue MakeBoolean(bool value);

    const JsonValue* Find(std::wstring_view key) const;
    JsonValue* Find(std::wstring_view key);

    // Returns the member with the given key, adding it when it does not exist.
    JsonValue& EnsureMember(std::wstring_view key);

    std::wstring Serialize() const;

private:
    void WriteTo(std::wstring& output, int depth) const;
};
