// tlou-coop: the game loads the mod as winmm.dll. DllMain only resolves the real winmm and starts
// Boot on its own thread: hooks on the game's frame and on its script interpreter, the menu item,
// and a crash log.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <string>

#include <safetyhook.hpp>

#include "config.hpp"
#include "coop/partner.hpp"
#include "coop/session.hpp"
#include "game/engine.hpp"
#include "log.hpp"
#include "ui/menu.hpp"
#include "update/update.hpp"
#include "version.hpp"

namespace winmm_proxy {
void ResolveReal();
}

namespace {

safetyhook::MidHook g_frameHook, g_scriptHook;
std::atomic<uint64_t> g_frame{ 0 }, g_doneFrame{ 0 };
std::atomic_flag g_scriptBusy = ATOMIC_FLAG_INIT;

void FrameTick(safetyhook::Context&) {
	g_frame.fetch_add(1, std::memory_order_relaxed);
	session::FrameTick(GetTickCount64());
}

// The interpreter calls natives from several threads, many times a frame: the mod's work runs once
// per frame, on whichever thread comes first, never two at a time.
void ScriptInvoke(safetyhook::Context&) {
	menu::ScriptTick();  // cheap; main thread only inside
	const uint64_t frame = g_frame.load(std::memory_order_relaxed);
	uint64_t done = g_doneFrame.load(std::memory_order_relaxed);
	if (done == frame || !g_doneFrame.compare_exchange_strong(done, frame)) return;
	if (g_scriptBusy.test_and_set(std::memory_order_acquire)) return;
	session::ScriptTick(GetTickCount64());
	g_scriptBusy.clear(std::memory_order_release);
}

// ---- crash log ---------------------------------------------------------------------------------
// Windows does not always write a dump: on an access violation the mod writes the address, the
// registers and the return addresses on the stack to tlou-coop-crash.log. It changes nothing about
// how the crash is handled. Only WriteFile and snprintf here: CRT locks may be held at that moment.
HANDLE g_crashFile = INVALID_HANDLE_VALUE;
std::atomic<int> g_crashCount{ 0 };

void CrashWrite(const char* fmt, ...) {
	char buf[512];
	va_list ap;
	va_start(ap, fmt);
	const int n = vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	DWORD written = 0;
	if (n > 0) WriteFile(g_crashFile, buf, static_cast<DWORD>((std::min)(n, static_cast<int>(sizeof(buf)) - 1)), &written, nullptr);
}

LONG CALLBACK OnException(EXCEPTION_POINTERS* e) {
	if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || g_crashCount++ >= 3) return EXCEPTION_CONTINUE_SEARCH;
	const uintptr_t base = engine::g_base;
	const CONTEXT& c = *e->ContextRecord;
	auto rva = [base](uint64_t a) -> uint64_t { return a >= base && a < base + 0x9000000 ? a - base : 0; };
	HMODULE self = nullptr;
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
		reinterpret_cast<LPCWSTR>(&OnException), &self);
	const uint64_t mod = reinterpret_cast<uint64_t>(self);
	CrashWrite("\r\naccess violation, tlou-coop %s, tid=%lu rip=tlou+%llX (%llX) MOD+%llX %s %llX\r\n", version::Name().c_str(),
		GetCurrentThreadId(), rva(c.Rip), c.Rip, mod && c.Rip >= mod && c.Rip < mod + 0x200000 ? c.Rip - mod : 0,
		e->ExceptionRecord->ExceptionInformation[0] ? "write" : "read", e->ExceptionRecord->ExceptionInformation[1]);
	CrashWrite("rax=%llX rbx=%llX rcx=%llX rdx=%llX rsi=%llX rdi=%llX r8=%llX r9=%llX rsp=%llX\r\n", c.Rax, c.Rbx, c.Rcx, c.Rdx,
		c.Rsi, c.Rdi, c.R8, c.R9, c.Rsp);
	CrashWrite("r10=%llX r11=%llX r12=%llX r13=%llX r14=%llX r15=%llX\r\n", c.R10, c.R11, c.R12, c.R13, c.R14, c.R15);
	CrashWrite("copy=%016llX stack:", static_cast<unsigned long long>(partner::Current()));
	for (uint64_t p = c.Rsp, found = 0; p < c.Rsp + 0x3000 && found < 40; p += 8) {
		uint64_t v = 0;
		if (!engine::Read(p, v)) break;
		if (rva(v)) {
			CrashWrite(" tlou+%llX", rva(v));
			++found;
		} else if (mod && v >= mod && v < mod + 0x200000) {
			CrashWrite(" MOD+%llX", v - mod);
			++found;
		}
	}
	CrashWrite("\r\n");
	return EXCEPTION_CONTINUE_SEARCH;
}

