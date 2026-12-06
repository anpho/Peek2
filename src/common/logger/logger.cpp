// logger.cpp : Defines the functions for the static library.
//
#include "pch.h"
#include "framework.h"
#include "logger.h"
#include <unordered_map>
#include <spdlog/sinks/daily_file_sink.h>
#include <spdlog/sinks/msvc_sink.h>
#include <spdlog/sinks/null_sink.h>
#include <spdlog/sinks/stdout_color_sinks-inl.h>
#include <iostream>
#include <fstream>
#include <iterator>
#include <Shlobj.h>

using spdlog::sinks_init_list;
using spdlog::level::level_enum;
using spdlog::sinks::daily_file_sink_mt;
using spdlog::sinks::msvc_sink_mt;
using std::make_shared;

namespace
{
    const std::unordered_map<std::wstring, level_enum> logLevelMapping = {
        { L"trace", level_enum::trace },
        { L"debug", level_enum::debug },
        { L"info", level_enum::info },
        { L"warn", level_enum::warn },
        { L"err", level_enum::err },
        { L"critical", level_enum::critical },
        { L"off", level_enum::off },
    };
}

// Logging is opt-in. Read the Peek2 setting directly from settings.json to
// avoid a dependency on SettingsAPI (which depends on this logger library).
// Missing or malformed settings default to logging disabled.
bool Logger::isLoggingEnabled()
{
    PWSTR localAppData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData)))
    {
        return false;
    }
    std::wstring path{ localAppData };
    CoTaskMemFree(localAppData);
    path += L"\\anpho\\Peek2\\settings.json";

    std::ifstream file(path, std::ios::binary);
    if (!file.is_open())
    {
        return false;
    }

    const std::string bytes{ std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
    const size_t key = bytes.find("LogEnabled");
    if (key == std::string::npos)
    {
        return false;
    }

    // Look for "value": true after the key, before the next setting entry.
    const size_t value = bytes.find("\"value\"", key);
    if (value == std::string::npos)
    {
        return false;
    }

    // Skip past the "value" token itself before looking for the boolean.
    const size_t boolean = value + std::string("\"value\"").size();
    const size_t true_pos = bytes.find("true", boolean);
    const size_t false_pos = bytes.find("false", boolean);
    if (false_pos != std::string::npos && (true_pos == std::string::npos || false_pos < true_pos))
    {
        return false;
    }
    return true_pos != std::string::npos;
}

level_enum getLogLevel(std::wstring_view logSettingsPath)
{
    auto logLevel = get_log_settings(logSettingsPath).logLevel;
    if (auto it = logLevelMapping.find(logLevel); it != logLevelMapping.end())
    {
        return it->second;
    }

    if (auto it = logLevelMapping.find(LogSettings::defaultLogLevel); it != logLevelMapping.end())
    {
        return it->second;
    }
    return level_enum::trace;
}

// Rebuild the logger when the LogEnabled setting changes at runtime.
// Throttled to once per second; the real work is guarded by a mutex so the
// switch happens once even if many threads log simultaneously.
void Logger::checkSettingChange()
{
    if (m_loggerName.empty())
    {
        return;
    }

    const auto now = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    const long long last = m_lastSettingCheck.load();
    if (now - last < 1)
    {
        return;
    }
    m_lastSettingCheck.store(now);

    const bool shouldLog = isLoggingEnabled();
    if (shouldLog == m_fileLoggingActive.load())
    {
        return;
    }

    std::scoped_lock lock(m_reconfigureMutex);
    if (shouldLog == m_fileLoggingActive.load())
    {
        return;
    }

    // Replace the logger completely: spdlog::create/ null_logger_mt both
    // register by name, so drop the old one first to avoid duplicates.
    if (!m_loggerName.empty())
    {
        spdlog::drop(m_loggerName);
    }

    if (shouldLog)
    {
        try
        {
            auto sink = std::make_shared<daily_file_sink_mt>(m_logFilePath, 0, 0, false, LogSettings::retention);
            if (IsDebuggerPresent())
            {
                auto msvc_sink = std::make_shared<spdlog::sinks::msvc_sink_mt>();
                msvc_sink->set_pattern("[%Y-%m-%d %H:%M:%S.%f] [%n] [t-%t] [%l] %v");
                logger = std::make_shared<spdlog::logger>(m_loggerName, spdlog::sinks_init_list{ sink, msvc_sink });
            }
            else
            {
                logger = std::make_shared<spdlog::logger>(m_loggerName, sink);
            }
            auto level = getLogLevel(m_logSettingsPath);
            logger->set_level(level);
            logger->set_pattern("[%Y-%m-%d %H:%M:%S.%f] [p-%P] [t-%t] [%l] %v");
            logger->flush_on(level);
            spdlog::register_logger(logger);
        }
        catch (...)
        {
            logger = spdlog::null_logger_mt(m_loggerName);
        }
    }
    else
    {
        logger = spdlog::null_logger_mt(m_loggerName);
    }
    m_fileLoggingActive.store(shouldLog);
}

