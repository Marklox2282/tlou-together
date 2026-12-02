// Logic that does not need the game: protocol, lobby code, ini, partner trail and follow decisions,
// spawner choice rules. Exit code 0 = all passed.
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "config.hpp"
#include "coop/follow.hpp"
#include "coop/trail.hpp"
#include "game/looks.hpp"
#include "net/protocol.hpp"

static int g_fail = 0, g_checks = 0;
#define CHECK(c)                                                         \
	do {                                                                 \
		++g_checks;                                                      \
		if (!(c)) {                                                      \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);          \
			++g_fail;                                                    \
		}                                                                \
	} while (0)

static void TestLobbyCode() {
	const net::LobbyKey key{ 0x0186000000ABCDEFull, 0x5A5A5 };
	const std::string code = net::LobbyCode(key);
	CHECK(code.size() == 13 && code[4] == '-' && code[8] == '-');
	const net::LobbyKey back = net::LobbyFromCode(code);
	CHECK(back.lobby == key.lobby && back.secret == key.secret);
	// Pasted from a chat: lower case, spaces, O for 0.
	std::string messy = code;
	for (char& c : messy) c = static_cast<char>(tolower(c));
	CHECK(net::LobbyFromCode("  " + messy + "\r\n").lobby == key.lobby);
	CHECK(net::LobbyFromCode("hello world").lobby == 0);
	CHECK(net::LobbyFromCode("0D7C-RFW").lobby == 0);  // old short code: no secret
	CHECK(net::LobbyCode({ 0x1234, 1 }).empty());       // not a lobby id
	CHECK(net::Admit(77, 77, false));
	CHECK(!net::Admit(77, 76, false));
	CHECK(net::Admit(77, 0, true));
	CHECK(!net::Admit(0, 0, false));
}

static void TestPacket() {
	net::Packet p;
	p.type = net::kPose;
	CHECK(net::Valid(&p, sizeof(p)));
	bool other = false;
	net::Packet old = p;
	old.protocol = 3;
	CHECK(!net::Valid(&old, sizeof(old), &other) && other);
	const uint32_t oldMagic = 0x4F433154;  // tlou-together 0.43
	char legacy[96]{};
	memcpy(legacy, &oldMagic, 4);
	legacy[4] = 3;
	CHECK(!net::Valid(legacy, sizeof(legacy), &other) && other);
	CHECK(!net::Valid("junk!", 5, &other) && !other);
	net::SetText(p, std::string(100, 'x'));
	CHECK(net::GetText(p).size() == sizeof(p.text) - 1);
}

static void TestAnimWire() {
	// header(2 slots), clip -> slot 0, bind pose -> slot 1, blend 0+1 -> 0, terminator
	std::vector<uint32_t> w = { 0x20003, 2, 0x70007, 7, 1, 2, 0, 0, 0, 0x2000D, 1, 0x60008, 0, 1, 0, 1, 0, 0x20004, 0 };
	const uint32_t n = static_cast<uint32_t>(w.size());
	CHECK(net::AnimWireValid(w.data(), n));
	auto bad = [&](size_t at, uint32_t v) { auto c = w; c[at] = v; return !net::AnimWireValid(c.data(), n); };
	CHECK(bad(1, 0));          // no pose slots
	CHECK(bad(1, 65));         // too many
	CHECK(bad(6, 2));          // clip writes slot 2 of 2
	CHECK(bad(13, 9));         // blend reads slot 9
	CHECK(bad(2, 0x60007));    // a 6-dword clip carries a pointer: never on the wire
	CHECK(bad(9, 0x2000C));    // raw joint pose: unknown here
	CHECK(bad(17, 0x20008));   // no terminator
	CHECK(!net::AnimWireValid(w.data(), n - 2));
	CHECK(!net::AnimWireValid(w.data() + 2, n - 2));  // no header first
	std::vector<uint8_t> m(sizeof(net::AnimHeader) + n * 4);
	net::AnimHeader h;
	h.count = static_cast<uint16_t>(n);
	memcpy(m.data(), &h, sizeof(h));
	CHECK(net::ValidAnimMessage(m.data(), static_cast<int>(m.size())));
	CHECK(!net::ValidAnimMessage(m.data(), static_cast<int>(m.size()) - 4));
	net::Packet p;
	CHECK(!net::ValidAnimMessage(&p, sizeof(p)));
}

