# Throwaway: breaks one thing the log call tests guard. Do not merge.
import sys

CFG = "src/DebugConfiguration.h"
CON = "src/SerialConsole.cpp"
RP = "src/RedirectablePrint.cpp"

INFO = "#define LOG_INFO(...) DEBUG_PORT.logInfo(__VA_ARGS__)"
ERROR = "#define LOG_ERROR(...) DEBUG_PORT.logError(__VA_ARGS__)"

MUTATIONS = {
    "none": None,
    "wrong-level": (
        CON,
        "(logWarn, MESHTASTIC_LOG_LEVEL_WARN)",
        "(logWarn, MESHTASTIC_LOG_LEVEL_INFO)",
    ),
    "evaluated-twice": (
        CFG,
        INFO,
        "#define LOG_INFO(...) (DEBUG_PORT.logInfo(__VA_ARGS__), DEBUG_PORT.logInfo(__VA_ARGS__))",
    ),
    "mute-ignored": (
        CFG,
        "#if defined(DEBUG_PORT) && !defined(DEBUG_MUTE)",
        "#if defined(DEBUG_PORT)",
    ),
    "port-bypassed": (
        CFG,
        ERROR,
        "#define LOG_ERROR(...) SerialConsole::logError(__VA_ARGS__)",
    ),
    "values-lost": (
        CON,
        "console->vlog(level, format, arg);",
        'console->log(level, "%s", format);',
    ),
    "va-list-reused": (
        RP,
        "vsnprintf(traceBuf, sizeof(traceBuf), format, traceArg);",
        "vsnprintf(traceBuf, sizeof(traceBuf), format, arg);",
    ),
    "direct-log": (
        RP,
        "    vlog(logLevel, format, arg);\n    va_end(arg);",
        '    vlog(logLevel, "lost", arg);\n    va_end(arg);',
    ),
    "runtime-filter": (
        RP,
        "logoutputlevel < level_info &&",
        "logoutputlevel < level_error &&",
    ),
}

change = MUTATIONS[sys.argv[1]]
if change:
    path, old, new = change
    with open(path) as f:
        text = f.read()
    if text.count(old) != 1:
        sys.exit(f"{path}: expected one match of {old!r}, found {text.count(old)}")
    with open(path, "w") as f:
        f.write(text.replace(old, new))