void InstallCrashLog() {
	const std::wstring path = GameDirFile(L"tlou-coop-crash.log");
	if (path.empty()) return;
	g_crashFile = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (g_crashFile != INVALID_HANDLE_VALUE && AddVectoredExceptionHandler(1, OnException)) Log("crash log: on");
}

template <typename Fn>
bool Hook(safetyhook::MidHook& out, uintptr_t rva, Fn fn, const char* what) {
	auto h = safetyhook::MidHook::create(reinterpret_cast<void*>(engine::g_base + rva), fn);
	if (h) out = std::move(*h);
	Log("%s hook: %s", what, h ? "ok" : "FAILED");
	return static_cast<bool>(h);
}

// The mod itself: log, natives, hooks. Runs from the winmm.dll the game loaded, or from the fresh copy
// an update hands over to (TlouCoopRun).
void RunMod(bool handedOver, bool logOpen = false) {
	if (!logOpen) OpenLog(GameDirFile(L"tlou-coop.log"));
	engine::g_base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
	const uint32_t stamp = engine::BuildTimestamp();
	Log("tlou-coop %s%s, base=%p build=%08X", version::Name().c_str(), handedOver ? " (just updated)" : "",
		reinterpret_cast<void*>(engine::g_base), stamp);
	if (stamp != engine::kBuildTimestamp) {
		Log("unsupported game build (need Steam build 18995818), the mod is off");
		return;
	}
	if (!engine::InitNatives()) {
		Log("natives: some are MISSING, the mod is off");
		return;
	}
	Log("natives: ok");
	InstallCrashLog();
	session::Init();
	// The script hook first: the frame hook starts counting frames, the script work follows them.
	if (!Hook(g_scriptHook, engine::kScriptInvokeRva, ScriptInvoke, "script")) return;
	Hook(g_frameHook, engine::kFrameTickRva, FrameTick, "frame");
}

// Looks for a signed newer winmm.dll (waits up to 15 s: the game loads meanwhile). If one was installed,
// the fresh file is copied to tlou-coop-run.dll and started right away, so a restart is not needed.
// Returns true if the new version took over.
bool UpdateAndHandOver() {
	const std::wstring dll = GameDirFile(L"winmm.dll"), run = GameDirFile(L"tlou-coop-run.dll");
	if (dll.empty()) return false;
	update::CleanupOld(dll);
	DeleteFileW(run.c_str());  // from an earlier launch (fails quietly if still loaded)
	static std::atomic<int> result{ -1 };
	static std::wstring path;
	path = dll;
	HANDLE t = CreateThread(nullptr, 0, [](LPVOID) -> DWORD {
		result = static_cast<int>(update::Run(version::kCode, path, update::kReleaseUrl, Log));
		return 0;
	}, nullptr, 0, nullptr);
	if (!t) return false;
	WaitForSingleObject(t, 15000);
	CloseHandle(t);
	if (result != static_cast<int>(update::Result::Installed)) return false;
	using RunFn = void (*)();
	HMODULE fresh = CopyFileW(dll.c_str(), run.c_str(), FALSE) ? LoadLibraryW(run.c_str()) : nullptr;
	if (const auto start = fresh ? reinterpret_cast<RunFn>(GetProcAddress(fresh, "TlouCoopRun")) : nullptr) {
		Log("update: running the new version right away");
		CloseLog();
		start();
		return true;
	}
	Log("update: the new version starts with the next game launch");
	return false;
}

DWORD WINAPI Boot(LPVOID) {
	OpenLog(GameDirFile(L"tlou-coop.log"));
	Log("tlou-coop %s starting", version::Name().c_str());
	if (LoadConfig(GameDirFile(L"tlou-coop.ini")).autoUpdate && UpdateAndHandOver()) return 0;
	RunMod(false, true);
	return 0;
}

bool IsGameProcess() {
	wchar_t path[MAX_PATH]{};
	GetModuleFileNameW(nullptr, path, MAX_PATH);
	const wchar_t* slash = wcsrchr(path, L'\\');
	return slash && !_wcsicmp(slash + 1, L"tlou-i.exe");
}

}  // namespace

extern "C" __declspec(dllexport) void TlouCoopRun() { RunMod(true); }

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
	if (reason == DLL_PROCESS_ATTACH) {
		DisableThreadLibraryCalls(module);
		winmm_proxy::ResolveReal();
		// Only as winmm.dll inside the game: anywhere else it is just a winmm proxy.
		wchar_t path[MAX_PATH]{};
		GetModuleFileNameW(module, path, MAX_PATH);
		const wchar_t* slash = wcsrchr(path, L'\\');
		if (slash && !_wcsicmp(slash + 1, L"winmm.dll") && IsGameProcess())
			if (HANDLE t = CreateThread(nullptr, 0, Boot, nullptr, 0, nullptr)) CloseHandle(t);
	}
	return TRUE;
}
