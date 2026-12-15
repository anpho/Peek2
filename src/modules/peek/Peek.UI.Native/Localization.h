#pragma once

#include <string>
#include <vector>

// Identifiers of the texts that are shown in the user interface.
//
// The value of an identifier is the id of the string in the string tables of the resource
// file. Every language has its own table, so a new language only needs a new table - the
// code never contains a translated text.
enum class StringId : int
{
    AppName = 1,
    SettingsTitle = 2,
    SettingsHeading = 3,
    SettingAlwaysOnTop = 4,
    SettingTaskbarIcon = 5,
    SettingCloseOnFocusLoss = 6,
    SettingConfirmDelete = 7,
    SettingAutoPlay = 8,
    SettingStartAtLogin = 9,
    VersionLabel = 10,
    SettingsFileLabel = 11,
    CloseButton = 12,
    HotkeyHint = 13,
    OpenWithFormat = 14,
    FolderPreview = 15,
    PreviewUnavailable = 16,
    TooltipOpenWith = 17,
    TooltipPin = 18,
    TooltipUnpin = 19,
    TooltipMinimize = 20,
    TooltipMaximize = 21,
    TooltipRestore = 22,
    TooltipClose = 23,
    DeleteConfirmTitle = 24,
    DeleteConfirmContent = 25,
    DeleteButton = 26,
    DontAskAgain = 27,
    DeleteFailed = 28,
    CounterFormat = 29,
    ErrorTitle = 30,
    SizeFormat = 31,
    ModifiedFormat = 32,
    BasedOnLabel = 33,
    TooltipRotateLeft = 34,
    TooltipRotateRight = 35,
    FileCountFormat = 36,
    FolderSizeFormat = 37,
    FolderStatsPending = 38,
    OpenExternalLinkPrompt = 39,
    SettingLogEnabled = 40,
    MenuOpenWith = 41,
    MenuPin = 42,
    MenuUnpin = 43,
    TypeFormat = 44,
    MimeFormat = 45,
    EncodingFormat = 46,
    DetectedFormat = 47,
    TextPreviewTruncated = 48,
    TooltipPlay = 49,
    TooltipPause = 50,
    TooltipSeek = 51,
    TooltipSpeed = 52,
    FileHeaderInfo = 53,
    EmlFrom = 54,
    EmlTo = 55,
    EmlCc = 56,
    EmlBcc = 57,
    EmlSubject = 58,
    EmlDate = 59,
    EmlSize = 60,
    EmlBody = 61,
    EmlAttachments = 62,
    EmlSaveAll = 63,
    EmlSave = 64,
    EmlNoBody = 65,
    EmlNoAttachments = 66,
    EmlOpen = 67,
    EmlSaveAs = 68,
    SettingTextFontLabel = 69,
    SettingTextSizeLabel = 70,
    SettingTextFontPreview = 71,
    SettingSystemFont = 72,
    InfoName = 73,
    InfoPath = 74,
    InfoDimensions = 75,
    InfoDuration = 76,
    InfoExif = 77,
    InfoCamera = 78,
    InfoTaken = 79,
    InfoSettings = 80,
    InfoSignature = 81,
    InfoSigned = 82,
    InfoSignedBy = 83,
    InfoNotSigned = 84,
    InfoVideoFormat = 85,
    InfoAudioFormat = 86,
    SettingHighlightThemeLabel = 87,
    ThemeGithubLight = 88,
    ThemeAtomLight = 89,
    ThemeGoogleLight = 90,
    ThemeGithubDark = 91,
    ThemeAtomDark = 92,
    ThemeVscodeDark = 93,
    MediaUnsupportedFormat = 94,
    MediaInstallCodec = 95,
    MediaDownloadCodec = 96,
    MediaPlaybackFailed = 97,
};

namespace i18n
{
    // Sets the language of the thread, which decides which string table the system loads and
    // which language the system dialogs use. It has to be called before any window is
    // created.
    WORD ApplyLanguage();

    // Returns the localized text of a string. The text is cached, so the returned reference
    // stays valid for the lifetime of the process.
    const std::wstring& Get(StringId id);

    // Replaces the "%1$s", "%2$s" ... placeholders of a localized text with the arguments.
    std::wstring Format(StringId id, const std::vector<std::wstring>& arguments);
    std::wstring Format(StringId id, const std::wstring& first);
    std::wstring Format(StringId id, const std::wstring& first, const std::wstring& second);

    // The language that is used, for example "zh-CN".
    const std::wstring& Language();

    // The name of the language in its own language, for example "简体中文".
    const std::wstring& LanguageName();
}
