#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <safetyhook.hpp>

#include "game/engine.hpp"
#include "log.hpp"
#include "ui/clipboard.hpp"
#include "ui/menu.hpp"
#include "version.hpp"

using engine::Sid;

namespace menu {

namespace {

// ---- addresses (Steam build 18995818), found and checked in game for tlou-together 0.x --------
// Text by key: const char* (text db, key = Sid of a name like "MENU_OPTIONS", bool* found).
constexpr uintptr_t kTextLookupRva = 0x48EB40;
// "Hide this menu item" condition: bool (condition*), condition name at +8. true = hidden.
constexpr uintptr_t kVisibleRva = 0x1BFE960;
// Menu press handler, the buttonQuitToLibrary branch: r15 = menu; the handler's end 0x1C85F13.
constexpr uintptr_t kPressRva = 0x1C8544A, kPressDoneRva = 0x1C85F13;
// Message box answer: rdi = box id, [rsp+0x30] = button.
constexpr uintptr_t kAnswerRva = 0x1C86022;
// Page stack by name ("main"/"ingame"), show a box (stack, page, text, id, 0, 2), set its title.
constexpr uintptr_t kPageStackRva = 0x236EA68, kMessageBoxRva = 0x127B700, kBoxTitleRva = 0x253ECC0;
// The same setter for the element next to the title (box+0x9D0 instead of +0x9E0): the window's text.
// Called with a key the window has not shown yet, the game reads the text again (open window updates).
constexpr uintptr_t kBoxTextRva = 0x253EC84;
// Main menu data sources (the description under the list): (registry, class, item, text, desc, 0).
constexpr uintptr_t kDataSourcesRva = 0x8089550, kAddDataSourceRva = 0x25D6390;
constexpr size_t kMainMenuVcall = 0x458;  // menu->vcall: true in the main menu, false in the pause menu

constexpr uint64_t kLibraryText = Sid("MENU_OPTION_QUIT_TO_LIBRARY_PC");
// Two keys for the window text, used in turn: a new key makes the game read the text again.
constexpr uint64_t kLobbyText = Sid("TLOUCOOP_LOBBY"), kLobbyText2 = Sid("TLOUCOOP_LOBBY2");
constexpr uint64_t kDescText = Sid("TLOUCOOP_DESCRIPTION"), kNoteText = Sid("TLOUCOOP_NOTE");
constexpr uint64_t kYesText = Sid("MENU_YES"), kNoText = Sid("MENU_NO");
constexpr uint64_t kLobbyBox = Sid("tloucoop-lobby"), kQuitLibrary = Sid("quit-library");
constexpr uint64_t kMessageBoxOk = Sid("messageBoxOk"), kMessageBoxCancel = Sid("messageBoxCancel");

// ---- texts: English and Russian ------------------------------------------------------------
struct Lang {
	const char* library;  // the game's own "QUIT TO LIBRARY": tells the language
	const char* title;
	const char* intro, *help, *inClipboard, *noClipboard, *noCode;
	const char* hostWait, *codeLine, *joinWait, *busy, *connected, *refresh;
	const char* createFailed, *joinFailed, *otherVersion, *versionLine;
	const char* create, *joinCode, *invite, *ok, *goTo, *leave, *tag;
};

const Lang kEn = {
	"QUIT TO LIBRARY", "MULTIPLAYER",
	"Play the story together with a Steam friend. Your friend needs this mod too.",
	"CREATE LOBBY - you host and get a code for your friend.<br>JOIN BY CODE - copy your friend's code first (Ctrl+C).",
	"In your clipboard: %s", "Your clipboard has no lobby code.",
	"Copy your friend's lobby code first (Ctrl+C), then choose Join by code.",
	"Your lobby is open. Invite a friend (the Steam window opens) or send them the code.",
	"Lobby code: %s - it is copied, paste it to your friend in a chat.",
	"You are in %s's lobby, connecting...",
	"Connecting...",
	"Connected to %s.<br>F7 - partner direction and distance. Story progress is separate.<br>F6 - disconnect.",
	"Waiting... this window updates by itself.",
	"Could not create the lobby: no connection to Steam. Check that Steam is online and a VPN does not block it.",
	"Could not join the lobby: it is closed, full or the code is wrong.",
	"Your partner has mod %s, you have %s. Install the same version on both computers.",
	"tlou-together %s",
	"CREATE LOBBY", "JOIN BY CODE", "INVITE FRIEND", "OK", "GO TO PARTNER", "LEAVE LOBBY", "LOBBY",
};

const Lang kRu = {
	"ВЫХОД В БИБЛИОТЕКУ", "МУЛЬТИПЛЕЕР",
	"Пройдите сюжет вместе с другом из Steam. У друга тоже должен стоять мод.",
	"СОЗДАТЬ ЛОББИ - вы хост и получаете код для друга.<br>ВОЙТИ ПО КОДУ - сначала скопируйте код друга (Ctrl+C).",
	"В буфере обмена: %s", "В буфере обмена нет кода лобби.",
	"Сначала скопируйте код лобби друга (Ctrl+C), потом выберите «Войти по коду».",
	"Лобби создано. Пригласите друга (откроется окно Steam) или отправьте ему код.",
	"Код лобби: %s - он уже скопирован, вставьте его другу в чат.",
	"Вы в лобби игрока %s, соединение...",
	"Соединение...",
	"Подключено: %s.<br>F7 - направление и расстояние до напарника. Сюжет у каждого свой.<br>F6 - отключиться.",
	"Ждём... окно обновится само.",
	"Не удалось создать лобби: нет связи со Steam. Проверьте, что Steam в сети и VPN его не блокирует.",
	"Не удалось войти в лобби: оно закрыто, заполнено или код неверный.",
	"У напарника мод %s, у вас %s. Поставьте одинаковую версию на оба компьютера.",
	"tlou-together %s",
	"СОЗДАТЬ ЛОББИ", "ВОЙТИ ПО КОДУ", "ПРИГЛАСИТЬ ДРУГА", "ОК", "К НАПАРНИКУ", "ПОКИНУТЬ ЛОББИ", "ЛОББИ",
};

safetyhook::InlineHook g_textHook, g_visibleHook;
safetyhook::MidHook g_pressHook, g_answerHook;
LobbyFn g_lobby = nullptr;
ActionFn g_action = nullptr;
bool g_installed = false, g_registered = false;
std::atomic<bool> g_russian{ false };
std::atomic<DWORD> g_mainThread{ 0 };

// The window that is open: its buttons are chosen when it opens.
std::atomic<bool> g_boxOpen{ false }, g_boxInLobby{ false }, g_boxHost{ false }, g_boxConnected{ false };
std::atomic<bool> g_mainMenu{ true }, g_reopen{ false };
std::atomic<ULONGLONG> g_labelsUntil{ 0 }, g_reopenAfter{ 0 };
int g_textTurn = 0;
uintptr_t g_box = 0, g_boxVtbl = 0;  // the open lobby window (main thread)
// Its text and title element handles (box+0x9D0..+0x9F0) as opened: a window closed with Esc is never
// answered, and its memory may become another window of the same kind, which gets new handles.
uint64_t g_boxSig[4] = {};
constexpr uintptr_t kBoxElements = 0x9D0;
std::string g_shownText;

// Texts are given to the game as pointers: fixed buffers, rewritten whole.
char g_title[256], g_body[4096], g_desc[1024], g_note[512];

SRWLOCK g_noteLock = SRWLOCK_INIT;
std::vector<std::string> g_notes;

const Lang& L() { return g_russian.load(std::memory_order_relaxed) ? kRu : kEn; }

std::string Escaped(const std::string& s) {  // a name must not become markup
	std::string out;
	for (char c : s) out += c == '<' ? '(' : c == '>' ? ')' : c;
	return out;
}

std::string Format(const char* fmt, const std::string& a, const std::string& b = {}) {
	char buf[1024];
	snprintf(buf, sizeof(buf), fmt, a.c_str(), b.c_str());
	return buf;
}

void Store(char* dst, size_t n, const std::string& s) {
	const size_t len = (std::min)(s.size(), n - 1);
	char tmp[4096];
	memcpy(tmp, s.data(), len);
	tmp[len] = 0;
	memcpy(dst, tmp, len + 1);
}

std::string BodyText() {
	const Lang& l = L();
	const Lobby s = g_lobby ? g_lobby() : Lobby{};
	std::string t;
	auto line = [&t](const std::string& x) {
		if (!t.empty()) t += "<br>";
		t += x;
	};
	if (s.otherVersion) line(Format(l.otherVersion, version::Name(s.otherVersion), version::Name(s.version)));
	if (s.failure == 1) line(l.createFailed);
	if (s.failure == 2) line(l.joinFailed);
	if (s.connected) {
		line(Format(l.connected, Escaped(s.partner)));
	} else if (s.busy) {
		line(l.busy);
		line(l.refresh);
	} else if (s.inLobby && s.host) {
		line(l.hostWait);
		if (!s.code.empty()) line(Format(l.codeLine, s.code));
		line(l.refresh);
	} else if (s.inLobby) {
		line(s.owner.empty() ? l.busy : Format(l.joinWait, Escaped(s.owner)));
		line(l.refresh);
	} else {
		line(l.intro);
		line(l.help);
		if (s.codeError) line(l.noCode);
		else line(s.clipboardCode.empty() ? std::string(l.noClipboard) : Format(l.inClipboard, s.clipboardCode));
	}
	line("");
	line(Format(l.versionLine, version::Name(s.version)));
	return t;
}

const char* TitleText() {
	const Lang& l = L();
	const Lobby s = g_lobby ? g_lobby() : Lobby{};
	std::string t = l.title;
	if (s.connected) t += " · " + Escaped(s.partner);
	else if (s.inLobby || s.busy) t += std::string(" · ") + l.tag;
	Store(g_title, sizeof(g_title), t);
	return g_title;
}

const char* TextLookup(void* db, uint64_t key, bool* found) {
	const bool labels = (key == kYesText || key == kNoText) && GetTickCount64() < g_labelsUntil;
	if (key == kNoteText) {
		if (found) *found = true;
		return g_note;
	}
	if (key != kLibraryText && key != kLobbyText && key != kLobbyText2 && key != kDescText && !labels)
		return g_textHook.call<const char*>(db, key, found);
	const char* library = g_textHook.call<const char*>(db, kLibraryText, nullptr);
	g_russian = library && !strcmp(library, kRu.library);
	const Lang& l = L();
	if (found) *found = true;
	if (labels) {
		if (key == kYesText) {
			if (!g_boxInLobby) return l.create;
			// "GO TO PARTNER" (l.goTo) comes back with the teleport (stage 2).
			return g_boxHost ? l.invite : l.ok;
		}
		return g_boxInLobby ? l.leave : l.joinCode;
	}
	if (key == kLobbyText || key == kLobbyText2) {
		Store(g_body, sizeof(g_body), BodyText());
		return g_body;
	}
	if (key == kDescText) {
		const std::string body = BodyText();
		const size_t br = body.find("<br>");
		Store(g_desc, sizeof(g_desc), body.substr(0, br));
		return g_desc;
	}
	return TitleText();
}

bool Visible(uintptr_t condition, uintptr_t a2, uintptr_t a3, uintptr_t a4) {
	if (condition && *reinterpret_cast<const uint64_t*>(condition + 8) == kQuitLibrary) return false;  // false = shown
	return g_visibleHook.call<bool>(condition, a2, a3, a4);
}

// The game's yes/no window with the lobby text. Two buttons only: with three, Cancel sent the same
// event as the second button. Close = Back (Esc).
bool OpenLobby(bool mainMenu) {
	const Lobby s = g_lobby ? g_lobby() : Lobby{};
	if (s.inLobby && s.host && !s.code.empty()) clipboard::Set(s.code);  // the code in the clipboard again
	g_boxInLobby = s.inLobby || s.busy || s.connected;
	g_boxHost = s.host;
	g_boxConnected = s.connected;
	g_labelsUntil = GetTickCount64() + 1500;
	const uintptr_t base = engine::g_base;
	using StackFn = uintptr_t (*)(uintptr_t, uint64_t);
	using BoxFn = uintptr_t (*)(uintptr_t, const char*, uint64_t, uint64_t, uint64_t, int);
	const uintptr_t stack = reinterpret_cast<StackFn>(base + kPageStackRva)(0, mainMenu ? Sid("main") : Sid("ingame"));
	const uintptr_t box = stack ? reinterpret_cast<BoxFn>(base + kMessageBoxRva)(stack, "menu/message-box-yes-no",
		(g_textTurn ^= 1) ? kLobbyText2 : kLobbyText, kLobbyBox, 0, 2) : 0;
	if (box) {
		reinterpret_cast<void (*)(uintptr_t, uint64_t)>(base + kBoxTitleRva)(box, kLibraryText);  // without it the box did not show
		g_box = box;
		g_boxVtbl = *reinterpret_cast<const uintptr_t*>(box);
		if (!engine::SafeCopy(g_boxSig, box + kBoxElements, sizeof(g_boxSig))) g_boxVtbl = 0;  // never updated
		g_shownText = BodyText();
		g_boxOpen = true;
		g_reopen = false;
	}
	return box != 0;
}

void RequestReopen(ULONGLONG delayMs) {
	g_reopenAfter = GetTickCount64() + delayMs;
	g_reopen = true;
}

void OnPress(safetyhook::Context& ctx) {
	// A branch shared with "quit to desktop": rax still holds the pressed button's name.
	if (ctx.rax != Sid("buttonQuitToLibrary")) return;
	const uintptr_t m = ctx.r15;
	using MainMenuFn = bool (*)(uintptr_t);
	const auto mainMenu = reinterpret_cast<MainMenuFn>(*reinterpret_cast<uintptr_t*>(*reinterpret_cast<uintptr_t*>(m) + kMainMenuVcall));
	g_mainMenu = mainMenu(m);
	Log("menu: multiplayer pressed, lobby window %s", OpenLobby(g_mainMenu) ? "opened" : "FAILED");
	ctx.rip = engine::g_base + kPressDoneRva;
}

// An answer in our window: handled here; the game gets an id it does not know.
void OnAnswer(safetyhook::Context& ctx) {
	if (ctx.rdi != kLobbyBox) return;
	g_boxOpen = false;
	g_box = 0;
	const uint64_t button = *reinterpret_cast<const uint64_t*>(ctx.rsp + 0x30);
	if (button != kMessageBoxOk && button != kMessageBoxCancel) Log("menu: lobby window closed (%016llX)", static_cast<unsigned long long>(button));
	Action a = Action::None;
	if (button == kMessageBoxOk) {
		if (!g_boxInLobby) a = Action::CreateLobby;
		else if (g_boxHost) a = Action::Invite;
	} else if (button == kMessageBoxCancel) {
		a = g_boxInLobby ? Action::Leave : Action::JoinByCode;
	}
	if (a != Action::None) {
		Log("menu: lobby button %d", static_cast<int>(a));
		if (g_action) g_action(a);
		// Show the window again with the new state (the open one does not update).
		if (a == Action::CreateLobby) RequestReopen(2500);
		else if (a == Action::JoinByCode) RequestReopen(1500);
	}
	ctx.rdi = 1;
}

template <typename Hook, typename Fn>
bool Make(Hook& out, uintptr_t rva, Fn fn, const char* what) {
	auto h = Hook::create(reinterpret_cast<void*>(engine::g_base + rva), fn);
	if (h) out = std::move(*h);
	else Log("menu: %s hook FAILED", what);
	return static_cast<bool>(h);
}

}  // namespace

bool Russian() { return g_russian; }

void OnFrame() {
	g_mainThread = GetCurrentThreadId();
	if (g_registered || !g_installed) return;
	g_registered = true;
	using AddFn = uintptr_t (*)(uintptr_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
	const uintptr_t src = reinterpret_cast<AddFn>(engine::g_base + kAddDataSourceRva)(engine::g_base + kDataSourcesRva,
		Sid("Menu2::DataSourceActionAvailableButton"), kQuitLibrary, kLibraryText, kDescText, 0);
	Log("menu: description %s", src ? "registered" : "FAILED");
}

static locator::Target target;
void SetLocator(locator::Target t) {
    AcquireSRWLockExclusive(&g_noteLock);
    target=t;
    ReleaseSRWLockExclusive(&g_noteLock);
}

void ScriptTick() {
	if (GetCurrentThreadId() != g_mainThread.load(std::memory_order_relaxed)) return;
	// Notes: one at a time, every 4 s (the HUD message is a script function: main thread).
	static ULONGLONG lastNote = 0;
	const ULONGLONG now = GetTickCount64();
	if (now - lastNote >= 4000) {
		std::string text;
		AcquireSRWLockExclusive(&g_noteLock);
		if (!g_notes.empty()) {
			text = g_notes.front();
			g_notes.erase(g_notes.begin());
		}
		ReleaseSRWLockExclusive(&g_noteLock);
		if (!text.empty()) {
			lastNote = now;
			Store(g_note, sizeof(g_note), text);
			engine::HudMessage(kNoteText, 4.0f);
			Log("note: %s", text.c_str());
		}
	}
	// A locator is transient, never queued behind old coordinates.
    static ULONGLONG lastCue=0;
    if(g_installed && !g_boxOpen && now-lastNote>=4000 && now-lastCue>=1000) {
        lastCue=now;
        AcquireSRWLockShared(&g_noteLock);
        const auto t=target;
        ReleaseSRWLockShared(&g_noteLock);
        if(t.mode!=sync4::Mode::waiting && t.mode!=sync4::Mode::cinematic &&
           now-t.sampled<=500 && engine::InLevel() && !engine::InCutscene()) {
            locator::Rotation rotation{};
            if(t.mode==sync4::Mode::tracking) {
                auto camera=engine::CurrentView();
                if(camera.ok) std::copy_n(camera.cam.rot,4,rotation.begin());
            }
            auto text=locator::label(t,rotation,Russian(),now);
            if(!text.empty()) {
                Store(g_note,sizeof(g_note),text);
                engine::HudMessage(kNoteText,0.95f);
            }
        }
    }
    // The open window: new text when the lobby changed (a friend joined, connected, the code came).
	static ULONGLONG lastCheck = 0;
	if (g_installed && g_boxOpen && g_box && now - lastCheck >= 250) {
		lastCheck = now;
		const std::string text = BodyText();
		uintptr_t vtbl = 0;
		uint64_t sig[4] = {};
		if (!engine::Read(g_box, vtbl) || !g_boxVtbl || vtbl != g_boxVtbl || !engine::SafeCopy(sig, g_box + kBoxElements, sizeof(sig)) ||
			memcmp(sig, g_boxSig, sizeof(sig)) != 0) {
			g_box = 0;  // gone (closed without an answer): never touched again
			g_boxOpen = false;
			Log("menu: lobby window gone - no more updates");
		} else if (text != g_shownText) {
			g_shownText = text;
			reinterpret_cast<void (*)(uintptr_t, uint64_t)>(engine::g_base + kBoxTextRva)(g_box,
				(g_textTurn ^= 1) ? kLobbyText2 : kLobbyText);
			Log("menu: lobby window text updated");
		}
	}
	if (!g_installed || !g_reopen.load(std::memory_order_relaxed) || g_boxOpen.load(std::memory_order_relaxed)) return;
	bool want = true;
	if (now >= g_reopenAfter && g_reopen.compare_exchange_strong(want, false))
		Log("menu: lobby window reopened %s", OpenLobby(g_mainMenu) ? "ok" : "FAILED");
}

void Notify(const char* en, const char* ru, const std::string& name) {
	const std::string text = Format(Russian() ? ru : en, Escaped(name));
	AcquireSRWLockExclusive(&g_noteLock);
	if (g_notes.size() < 8) g_notes.push_back(text);
	ReleaseSRWLockExclusive(&g_noteLock);
}

bool Install(LobbyFn lobby, ActionFn action) {
	g_lobby = lobby;
	g_action = action;
	// Press and answer first, visibility last: a visible item without our press hook would quit to the library.
	const bool ok = Make(g_pressHook, kPressRva, OnPress, "press") && Make(g_answerHook, kAnswerRva, OnAnswer, "answer") &&
		Make(g_textHook, kTextLookupRva, TextLookup, "text") && Make(g_visibleHook, kVisibleRva, Visible, "visibility");
	if (!ok) {
		g_visibleHook = {};
		g_textHook = {};
		g_answerHook = {};
		g_pressHook = {};
	}
	g_installed = ok;
	Log("menu: %s", ok ? "multiplayer item on" : "multiplayer item off");
	return ok;
}

}  // namespace menu
