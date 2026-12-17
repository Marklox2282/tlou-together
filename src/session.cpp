#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <atomic>

#include "config.hpp"
#include "log.hpp"
#include "net/link.hpp"
#include "net/steam.hpp"
#include "session.hpp"
#include "ui/clipboard.hpp"
#include "ui/menu.hpp"
#include "version.hpp"

namespace session {

namespace {

constexpr uint64_t kStateEveryMs = 50;

net::Link g_link(version::kCode);
std::atomic<int> g_menuAction{ 0 };
bool g_codeError = false;
bool showDirection=true, solo=false;
locator::Echo echo;

SRWLOCK g_lock = SRWLOCK_INIT;
Me g_me;
menu::Lobby g_lobbyView;  // what the menu shows, written each frame

Me GetMe() {
	AcquireSRWLockShared(&g_lock);
	Me m = g_me;
	ReleaseSRWLockShared(&g_lock);
	return m;
}

// ---- keys: only while the game window is in front ------------------------------------------
bool GameFocused() {
	DWORD pid = 0;
	GetWindowThreadProcessId(GetForegroundWindow(), &pid);
	return pid == GetCurrentProcessId();
}

bool KeyPressed(int vk) {
	static bool down[256]{};
	const bool now = (GetAsyncKeyState(vk) & 0x8000) != 0;
	const bool pressed = now && !down[vk];
	down[vk] = now;
	return pressed && GameFocused();
}

net::LinkConfig LinkConfigNow() {
	const Config c = LoadConfig(GameDirFile(L"tlou-together-4.ini"));
	net::LinkConfig l;
	l.name = c.name;
	l.peerIp = c.peerIp;
	l.port = c.port;
	l.peerPort = c.peerPort;
	return l;
}

menu::Lobby ReadLobby() {
	AcquireSRWLockShared(&g_lock);
	menu::Lobby l = g_lobbyView;
	ReleaseSRWLockShared(&g_lock);
	return l;
}

void PublishLobby(uint64_t now) {
	static uint64_t lastClip = 0;
	static std::string clip;
	if (now - lastClip >= 1000) {  // reading the clipboard every frame is not free
		lastClip = now;
		const net::LobbyKey k = net::LobbyFromCode(clipboard::Text());
		clip = k.lobby ? net::LobbyCode(k) : std::string();  // a checked code, never the clipboard itself
	}
	menu::Lobby l;
	l.inLobby = g_link.Lobby() != 0 || g_link.GetState() != net::State::Off;
	l.busy = g_link.LobbyBusy();
	l.host = g_link.LobbyHost();
	l.connected = g_link.Connected();
	l.partner = g_link.PeerName();
	l.owner = g_link.LobbyOwnerName();
	l.code = g_link.Code();
	l.clipboardCode = clip;
	l.codeError = g_codeError;
	l.failure = g_link.LobbyFailure();
	l.version = version::kCode;
	l.otherVersion = g_link.PeerOtherVersion(now);
	AcquireSRWLockExclusive(&g_lock);
	g_lobbyView = std::move(l);
	ReleaseSRWLockExclusive(&g_lock);
}

void Leave() {
	if (g_link.GetState() == net::State::Off && !g_link.Lobby()) return;
	g_link.Leave();
	menu::Notify("Multiplayer: disconnected", "Мультиплеер: отключено");
}

void DoAction(menu::Action a, uint64_t now) {
	switch (a) {
	case menu::Action::CreateLobby:
		g_codeError = false;
		g_link.CreateLobby(LinkConfigNow(), now);
		break;
	case menu::Action::JoinByCode: {
		const net::LobbyKey key = net::LobbyFromCode(clipboard::Text());
		g_codeError = !key.lobby;
		Log("net: join by code - %s", key.lobby ? "lobby code found" : "the clipboard holds no lobby code");  // not the code: it has the secret
		if (key.lobby) g_link.JoinLobby(key, LinkConfigNow(), now);
		break;
	}
	case menu::Action::Invite:
		g_link.Invite();
		break;
	case menu::Action::Leave:
		Leave();
		break;
	default:
		break;
	}
}

void Keys(uint64_t now) {
	if (KeyPressed(VK_F8) && g_link.GetState() == net::State::Off) {
		const bool ok = g_link.Start(LinkConfigNow(), now);
		Log("F8: %s", ok ? "looking for a partner" : "network did not start");
		if (ok) menu::Notify("Multiplayer: looking for your partner (F6 - stop)", "Мультиплеер: ищем напарника (F6 - стоп)");
	}
	if (KeyPressed(VK_F6)) { Leave(); solo=false; echo.reset(); }
    if (KeyPressed(VK_F7)) {
        showDirection=!showDirection;
        Log("locator: %s", showDirection?"on":"off");
    }
    if (KeyPressed(VK_F9) && g_link.GetState()==net::State::Off && !g_link.LobbyBusy()) {
        solo=!solo;
        echo.reset();
        if(solo) {
            showDirection=true;
            menu::Notify("Trail test: walk for 3 seconds. F9 to stop","Тест следа: иди 3 секунды. F9 для выхода");
        } else menu::Notify("Trail test off","Тест следа выключен");
    }
}

// ---- the partner's state: logged on change (stage 2 acts on it) --------------------------------
sync4::Track track;
uint32_t generation{};
}  // namespace

void SetMe(const Me& me) {
	AcquireSRWLockExclusive(&g_lock);
	g_me = me;
	ReleaseSRWLockExclusive(&g_lock);
}

void Init() { menu::Install(ReadLobby, [](menu::Action a) { g_menuAction = static_cast<int>(a); }); }

void MenuTick() { menu::ScriptTick(); }

void FrameTick(uint64_t now) {
	menu::OnFrame();
	Keys(now);
	if (const int a = g_menuAction.exchange(0)) DoAction(static_cast<menu::Action>(a), now);
	// Steam: once the game has been running a few seconds (its own Steam start is done by then).
	static uint64_t firstFrame = 0;
	if (!firstFrame) firstFrame = now;
	static bool steamTried = false;
	if (!steamTried && now - firstFrame >= 3000) {
		steamTried = true;
		Log("steam: %s", steam::Init() ? "ok" : "not available (only a direct UDP connection works)");
	}
	if (const uint64_t invite = steam::Ready() ? steam::TakeInvite() : 0) {  // accepted a Steam invite: a friend, no secret needed
		Log("net: Steam invite accepted");
		g_link.JoinLobby({ invite, 0 }, LinkConfigNow(), now);
	}

	Me me = GetMe();
    if (me.sampled<now && now-me.sampled>300) me={};
	g_link.SetChapter(me.chapter.node, me.chapter.task);
	const std::vector<net::Packet> packets = g_link.Tick(now);
	const bool connected = g_link.Connected();

	// The own new lobby: its code to the clipboard at once.
	static uint64_t copiedLobby = 0;
	if (g_link.Lobby() && g_link.LobbyHost() && g_link.Lobby() != copiedLobby && !g_link.Code().empty()) {
		copiedLobby = g_link.Lobby();
		clipboard::Set(g_link.Code());
		Log("net: lobby code copied to the clipboard");
		menu::Notify("Lobby code copied - paste it to your friend", "Код лобби скопирован - отправьте его другу");
	}
	static int lastFailure = 0;
	if (g_link.LobbyFailure() != lastFailure) {
		lastFailure = g_link.LobbyFailure();
		if (lastFailure == 1) menu::Notify("Could not create the lobby (is Steam online?)", "Не удалось создать лобби (Steam в сети?)");
		if (lastFailure == 2) menu::Notify("Could not join the lobby", "Не удалось войти в лобби");
	}
	static uint32_t toldVersion = 0;
	if (const uint32_t other = g_link.PeerOtherVersion(now); other && other != toldVersion) {
		toldVersion = other;
		menu::Notify("Your partner has mod %s - install the same version", "У напарника мод версии %s - поставьте одинаковую",
			version::Name(other));
	}

	static bool wasConnected = false;
	if (connected != wasConnected) {
		wasConnected = connected;
		track = {};
		if (connected) {
			Log("net: connected to %s (%s)", g_link.PeerName().c_str(), g_link.Host() ? "I am the host" : "they are the host");
			menu::Notify("%s joined", "%s подключился", g_link.PeerName());
		} else {
			Log("net: partner gone");
			menu::Notify("Partner disconnected", "Напарник отключился");
		}
	}

	static uint64_t sent=0, logged=0;
    static auto mode=sync4::Mode::waiting;
    if (!connected || generation!=g_link.Generation()) {
        generation=g_link.Generation();
        track={}; sent=0; logged=0; mode=sync4::Mode::waiting;
    }
    if(solo && (g_link.GetState()!=net::State::Off || g_link.LobbyBusy() || g_link.Lobby())) {
        echo.reset();
        solo=false;
    }
    sync4::Frame local{me.chapter.node,me.chapter.task,me.hero,me.inLevel,me.cutscene,me.located,me.point,me.rotation};
    sync4::View view{sync4::Mode::waiting};
    if(solo) view=echo.tick(local,now);
    if (connected) {
        for(const auto& p: packets)
            if(p.type==net::kState && p.aux==generation) track.accept(sync4::decode(p),now);
        if(!sent || now-sent>=kStateEveryMs) {
            g_link.Send(sync4::encode(local));
            sent=now;
        }
        view=track.sample(local,now);
        if(view.mode!=mode || now-logged>=5000) {
            constexpr const char* names[]={"waiting","cinematic","chapter mismatch","hero mismatch","tracking"};
            mode=view.mode; logged=now;
            Log("sync4: %s partner=(%.2f %.2f %.2f)",names[static_cast<int>(mode)],view.pos[0],view.pos[1],view.pos[2]);
        }
    }
    menu::SetLocator(showDirection ? locator::Target{view.mode,local.point,view.pos,solo,now} : locator::Target{});
    PublishLobby(now);
}

}  // namespace session
