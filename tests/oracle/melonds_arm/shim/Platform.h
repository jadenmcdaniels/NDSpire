#ifndef SHIM_PLATFORM_H
#define SHIM_PLATFORM_H
#include "types.h"
namespace melonDS { namespace Platform {
enum class LogLevel { Debug, Info, Warn, Error };
inline void Log(LogLevel, const char*, ...) {}   // the oracle counts undefined instructions itself
}}
#endif
