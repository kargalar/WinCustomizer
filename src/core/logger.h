#pragma once

#include <windows.h>
#include <exception>
#include <string>

enum class LogLevel {
    Debug,
    Info,
    Warn,
    Error,
    Fatal
};

namespace Logger {

// Initializes log directory, rotates old logs, sets thread stack guarantee,
// and installs SEH / C++ terminate / CRT crash handlers.
void Initialize();

// Flushes and closes the log file cleanly.
void Shutdown();

// Reserves extra stack space on the calling thread so stack overflow crashes
// can safely enter the unhandled exception filter.
void EnsureThreadStackGuarantee();

// Returns <exe_dir>\userdata\logs
std::wstring GetLogsDir();

// Returns <exe_dir>\userdata\logs\wincustomizer.log
std::wstring GetLogFilePath();

void Log(LogLevel level, const char* file, int line, const std::string& message);
void Log(LogLevel level, const char* file, int line, const char* message);
void Log(LogLevel level, const char* file, int line, const std::wstring& message);
void Log(LogLevel level, const char* file, int line, const wchar_t* message);

void LogWin32Error(const char* file, int line, const std::wstring& context, DWORD errCode);
void LogException(const char* file, int line, const char* context, const std::exception* ex = nullptr);

void Flush();

} // namespace Logger

#define LOG_DEBUG(msg) ::Logger::Log(LogLevel::Debug, __FILE__, __LINE__, (msg))
#define LOG_INFO(msg)  ::Logger::Log(LogLevel::Info,  __FILE__, __LINE__, (msg))
#define LOG_WARN(msg)  ::Logger::Log(LogLevel::Warn,  __FILE__, __LINE__, (msg))
#define LOG_ERROR(msg) ::Logger::Log(LogLevel::Error, __FILE__, __LINE__, (msg))
#define LOG_FATAL(msg) ::Logger::Log(LogLevel::Fatal, __FILE__, __LINE__, (msg))

#define LOG_WIN32_ERR(context, errCode) ::Logger::LogWin32Error(__FILE__, __LINE__, (context), (errCode))
#define LOG_EXCEPTION(context, exPtr)   ::Logger::LogException(__FILE__, __LINE__, (context), (exPtr))