std::shared_ptr<spdlog::logger> Logger::logger = spdlog::null_logger_mt("null");
std::string Logger::m_loggerName;
std::wstring Logger::m_logFilePath;
std::wstring Logger::m_logSettingsPath;
std::atomic<bool> Logger::m_fileLoggingActive{ false };
std::atomic<long long> Logger::m_lastSettingCheck{ 0 };
std::mutex Logger::m_reconfigureMutex;

bool Logger::wasLogFailedShown()
{
    // init() sets the flag with SetEnvironmentVariable, which the CRT's copy of the environment doesn't see.
    return GetEnvironmentVariableW(logFailedShown.c_str(), nullptr, 0) != 0;
}

void Logger::init(std::string loggerName, std::wstring logFilePath, std::wstring_view logSettingsPath)
{
    // Remember the parameters so the LogEnabled setting can toggle file
    // logging at runtime without restarting the process.
    m_loggerName = loggerName;
    m_logFilePath = std::move(logFilePath);
    m_logSettingsPath.assign(logSettingsPath);

    const bool enabled = Logger::isLoggingEnabled();
    m_fileLoggingActive.store(false);

    // Drop any stale registration so both the enabled and disabled paths can
    // install a logger under the same name.
    spdlog::drop(loggerName);

    if (!enabled)
    {
        // Logging is opt-in: a null sink creates no file, folder or
        // log_settings.json under the user data folder.
        logger = spdlog::null_logger_mt(loggerName);
        return;
    }

    auto logLevel = getLogLevel(m_logSettingsPath);
    try
    {
        auto sink = std::make_shared<daily_file_sink_mt>(m_logFilePath, 0, 0, false, LogSettings::retention);
        if (IsDebuggerPresent())
        {
            auto msvc_sink = std::make_shared<spdlog::sinks::msvc_sink_mt>();
            msvc_sink->set_pattern("[%Y-%m-%d %H:%M:%S.%f] [%n] [t-%t] [%l] %v");
            logger = std::make_shared<spdlog::logger>(loggerName, spdlog::sinks_init_list{ sink, msvc_sink });
        }
        else
        {
            logger = std::make_shared<spdlog::logger>(loggerName, sink);
        }
        logger->set_level(logLevel);
        logger->set_pattern("[%Y-%m-%d %H:%M:%S.%f] [p-%P] [t-%t] [%l] %v");
        logger->flush_on(logLevel);
        spdlog::register_logger(logger);
        m_fileLoggingActive.store(true);
        logger->info("{} logger is initialized", loggerName);
    }
    catch (...)
    {
        logger = spdlog::null_logger_mt(loggerName);
        if (!wasLogFailedShown())
        {
            MessageBoxW(NULL, L"Logger cannot be initialized", L"PowerToys", MB_OK | MB_ICONERROR);
            SetEnvironmentVariable(logFailedShown.c_str(), L"yes");
        }
    }
}

void Logger::init(std::vector<spdlog::sink_ptr> sinks)
{
    auto init_logger = std::make_shared<spdlog::logger>("", begin(sinks), end(sinks));
    if (!init_logger)
    {
        return;
    }

    Logger::logger = init_logger;
}
