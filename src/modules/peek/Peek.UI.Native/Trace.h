#pragma once

// Lightweight diagnostic tracing. Disabled unless the process is started with the
// PEEK_TRACE environment variable set, in which case lines are appended to
// %TEMP%\Peek.Native.trace.log (and mirrored to the debugger via OutputDebugString).
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <string>

namespace peek_trace
{
    inline bool Enabled()
    {
        static const bool enabled = [] {
            wchar_t buffer[8]{};
            return GetEnvironmentVariableW(L"PEEK_TRACE", buffer, ARRAYSIZE(buffer)) > 0;
        }();

        return enabled;
    }

    inline void Write(const char* format, ...)
    {
        if (!Enabled())
        {
            return;
        }

        char line[2048]{};
        va_list args;
        va_start(args, format);
        vsnprintf_s(line, sizeof(line), _TRUNCATE, format, args);
        va_end(args);

        SYSTEMTIME now{};
        GetLocalTime(&now);

        char stamped[2200]{};
        sprintf_s(stamped,
                  "[%02u:%02u:%02u.%03u] %s\r\n",
                  now.wHour,
                  now.wMinute,
                  now.wSecond,
                  now.wMilliseconds,
                  line);

        static std::mutex mutex;
        std::lock_guard lock(mutex);

        static std::wstring path = [] {
            wchar_t temp[MAX_PATH]{};
            GetTempPathW(ARRAYSIZE(temp), temp);
            return std::wstring(temp) + L"Peek.Native.trace.log";
        }();

        FILE* file = nullptr;
        if (_wfopen_s(&file, path.c_str(), L"ab") == 0 && file)
        {
            fwrite(stamped, 1, strlen(stamped), file);
            fclose(file);
        }

        wchar_t wide[2200]{};
        if (MultiByteToWideChar(CP_UTF8, 0, stamped, -1, wide, ARRAYSIZE(wide)) > 0)
        {
            OutputDebugStringW(wide);
        }
    }
}

#define PEEK_TRACE(...) ::peek_trace::Write(__VA_ARGS__)

// Startup timing instrumentation is development-only: it adds GetTickCount64 calls
// and trace formatting to the hot preview path, so it is compiled out of Release.
#ifdef _DEBUG
#define PEEK_TRACE_TIMING(...) PEEK_TRACE(__VA_ARGS__)
#else
#define PEEK_TRACE_TIMING(...) ((void)0)
#endif
