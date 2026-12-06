#pragma once
#include <spdlog/spdlog.h>
#include "logger_settings.h"

#include <atomic>
#include <chrono>
#include <mutex>

class Logger
{
private:
    inline const static std::wstring logFailedShown = L"logFailedShown";
    static std::shared_ptr<spdlog::logger> logger;
    static bool wasLogFailedShown();

    // Saved init parameters so logging can be toggled at runtime.
    static std::string m_loggerName;
    static std::wstring m_logFilePath;
    static std::wstring m_logSettingsPath;
    static std::atomic<bool> m_fileLoggingActive;
    static std::atomic<long long> m_lastSettingCheck;
    static std::mutex m_reconfigureMutex;

    static bool wasFileLoggingActive() { return m_fileLoggingActive.load(); }
    static void checkSettingChange();

public:
    Logger() = delete;

    static void init(std::string loggerName, std::wstring logFilePath, std::wstring_view logSettingsPath);
    static void init(std::vector<spdlog::sink_ptr> sinks);

    // True when the "LogEnabled" setting in settings.json is on. Off by default.
    static bool isLoggingEnabled();

    // log message should not be localized
    template<typename FormatString, typename... Args>
    static void trace(const FormatString& fmt, const Args&... args)
    {
        checkSettingChange();
        logger->trace(fmt, args...);
    }

    // log message should not be localized
    template<typename FormatString, typename... Args>
    static void debug(const FormatString& fmt, const Args&... args)
    {
        checkSettingChange();
        logger->debug(fmt, args...);
    }

    // log message should not be localized
    template<typename FormatString, typename... Args>
    static void info(const FormatString& fmt, const Args&... args)
    {
        checkSettingChange();
        logger->info(fmt, args...);
    }

    // log message should not be localized
    template<typename FormatString, typename... Args>
    static void warn(const FormatString& fmt, const Args&... args)
    {
        checkSettingChange();
        logger->warn(fmt, args...);
    }

    // log message should not be localized
    template<typename FormatString, typename... Args>
    static void error(const FormatString& fmt, const Args&... args)
    {
        checkSettingChange();
        logger->error(fmt, args...);
    }

    // log message should not be localized
    template<typename FormatString, typename... Args>
    static void critical(const FormatString& fmt, const Args&... args)
    {
        checkSettingChange();
        logger->critical(fmt, args...);
    }

    static void flush()
    {
        logger->flush();
    }
};
