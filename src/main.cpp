// tlou-together 3: the game loads the mod as winmm.dll. DllMain only resolves the real winmm and
// starts Boot on its own thread: game build check, natives, crash log, hooks on the game's frame and
// on its script interpreter.
//
// Stage 1: the session connects two players (Steam lobby / F8) and they exchange where they are.
// The game itself is not changed yet.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <string>

#include <safetyhook.hpp>

#include "config.hpp"
#include "game/engine.hpp"
#include "game/hero.hpp"
#include "game/world.hpp"
#include "log.hpp"
#include "session.hpp"

#include "version.hpp"

namespace winmm_proxy {
void ResolveReal();
}

namespace {

safetyhook::MidHook g_frameHook, g_scriptHook;
std::atomic<uint64_t> g_frame{ 0 }, g_doneFrame{ 0 };
std::atomic_flag g_scriptBusy = ATOMIC_FLAG_INIT;
std::atomic<uint64_t> g_modTicks{ 0 };  // QPC ticks spent in the mod's script work
LARGE_INTEGER g_qpcFreq{};

// ---- what the game is doing (script thread only) ---------------------------------------------
struct Watch {
	bool inLevel = false, cutscene = false;
	uint64_t artGroup = 0;
	std::string look, heroName;
	engine::Chapter chapter;
	uint64_t lastCheck = 0, lastStatus = 0, statusFrame = 0, statusTicks = 0;
} g_w;

std::string Hex(uint64_t v) {
	char s[20];
	snprintf(s, sizeof(s), "%016llX", static_cast<unsigned long long>(v));
	return s;
}

void CheckGame(uint64_t now) {
	if (now - g_w.lastCheck < 500) return;
	g_w.lastCheck = now;
	const bool inLevel = engine::InLevel();
	if (inLevel != g_w.inLevel) {
		Log("game: %s", inLevel ? "in a level" : "no player (menu or loading)");
		g_w.inLevel = inLevel;
		g_w.artGroup = 0; g_w.heroName.clear(); g_w.look.clear(); g_w.chapter = {}; g_w.cutscene = false;
	}
	if (!inLevel) return;  // player natives crash without a player
	if (const engine::Chapter c = engine::CurrentChapter(); c != g_w.chapter) {
		Log("game: chapter node %s task %s", Hex(c.node).c_str(), Hex(c.task).c_str());
		g_w.chapter = c;
	}
	if (const bool cut = engine::InCutscene(); cut != g_w.cutscene) {
		Log("game: cutscene %s", cut ? "started" : "ended");
		g_w.cutscene = cut;
	}
	// Walking spawners is not free: only when the player's art group changed.
	if (const uint64_t group = engine::Call(engine::g_dc.artGroup, { engine::Sid("player") }); group && group != g_w.artGroup) {
		g_w.artGroup = 0;
		engine::Locator l{};
		if (!engine::PlayerLocator(l)) return;
		
		const std::string look = world::PlayerLook(l.pos), name = hero::FromArt(look);
		if (hero::IsPlayable(name)) g_w.artGroup=group;
		if (look != g_w.look) Log("game: look %s", look.empty() ? "(unknown)" : look.c_str());
		if (name != g_w.heroName)
			Log("game: hero %s%s", name.empty() ? "(unknown)" : name.c_str(), hero::IsPlayable(name) ? "" : " - not a playable hero?");
		g_w.look = look;
		g_w.heroName = name;
	}
}

void PublishMe() {
	session::Me me;
	me.inLevel = g_w.inLevel;
	me.cutscene = g_w.inLevel && g_w.cutscene;
	me.chapter = g_w.inLevel ? g_w.chapter : engine::Chapter{};
	me.hero = g_w.inLevel ? g_w.heroName : std::string();
	engine::Locator loc{};
    if (me.inLevel && !me.cutscene && engine::InLevel() && engine::PlayerLocator(loc)) {
        me.located=true;
        me.point={loc.pos[0],loc.pos[1],loc.pos[2]};
        std::copy_n(loc.rot,4,me.rotation.begin());
    }
    me.sampled=GetTickCount64();
    session::SetMe(me);
}

void Status(uint64_t now) {
	if (now - g_w.lastStatus < 10000) return;
	const uint64_t frame = g_frame.load(std::memory_order_relaxed), ticks = g_modTicks.load(std::memory_order_relaxed);
	if (g_w.lastStatus) {
		const double secs = (now - g_w.lastStatus) / 1000.0, frames = static_cast<double>(frame - g_w.statusFrame);
		const double us = frames > 0 ? (ticks - g_w.statusTicks) * 1e6 / g_qpcFreq.QuadPart / frames : 0.0;
		engine::Locator l{};
        const bool pos = g_w.inLevel && engine::InLevel() && engine::PlayerLocator(l);

		Log("status: fps=%.0f mod=%.0f us/frame | %s hero=%s cutscene=%s pos=(%.1f %.1f %.1f)", frames / secs, us,
			g_w.inLevel ? "level" : "menu", g_w.heroName.empty() ? "-" : g_w.heroName.c_str(), g_w.cutscene ? "yes" : "no",
			pos ? l.pos[0] : 0.0f, pos ? l.pos[1] : 0.0f, pos ? l.pos[2] : 0.0f);
	}
	g_w.lastStatus = now;
	g_w.statusFrame = frame;
	g_w.statusTicks = ticks;
}

void FrameTick(safetyhook::Context&) {
	g_frame.fetch_add(1, std::memory_order_relaxed);
	session::FrameTick(GetTickCount64());
}

// The interpreter calls natives from several threads, many times a frame: the mod's work runs once
// per frame, on whichever thread comes first, never two at a time.
void ScriptInvoke(safetyhook::Context&) {
	session::MenuTick();  // cheap; main thread only inside
	const uint64_t frame = g_frame.load(std::memory_order_relaxed);
	uint64_t done = g_doneFrame.load(std::memory_order_relaxed);
	if (done == frame || !g_doneFrame.compare_exchange_strong(done, frame)) return;
	if (g_scriptBusy.test_and_set(std::memory_order_acquire)) return;
	LARGE_INTEGER t0, t1;
	QueryPerformanceCounter(&t0);
	const uint64_t now = GetTickCount64();
	static uint64_t published=0;
	if(now-published>=50) { CheckGame(now); PublishMe(); published=now; }
	Status(now);
	QueryPerformanceCounter(&t1);
	g_modTicks.fetch_add(static_cast<uint64_t>(t1.QuadPart - t0.QuadPart), std::memory_order_relaxed);
	g_scriptBusy.clear(std::memory_order_release);
}

// ---- crash log ---------------------------------------------------------------------------------
// Windows does not always write a dump: on an access violation the mod writes the address, the
// registers and the return addresses on the stack to tlou-together-4-crash.log. It changes nothing
// about how the crash is handled. Only WriteFile and snprintf here: CRT locks may be held then.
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
	CrashWrite("\r\naccess violation, tlou-together %s, tid=%lu rip=tlou+%llX (%llX) MOD+%llX %s %llX\r\n", version::Name().c_str(),
		GetCurrentThreadId(), rva(c.Rip), c.Rip, mod && c.Rip >= mod && c.Rip < mod + 0x200000 ? c.Rip - mod : 0,
		e->ExceptionRecord->ExceptionInformation[0] ? "write" : "read", e->ExceptionRecord->ExceptionInformation[1]);
	CrashWrite("rax=%llX rbx=%llX rcx=%llX rdx=%llX rsi=%llX rdi=%llX r8=%llX r9=%llX rsp=%llX\r\n", c.Rax, c.Rbx, c.Rcx, c.Rdx,
		c.Rsi, c.Rdi, c.R8, c.R9, c.Rsp);
	CrashWrite("r10=%llX r11=%llX r12=%llX r13=%llX r14=%llX r15=%llX\r\n", c.R10, c.R11, c.R12, c.R13, c.R14, c.R15);
	CrashWrite("stack:");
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
	const std::wstring path = GameDirFile(L"tlou-together-4-crash.log");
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

// The mod itself: natives, crash log, menu, hooks. Runs from the winmm.dll the game loaded, or from the
// fresh copy an update hands over to (TlouTogetherRun).
void RunMod(bool handedOver) {
	if (handedOver) OpenLog(GameDirFile(L"tlou-together-4.log"));
	QueryPerformanceFrequency(&g_qpcFreq);
	const Config cfg = LoadConfig(GameDirFile(L"tlou-together-4.ini"));
	engine::g_base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
	const uint32_t stamp = engine::BuildTimestamp();
	Log("tlou-together %s%s, base=%p build=%08X name=%s", version::Name().c_str(), handedOver ? " (just updated)" : "",
		reinterpret_cast<void*>(engine::g_base), stamp, cfg.name.empty() ? "(Steam)" : cfg.name.c_str());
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
	if (Hook(g_scriptHook, engine::kScriptInvokeRva, ScriptInvoke, "script")) Hook(g_frameHook, engine::kFrameTickRva, FrameTick, "frame");
}

DWORD WINAPI Boot(LPVOID) {
	OpenLog(GameDirFile(L"tlou-together-4.log"));

	Log("tlou-together %s starting", version::Name().c_str());
	// Development branch: updates disabled.
	RunMod(false);
	return 0;
}

bool IsGameProcess() {
	wchar_t path[MAX_PATH]{};
	GetModuleFileNameW(nullptr, path, MAX_PATH);
	const wchar_t* slash = wcsrchr(path, L'\\');
	return slash && !_wcsicmp(slash + 1, L"tlou-i.exe");
}

}  // namespace

extern "C" __declspec(dllexport) void TlouTogetherRun() { RunMod(true); }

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