static void TestConfig() {
	CHECK(ParseConfig("").autoUpdate && !ParseConfig("auto_update=off").autoUpdate);
	const Config d = ParseConfig("");
	CHECK(d.peerIp.empty() && d.port == 7777 && d.sharedDeath && d.enemiesSeePartner);
	const Config c = ParseConfig("; comment\r\nname = Mark \r\npeer_ip=192.168.1.5\nport=8000\nshared_death=off\npartner_outline = 0\n");
	CHECK(c.name == "Mark");
	CHECK(c.peerIp == "192.168.1.5");
	CHECK(c.port == 8000);
	CHECK(!c.sharedDeath);
	CHECK(!c.partnerOutline);
	CHECK(c.enemiesSeePartner);
}

static coop::Loc At(float x, float y, float z) {
	coop::Loc l;
	l.pos[0] = x, l.pos[1] = y, l.pos[2] = z;
	return l;
}

static void TestTrail() {
	coop::Trail t;
	coop::Loc out;
	CHECK(t.Empty() && !t.At(1000, 100, out));
	t.Record(1000, At(0, 0, 0));
	t.Record(1100, At(10, 0, 0));
	CHECK(t.At(1150, 100, out) && std::fabs(out.pos[0] - 5.0f) < 0.01f);  // halfway at 1050
	CHECK(t.At(5000, 100, out) && out.pos[0] == 10.0f);                    // newest when past the end
	CHECK(t.At(1000, 500, out) && out.pos[0] == 0.0f);                     // oldest before the start
	t.Record(1105, At(99, 0, 0));                                          // < 12 ms later: dropped
	CHECK(t.LastTime() == 1100);
	t.Record(1090, At(99, 0, 0));                                          // older: dropped
	CHECK(t.LastTime() == 1100);
	// The sender's clock: arrivals jitter, times follow the sender.
	coop::Trail s;
	s.Record(2000, At(0, 0, 0), 50000);
	s.Record(2080, At(1, 0, 0), 50050);  // arrived late: stored at 2050
	CHECK(s.LastTime() == 2050);
	s.Record(2090, At(2, 0, 0), 60000);  // sender clock jumped: anchored again
	CHECK(s.LastTime() == 2090);
	// Rotation interpolation stays a unit quaternion.
	coop::Loc a = At(0, 0, 0), b = At(0, 0, 0), m;
	b.rot[1] = 1, b.rot[3] = 0;
	coop::Lerp(a, b, 0.5f, m);
	const float len = m.rot[0] * m.rot[0] + m.rot[1] * m.rot[1] + m.rot[2] * m.rot[2] + m.rot[3] * m.rot[3];
	CHECK(std::fabs(len - 1.0f) < 0.001f);
}

