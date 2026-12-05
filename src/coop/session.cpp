#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>

#include "config.hpp"
#include "coop/enemies.hpp"
#include "coop/objects.hpp"
#include "coop/partner.hpp"
#include "coop/mirror.hpp"
#include "coop/probe.hpp"
#include "coop/session.hpp"
#include "coop/state.hpp"
#include "coop/story.hpp"
#include "log.hpp"
#include "net/link.hpp"
#include "net/steam.hpp"
#include "ui/clipboard.hpp"
#include "ui/menu.hpp"
#include "version.hpp"

namespace session {

namespace {

constexpr uint64_t kPoseEveryMs = 33, kStateEveryMs = 250;
constexpr uint64_t kTestAnimDelayMs = 1000;  // F10: the figure follows the own trail 1 s behind
constexpr uint64_t kDeathReloadMs = 2000;
constexpr uint64_t kFollowSettleMs = 3000, kFollowCooldownMs = 20000;
constexpr int kFollowTriesPerChapter = 2;

net::Link g_link(version::kCode);
std::atomic<int> g_menuAction{ 0 };
bool g_codeError = false;
bool g_test = false;  // F10 without a partner: a copy follows the own player

SRWLOCK g_lobbyLock = SRWLOCK_INIT;
menu::Lobby g_lobbyView;  // what the menu shows, written each frame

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
	const Config c = LoadConfig(GameDirFile(L"tlou-coop.ini"));
	coop::SetConfig(c);
	net::LinkConfig l;
	l.name = c.name;
	l.peerIp = c.peerIp;
	l.port = c.port;
	l.peerPort = c.peerPort;
	return l;
}

menu::Lobby ReadLobby() {
	AcquireSRWLockExclusive(&g_lobbyLock);
	menu::Lobby l = g_lobbyView;
	ReleaseSRWLockExclusive(&g_lobbyLock);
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
	AcquireSRWLockExclusive(&g_lobbyLock);
	g_lobbyView = std::move(l);
	ReleaseSRWLockExclusive(&g_lobbyLock);
}

void Teleport(coop::Requests& r) { r.teleportToPartner = true; }
void LoadPartner(coop::Requests& r) { r.loadPartnerChapter = true; }
void ReloadOwn(coop::Requests& r) { r.reloadOwn = true; }
void ResendDead(coop::Requests& r) { r.resendDead = true; }
void ResetEnemies(coop::Requests& r) { r.resetEnemies = true; }

void Leave() {
	if (g_link.GetState() == net::State::Off && !g_link.Lobby()) return;
	g_link.Leave();
	Log("net: left");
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
	case menu::Action::GoToPartner:
		coop::Request(Teleport);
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
	if (KeyPressed(VK_F6)) Leave();
	if (KeyPressed(VK_F7)) coop::Request(Teleport);
	if (KeyPressed(VK_F5)) coop::Request(LoadPartner);
	if (KeyPressed(VK_F11)) partner::TogglePuppet();
	if (KeyPressed(VK_F9)) {
		Log("F9: spawn probe");
		probe::Request();
	}
	if (KeyPressed(VK_F10)) {
		g_test = !g_test;
		coop::ClearPartnerTrail();
		Log("F10: test copy %s", g_test ? "on" : "off");
		menu::Notify(g_test ? "Test partner on: a figure 1 s behind you, with your movements. F10 - off" : "Test partner off",
			g_test ? "Тестовый напарник: фигура в 1 с позади вас, с вашими движениями. F10 - выкл." : "Тестовый напарник выключен");
	}
}

bool Finite(const float* v, int n) {
	for (int i = 0; i < n; ++i)
		if (!std::isfinite(v[i])) return false;
	return true;
}

uint16_t MeFlags(const coop::MeView& me) {
	return static_cast<uint16_t>((me.firing ? net::kFlagFiring : 0) | (me.crouch ? net::kFlagCrouch : 0) |
		(me.aim ? net::kFlagAim : 0) | (me.flashlight ? net::kFlagFlashlight : 0) | (me.inLevel ? net::kFlagInGame : 0) |
		(me.cutscene ? net::kFlagCutscene : 0) | (me.healing ? net::kFlagHealing : 0));
}

// The guest goes where the host is: from the main menu as soon as the host is in a level, and in a
// level when the host's chapter (node) differs for 3 s. Only on a node difference, at most twice per
// target: loading a checkpoint can land on a neighbouring task, and following that would loop.
void FollowHost(const Config& cfg, const coop::MeView& me, const coop::PartnerView& p, uint64_t lastPoseAt, uint64_t now) {
	static bool menuLoadSent = false;
	static uint64_t lastLoad = 0, diffSince = 0, triedNode = 0;
	static int tries = 0;
	const bool fresh = lastPoseAt && now - lastPoseAt < 1000;
	if (!g_link.Connected() || g_link.Host()) {
		menuLoadSent = false;
		diffSince = 0;
		return;
	}
	if (me.inLevel) menuLoadSent = false;
	const bool hostReady = fresh && p.inGame && !p.cutscene && p.chapter;
	if (!me.inLevel) {
		if (!hostReady && now - lastLoad > 20000 && !story::Loading()) menuLoadSent = false;
		if (hostReady && !menuLoadSent && now - lastLoad > 15000) {
			menuLoadSent = true;
			lastLoad = now;
			Log("net: %s is in the game - loading their chapter from the menu", p.name.c_str());
			menu::Notify("Loading %s's chapter...", "Загружаем главу игрока %s...", p.name);
			coop::RequestLoadChapter(p.chapter);
		}
		return;
	}
	if (!cfg.followChapter) return;
	const bool differs = hostReady && !me.cutscene && me.chapter && p.chapter.node != me.chapter.node;
	if (!differs) {
		diffSince = 0;
		return;
	}
	if (!diffSince) diffSince = now;
	if (p.chapter.node != triedNode) {
		triedNode = p.chapter.node;
		tries = 0;
	}
	if (now - diffSince < kFollowSettleMs || now - lastLoad < kFollowCooldownMs || tries >= kFollowTriesPerChapter) return;
	++tries;
	lastLoad = now;
	diffSince = 0;
	Log("net: %s is in another chapter - loading it (try %d)", p.name.c_str(), tries);
	menu::Notify("Loading %s's chapter...", "Загружаем главу игрока %s...", p.name);
	coop::Request(LoadPartner);
}

}  // namespace

