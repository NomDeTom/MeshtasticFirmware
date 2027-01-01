#pragma once

#include <stdarg.h>
#include <stdio.h>
#include <string>
#include <vector>

struct LogLine {
    std::string level;
    const char *format; // the pointer the macro passed, to see whether two call sites share it
    std::string text;
};

// Stands in for the console, so a test sees exactly what a LOG_* macro passes on.
struct LogCapture {
    std::vector<LogLine> lines;

    void add(const char *level, const char *format, va_list args)
    {
        char text[160];
        vsnprintf(text, sizeof(text), format, args);
        lines.push_back({level, format, text});
    }
#define CAPTURE_LEVEL(name, level)                                                                                               \
    void name(const char *format, ...) __attribute__((format(printf, 2, 3)))                                                     \
    {                                                                                                                            \
        va_list args;                                                                                                            \
        va_start(args, format);                                                                                                  \
        add(level, format, args);                                                                                                \
        va_end(args);                                                                                                            \
    }
    CAPTURE_LEVEL(logDebug, "DEBUG")
    CAPTURE_LEVEL(logInfo, "INFO ")
    CAPTURE_LEVEL(logWarn, "WARN ")
    CAPTURE_LEVEL(logError, "ERROR")
    CAPTURE_LEVEL(logCrit, "CRIT ")
    CAPTURE_LEVEL(logTrace, "TRACE")
#undef CAPTURE_LEVEL
};

extern LogCapture logCapture;

// One per flag set, each in its own file. Each logs once per level, then returns how often an argument was evaluated.
int logWithNoneCoded();
int logWithDebugCoded();
int logWithInfoCoded();
int logWithWarnCoded();
int logWithErrorCoded();
int logWithAllCoded();
int logWithAllCodedButMuted();
bool logWithNoFlagsDefined(); // false when the build defines the flags, so no file is without them
// The firmware's own routes, in handler.cpp. LogCapture above stands in front of them; these go through them.
bool logRoutesAreCoded();
std::string versionSuffix(); // " ~v<version>" when they are, else nothing
std::string printedByConsole(const char *format, ...);
std::string sentAsRecord(const char *format, ...);
void logSharedFromAnotherFile();
