#include "pch.h"
#include "Localization.h"

#include <algorithm>

namespace
{
    struct LanguageEntry
    {
        const wchar_t* code;
        WORD language;
        const wchar_t* name;
    };

    // The languages the user interface is translated into. The order defines the priority of
    // the fallbacks: the first entry is used when a string is missing in the language of the
    // user.
    const LanguageEntry kLanguages[] = {
        { L"en-US", MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), L"English" },
        { L"zh-CN", MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED), L"简体中文" },
    };

    WORD UserLanguage()
    {
        // An explicit language wins. It makes it easy to try a translation without changing
        // the language of Windows.
        wchar_t buffer[16]{};
        const DWORD length = GetEnvironmentVariableW(L"PEEK_LANG", buffer, ARRAYSIZE(buffer));
        if (length > 0 && length < ARRAYSIZE(buffer))
        {
            for (const auto& entry : kLanguages)
            {
                if (_wcsicmp(buffer, entry.code) == 0)
                {
                    return entry.language;
                }
            }
        }

        return GetUserDefaultUILanguage();
    }

    std::wstring LoadString(UINT id)
    {
        wchar_t buffer[1024]{};
        const int length = LoadStringW(GetModuleHandleW(nullptr), id, buffer, ARRAYSIZE(buffer));
        if (length <= 0)
        {
            return {};
        }

        return std::wstring(buffer, static_cast<size_t>(length));
    }

    // Loads a string in English, no matter which language the thread uses.
    std::wstring LoadEnglishString(UINT id)
    {
        const WORD previous = SetThreadUILanguage(kLanguages[0].language);
        std::wstring text = LoadString(id);
        if (previous != 0)
        {
            SetThreadUILanguage(previous);
        }

        return text;
    }
}

WORD i18n::ApplyLanguage()
{
    const WORD language = UserLanguage();

    // The language of the thread decides which string table the system loads and which
    // language the system dialogs use.
    SetThreadUILanguage(language);

    return language;
}

const std::wstring& i18n::Get(StringId id)
{
    static std::vector<std::wstring> cache;

    const size_t index = static_cast<size_t>(id);
    if (cache.size() <= index)
    {
        cache.resize(index + 1);
    }

    if (!cache[index].empty())
    {
        return cache[index];
    }

    std::wstring text = LoadString(static_cast<UINT>(id));
    if (text.empty())
    {
        // The language of the user has no translation of this text: fall back to English and
        // finally to the identifier itself, so that the user interface never shows an empty
        // label.
        text = LoadEnglishString(static_cast<UINT>(id));
    }

    if (text.empty())
    {
        text = L"?";
    }

    cache[index] = std::move(text);
    return cache[index];
}

std::wstring i18n::Format(StringId id, const std::vector<std::wstring>& arguments)
{
    std::wstring result = Get(id);

    for (size_t index = 0; index < arguments.size(); ++index)
    {
        // The placeholders of the texts are "{0}", "{1}" and so on. They avoid the percent
        // sign, which the resource compiler would interpret as a keyword.
        const std::wstring placeholder = L"{" + std::to_wstring(index) + L"}";
        size_t position = result.find(placeholder);
        if (position != std::wstring::npos)
        {
            result.replace(position, placeholder.size(), arguments[index]);
        }
    }

    return result;
}

std::wstring i18n::Format(StringId id, const std::wstring& first)
{
    return Format(id, std::vector<std::wstring>{ first });
}

std::wstring i18n::Format(StringId id, const std::wstring& first, const std::wstring& second)
{
    return Format(id, std::vector<std::wstring>{ first, second });
}

const std::wstring& i18n::Language()
{
    static const std::wstring language = []() {
        const WORD current = GetThreadUILanguage();
        for (const auto& entry : kLanguages)
        {
            if (entry.language == current)
            {
                return std::wstring(entry.code);
            }
        }

        return std::wstring(kLanguages[0].code);
    }();

    return language;
}

const std::wstring& i18n::LanguageName()
{
    static const std::wstring name = []() {
        const WORD current = GetThreadUILanguage();
        for (const auto& entry : kLanguages)
        {
            if (entry.language == current)
            {
                return std::wstring(entry.name);
            }
        }

        return std::wstring(kLanguages[0].name);
    }();

    return name;
}