void Init() {
	coop::SetConfig(LoadConfig(GameDirFile(L"tlou-coop.ini")));
	objects::Init();
	mirror::Init();
	menu::Install(ReadLobby, [](menu::Action a) { g_menuAction = static_cast<int>(a); });
}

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

	const coop::MeView me = coop::GetMe();
	const Config cfg = coop::GetConfig();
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
		Log("net: the partner has mod %s, I have %s - not connecting", version::Name(other).c_str(), version::Name().c_str());
		menu::Notify("Your partner has another mod version - install the same one", "У напарника другая версия мода - поставьте одинаковую");
	}

	// Connected / disconnected.
	static bool wasConnected = false;
	static coop::PartnerView pv;
	static uint64_t lastPoseAt = 0, partnerDiedAt = 0;
	if (connected != wasConnected) {
		wasConnected = connected;
		coop::ClearPartnerTrail();
		pv = {};
		lastPoseAt = partnerDiedAt = 0;
		if (connected) {
			coop::Request(ResetEnemies);
			Log("net: connected to %s (%s)", g_link.PeerName().c_str(), g_link.Host() ? "I am the host" : "they are the host");
			menu::Notify("%s joined", "%s подключился", g_link.PeerName());
		} else {
			Log("net: partner gone");
			menu::Notify("Partner disconnected", "Напарник отключился");
		}
	}

	for (const net::Packet& p : packets) {
		switch (p.type) {
		case net::kPose: {
			coop::Loc l;
			memcpy(l.pos, p.pos, sizeof(l.pos));
			memcpy(l.rot, p.rot, sizeof(l.rot));
			coop::RecordPartner(now, l, p.senderMs);
			pv.weapon = p.target;
			float pitch = 0.0f;
			memcpy(&pitch, &p.aux, sizeof(pitch));
			pv.aimPitch = std::isfinite(pitch) ? std::clamp(pitch, -1.2f, 1.2f) : 0.0f;
			pv.firing = p.flags & net::kFlagFiring;
			pv.crouch = p.flags & net::kFlagCrouch;
			pv.aim = p.flags & net::kFlagAim;
			pv.flashlight = p.flags & net::kFlagFlashlight;
			pv.healing = p.flags & net::kFlagHealing;
			pv.look = net::GetText(p);
			[[fallthrough]];
		}
		case net::kState:
			pv.inGame = p.flags & net::kFlagInGame;
			pv.cutscene = p.flags & net::kFlagCutscene;
			pv.chapter = { p.chapterNode, p.chapterTask };
			if (p.type == net::kPose) lastPoseAt = now;
			break;
		case net::kEnemy:
			coop::PushEnemyIn({ p.target, p.value, (p.flags & net::kFlagDead) != 0 });
			break;
		case net::kNpcPos:
			if (!g_link.Host() && Finite(p.pos, 3) && Finite(p.rot, 4)) {
				coop::NpcPosEvent ev;
				ev.npc = p.target;
				memcpy(ev.loc.pos, p.pos, sizeof(ev.loc.pos));
				memcpy(ev.loc.rot, p.rot, sizeof(ev.loc.rot));
				coop::PushNpcPosIn(ev);
			}
			break;
		case net::kObject: {
			if (!Finite(p.pos, 3) || !Finite(p.rot, 4)) break;
			coop::ObjectEvent ev;
			ev.object = p.target;
			memcpy(ev.loc.pos, p.pos, sizeof(ev.loc.pos));
			memcpy(ev.loc.rot, p.rot, sizeof(ev.loc.rot));
			coop::PushObjectIn(ev);
			break;
		}
		case net::kDoor:
			coop::PushDoorIn(p.target);
			break;
		case net::kThrow: {
			if (!Finite(p.pos, 3) || !Finite(p.rot, 3)) break;
			coop::ThrowEvent ev;
			ev.item = p.target;
			memcpy(ev.from, p.pos, sizeof(ev.from));
			memcpy(ev.to, p.rot, sizeof(ev.to));
			coop::PushThrowIn(ev);
			break;
		}
		case net::kDifficulty:
			pv.difficulty = static_cast<int>(p.aux);
			break;
		case net::kDeath:
			Log("death: %s died", g_link.PeerName().c_str());
			if (cfg.sharedDeath) {
				partnerDiedAt = now;
				menu::Notify("%s died - restarting the checkpoint together", "%s погиб - перезапускаем чекпоинт вместе", g_link.PeerName());
			} else {
				menu::Notify("%s died", "%s погиб", g_link.PeerName());
			}
			break;
		default:
			break;
		}
	}
	pv.connected = connected;
	pv.test = g_test && !connected;
	pv.host = connected && g_link.Host();
	pv.name = g_link.PeerName();
	if (pv.test) {  // F10: the copy follows the own player with a delay
		pv.look = me.look;
		pv.weapon = me.weapon;
		pv.aimPitch = me.aimPitch;
		pv.firing = me.firing;
		pv.crouch = me.crouch;
		pv.aim = me.aim;
		pv.flashlight = me.flashlight;
		pv.healing = me.healing;
		pv.inGame = me.inLevel;
		pv.cutscene = me.cutscene;
		pv.chapter = me.chapter;
		// The game moves the player ~30 times a second: frames in between read the same spot. Only new
		// spots go into the trail (else the follower moved in 30 Hz steps); after a stop the last spot is
		// recorded again just before the new one, so the trail does not glide across the pause.
		static coop::Loc prev;
		static uint64_t prevT = 0, lastRec = 0, frames = 0, moves = 0, lastStat = 0;
		if (me.inLevel) {
			++frames;
			if (!prevT || memcmp(&prev, &me.loc, sizeof(prev)) != 0) {
				++moves;
				if (prevT && now - lastRec > 100) coop::RecordPartner((std::min)(prevT, now - 12), prev, 0);  // the trail takes samples 12 ms apart
				coop::RecordPartner(now, me.loc, 0);
				lastRec = now;
				prev = me.loc;
			}
			prevT = now;
		}
		if (now - lastStat >= 5000) {
			if (frames) Log("F10: 5 s: %llu frames, %llu with a new player position", static_cast<unsigned long long>(frames),
				static_cast<unsigned long long>(moves));
			lastStat = now;
			frames = moves = 0;
		}
	}
	coop::SetPartner(pv);

	if (partnerDiedAt && now - partnerDiedAt >= kDeathReloadMs) {
		partnerDiedAt = 0;
		if (connected && me.inLevel) coop::Request(ReloadOwn);
	}
	if (coop::TakeMyDeath() && connected) {
		net::Packet d;
		d.type = net::kDeath;
		g_link.Send(d, true);
	}
	for (const coop::EnemyEvent& e : coop::TakeEnemyOut()) {
		if (!connected) continue;
		net::Packet p;
		p.type = net::kEnemy;
		p.target = e.npc;
		p.value = e.health;
		p.flags = e.dead ? net::kFlagDead : 0;
		g_link.Send(p, true);
	}
	for (const coop::NpcPosEvent& e : coop::TakeNpcPosOut()) {
		if (!connected || !g_link.Host()) continue;
		net::Packet p;
		p.type = net::kNpcPos;
		p.target = e.npc;
		memcpy(p.pos, e.loc.pos, sizeof(p.pos));
		memcpy(p.rot, e.loc.rot, sizeof(p.rot));
		g_link.Send(p);
	}
	for (const coop::ObjectEvent& e : coop::TakeObjectOut()) {
		if (!connected) continue;
		net::Packet p;
		p.type = net::kObject;
		p.target = e.object;
		memcpy(p.pos, e.loc.pos, sizeof(p.pos));
		memcpy(p.rot, e.loc.rot, sizeof(p.rot));
		g_link.Send(p, true);
	}
	for (uint64_t door : coop::TakeDoorOut()) {
		if (!connected) continue;
		net::Packet p;
		p.type = net::kDoor;
		p.target = door;
		g_link.Send(p, true);
	}
	for (const coop::ThrowEvent& t : coop::TakeThrowOut()) {
		if (!connected) continue;
		net::Packet p;
		p.type = net::kThrow;
		p.target = t.item;
		memcpy(p.pos, t.from, sizeof(p.pos));
		memcpy(p.rot, t.to, sizeof(t.to));
		g_link.Send(p, true);
	}
	// Both reached the same chapter: the host tells which enemies are already dead.
	static bool wasSame = false;
	const bool same = connected && me.chapter && pv.chapter && me.chapter.node == pv.chapter.node;
	if (same && !wasSame && g_link.Host()) coop::Request(ResendDead);
	wasSame = same;

	// Animation: the own list to the partner (or straight back to the own figure in a solo test), the
	// partner's onto the figure.
	{
		static std::vector<uint32_t> own, theirs;
		static std::deque<std::pair<uint64_t, std::vector<uint32_t>>> delayed;  // F10: as if 1 s away
		static uint64_t lastAnim = 0;
		if (!g_test || connected) delayed.clear();
		if (mirror::TakeOwn(own)) {
			if (!connected && g_test) {
				if (delayed.size() < 400) delayed.emplace_back(now, own);
			} else if (!connected) {
				mirror::SetRemote(own);
			} else if (now - lastAnim >= kPoseEveryMs) {
				lastAnim = now;
				g_link.SendAnim(own.data(), static_cast<uint32_t>(own.size()), static_cast<uint32_t>(now));
			}
		}
		bool due = false;
		while (!delayed.empty() && now - delayed.front().first >= kTestAnimDelayMs) {
			own.swap(delayed.front().second);
			delayed.pop_front();
			due = true;
		}
		if (due) mirror::SetRemote(own);
		uint32_t theirMs = 0;
		if (connected && g_link.TakeAnim(theirs, theirMs)) mirror::SetRemote(theirs);
	}

	if (connected) {
		static uint64_t lastPose = 0, lastState = 0;
		static uint16_t lastFlags = 0;
		const uint16_t flags = MeFlags(me);
		if (me.inLevel && now - lastPose >= kPoseEveryMs) {
			lastPose = now;
			net::Packet p;
			p.type = net::kPose;
			p.flags = flags;
			p.senderMs = static_cast<uint32_t>(now);
			memcpy(p.pos, me.loc.pos, sizeof(p.pos));
			memcpy(p.rot, me.loc.rot, sizeof(p.rot));
			p.target = me.weapon;
			memcpy(&p.aux, &me.aimPitch, sizeof(me.aimPitch));
			net::SetText(p, me.look);
			g_link.Send(p);
		}
		if (now - lastState >= kStateEveryMs || (flags & ~net::kFlagFiring) != (lastFlags & ~net::kFlagFiring)) {
			lastState = now;
			lastFlags = flags;
			net::Packet s;
			s.type = net::kState;
			s.flags = flags;
			g_link.Send(s);
		}
		static uint64_t lastDifficulty = 0;
		if (g_link.Host() && me.difficulty >= 0 && now - lastDifficulty >= 3000) {
			lastDifficulty = now;
			net::Packet d;
			d.type = net::kDifficulty;
			d.aux = static_cast<uint32_t>(me.difficulty);
			g_link.Send(d);
		}
		static uint64_t lastPingLog = 0;
		if (g_link.Ping() >= 0 && now - lastPingLog >= 30000) {
			lastPingLog = now;
			Log("net: ping %d ms", g_link.Ping());
		}
	}
	FollowHost(cfg, me, pv, lastPoseAt, now);
	PublishLobby(now);
}

void ScriptTick(uint64_t now) {
	const Config cfg = coop::GetConfig();
	const coop::PartnerView p = coop::GetPartner();
	coop::MeView me;
	story::Tick(cfg, p, me, now);
	partner::Tick(cfg, p, me, now);
	enemies::Tick(p.connected && me.inLevel, p.host, me.cutscene || p.cutscene, partner::Current(),
		story::LastOwnShotMs(), partner::LastCopyShotMs(), now);
	objects::Tick(p.connected, me, now);
	probe::Tick(p, me, now);
}

}  // namespace session
