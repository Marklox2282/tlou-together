#pragma once
// Auto-update from the update server (tools/update_server.py): version.txt, winmm.dll, winmm.dll.sig.
// The file is installed only when its signature (the author's key, update_key.hpp) is valid for that
// version number, so neither a changed file nor an older signed build can be passed off as new.
// Windows does not let the loaded DLL be overwritten but lets it be renamed: the old one becomes
// winmm.dll.old and the new one takes its place.
#include <cstdint>
#include <string>

namespace update {

enum class Result { UpToDate, Installed, Failed };
using LogFn = void (*)(const char* fmt, ...);

// "http://1.2.3.4:8787/" (a trailing slash is added if missing).
std::wstring BaseUrl(const std::string& server);
// Deletes winmm.dll.old / .new left from the previous update.
void CleanupOld(const std::wstring& dllPath);
Result Run(uint32_t currentVersion, const std::wstring& dllPath, const std::wstring& baseUrl, LogFn log);

}  // namespace update
