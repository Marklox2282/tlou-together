// The mod is loaded by the game as winmm.dll: every real winmm export jumps (winmm_thunks.asm) to
// the function of the same name in System32\winmm.dll, resolved here at load.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "winmm_names.inc"

extern "C" void* g_to1WinmmFns[TO1_WINMM_COUNT];
void* g_to1WinmmFns[TO1_WINMM_COUNT];

extern "C" unsigned __int64 To1WinmmUnavailable() { return 0; }

namespace winmm_proxy {

void ResolveReal() {
	for (void*& fn : g_to1WinmmFns) fn = reinterpret_cast<void*>(&To1WinmmUnavailable);
	wchar_t path[MAX_PATH];
	const UINT n = GetSystemDirectoryW(path, MAX_PATH);
	if (!n || n + 11 >= MAX_PATH || wcscat_s(path, L"\\winmm.dll")) return;
	const HMODULE real = LoadLibraryW(path);
	if (!real) return;
	for (int i = 0; i < TO1_WINMM_COUNT; ++i)
		if (void* fn = reinterpret_cast<void*>(GetProcAddress(real, kTo1WinmmNames[i]))) g_to1WinmmFns[i] = fn;
}

}  // namespace winmm_proxy
