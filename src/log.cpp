#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <share.h>

#include "log.hpp"

namespace {
FILE* g_log = nullptr;
SRWLOCK g_lock = SRWLOCK_INIT;
}  // namespace

std::wstring GameDirFile(const wchar_t* name) {
	wchar_t path[MAX_PATH];
	const DWORD n = GetModuleFileNameW(nullptr, path, MAX_PATH);
	wchar_t* slash = n && n < MAX_PATH ? wcsrchr(path, L'\\') : nullptr;
	if (!slash) return {};
	slash[1] = 0;
	return wcscat_s(path, name) ? std::wstring() : std::wstring(path);
}

void OpenLog(const std::wstring& path) {
	if (path.empty()) return;
	std::wstring prev = path;
	if (const size_t dot = prev.rfind(L".log"); dot != std::wstring::npos) prev.replace(dot, 4, L".prev.log");
	MoveFileExW(path.c_str(), prev.c_str(), MOVEFILE_REPLACE_EXISTING);
	AcquireSRWLockExclusive(&g_lock);
	g_log = _wfsopen(path.c_str(), L"w", _SH_DENYWR);
	ReleaseSRWLockExclusive(&g_lock);
}

void CloseLog() {
	AcquireSRWLockExclusive(&g_lock);
	if (g_log) fclose(g_log);
	g_log = nullptr;
	ReleaseSRWLockExclusive(&g_lock);
}

void Log(const char* fmt, ...) {
	char line[1024];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	SYSTEMTIME t;
	GetLocalTime(&t);
	AcquireSRWLockExclusive(&g_lock);  // frame thread, script threads and Steam all log
	if (g_log) {
		fprintf(g_log, "%02u:%02u:%02u.%03u %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, line);
		fflush(g_log);
	} else if (GetStdHandle(STD_OUTPUT_HANDLE)) {
		// Tests: no log file, print to the console.
		printf("%s\n", line);
	}
	ReleaseSRWLockExclusive(&g_lock);
}