static void TestFollow() {
	coop::FollowInput in;
	in.spawnedAt = 1;
	// Far behind: snap, then not again within 1 s.
	{
		coop::Follow f;
		in.now = 1000;
		in.cur = At(0, 0, 0);
		in.target = in.before = At(20, 0, 0);
		CHECK(f.Step(in).kind == coop::FollowCmd::Snap);
		in.now = 1500;
		CHECK(f.Step(in).kind == coop::FollowCmd::None);
	}
	// Partner walks 5 m ahead on flat ground: move (run) with a pull; the same goal is not resent.
	{
		coop::Follow f;
		in.now = 10000;
		in.cur = At(0, 0, 0);
		in.target = At(5, 0, 0);
		in.before = At(4.6f, 0, 0);  // 1.6 m/s
		const coop::FollowCmd c = f.Step(in);
		CHECK(c.kind == coop::FollowCmd::Move && c.mode >= 1 && c.pull);
		CHECK(c.goal[0] > 5.0f && c.goal[0] <= 6.0f);  // a little ahead, at most 1 m
		in.now = 10100;
		const coop::FollowCmd again = f.Step(in);
		CHECK(again.kind == coop::FollowCmd::None && again.pull);  // the pull is still carried out
	}
	// Partner stands next to the copy: settle once after 0.7 s.
	{
		coop::Follow f;
		in.cur = At(0, 0, 0);
		in.target = in.before = At(1.5f, 0, 0);
		in.now = 20000;
		CHECK(f.Step(in).kind == coop::FollowCmd::Move);  // walks up first, the stop is not 0.7 s old
		in.now = 20800;
		CHECK(f.Step(in).kind == coop::FollowCmd::Settle);
		in.now = 21000;
		CHECK(f.Step(in).kind == coop::FollowCmd::None);
	}
	// Off screen and 5 m behind: snap (nobody sees it jump).
	{
		coop::Follow f;
		in.now = 30000;
		in.cur = At(0, 0, 0);
		in.target = in.before = At(5, 0, 0);
		in.onScreen = false;
		CHECK(f.Step(in).kind == coop::FollowCmd::Snap);
		in.onScreen = true;
	}
	// A fresh copy the game keeps pulling back (12 m, Jackson dam, or 50 m): abandoned after 3 useless snaps.
	for (float dist : { 50.0f, 12.0f }) {
		coop::Follow f;
		in.spawnedAt = 40000;
		in.cur = At(0, 0, 0);
		in.target = in.before = At(dist, 0, 0);
		bool abandoned = false;
		for (uint64_t t = 40000; t < 50000 && !abandoned; t += 100) {
			in.now = t;
			abandoned = f.Step(in).kind == coop::FollowCmd::Abandon;
		}
		CHECK(abandoned);
	}
	// Pulled back 75 m: given up after the first useless snap (it flew to and fro for 10 s before).
	{
		coop::Follow f;
		in.spawnedAt = 60000;
		in.cur = At(0, 0, 0);
		in.target = in.before = At(75, 0, 0);
		uint64_t at = 0;
		for (uint64_t t = 60000; t < 70000 && !at; t += 100) {
			in.now = t;
			if (f.Step(in).kind == coop::FollowCmd::Abandon) at = t;
		}
		CHECK(at && at - 60000 <= 2500);
	}
}

static void TestLooks() {
	CHECK(looks::HeroName("t1x-joel-costume-02-no-backpack") == "joel");
	CHECK(looks::HeroName("survivor-m-02").empty());
	CHECK(looks::SameSex("survivor-f-01", "ellie") && !looks::SameSex("survivor-m-01", "ellie"));
	CHECK(looks::SpawnerScore("npc-hunter-3", "survivor-m-02", "joel") > looks::SpawnerScore("npc-hunter-3", "survivor-f-02", "joel"));
	CHECK(looks::SpawnerScore("npc-joel", "t1x-joel-costume-01", "joel") == 0);  // story character: clones break saves
	CHECK(looks::SpawnerScore("npc-civ-sweeper-1", "survivor-m-04", "joel") == 1);  // scripted ambient: last resort
	CHECK(looks::SpawnerScore("npc-civ-sweeper-1", "survivor-m-04", "joel") < looks::SpawnerScore("npc-hunter-3", "survivor-f-02", "joel"));
	CHECK(looks::SpawnerScore("npc-clicker-1", "infected-clicker-01", "joel") == 0);
	CHECK(looks::SpawnerScore("igc-hunter-1", "survivor-m-02", "joel") == 0);     // cutscene
	CHECK(looks::SpawnerScore("npc-sleeping-guard", "military-m-01", "joel") == 0);  // posed
	CHECK(looks::SpawnerScore("window-blinds", "window-blinds-a-single-f-wind", "") == 0);
	CHECK(looks::SameLook("t1x-joel-costume-02-no-backpack", "t1x-joel-costume-02-no-ba"));
	CHECK(!looks::SameLook("t1x-joel-costume-02", "t1x-ellie"));
	CHECK(looks::IsHostileArt("marauder-m-01") && looks::IsHostileArt("infected-runner-01"));
	CHECK(!looks::IsHostileArt("survivor-f-02"));
}

int main() {
	TestLobbyCode();
	TestPacket();
	TestAnimWire();
	TestConfig();
	TestTrail();
	TestFollow();
	TestLooks();
	printf(g_fail ? "unittest: %d of %d FAILED\n" : "unittest: all %d passed\n", g_fail ? g_fail : g_checks, g_checks);
	return g_fail ? 1 : 0;
}
