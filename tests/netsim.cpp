// Two mods on one PC over UDP (127.0.0.1): handshake, poses, reliable events, version mismatch,
// timeout. Exit code 0 = all passed.
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <cstdio>
#include <cstring>

#include "net/link.hpp"

using namespace net;

static int g_fail = 0;
#define CHECK(c)                                                         \
	do {                                                                 \
		if (!(c)) {                                                      \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);          \
			++g_fail;                                                    \
		}                                                                \
	} while (0)

static LinkConfig Cfg(const char* name, uint16_t port, uint16_t peer) {
	LinkConfig c;
	c.name = name;
	c.peerIp = "127.0.0.1";
	c.port = port;
	c.peerPort = peer;
	return c;
}

// Runs both links for up to ms, stopping when done() says so.
template <typename Done>
static bool Pump(Link& a, Link& b, uint64_t& now, int ms, std::vector<Packet>& inA, std::vector<Packet>& inB, Done done) {
	for (int t = 0; t < ms; t += 10) {
		now += 10;
		for (auto& p : a.Tick(now)) inA.push_back(p);
		for (auto& p : b.Tick(now)) inB.push_back(p);
		if (done()) return true;
		Sleep(1);
	}
	return false;
}

int main() {
	uint64_t now = 100000;
	std::vector<Packet> inA, inB;
	{
		Link a(10000), b(10000);
		CHECK(a.Start(Cfg("Alice", 47001, 47002), now));
		CHECK(b.Start(Cfg("Bob", 47002, 47001), now));
		CHECK(Pump(a, b, now, 5000, inA, inB, [&] { return a.Connected() && b.Connected(); }));
		CHECK(a.PeerName() == "Bob");
		CHECK(b.PeerName() == "Alice");
		CHECK(a.Host() != b.Host());  // exactly one leads
		CHECK(a.Host());              // smaller port

		// Poses arrive, an older one after a newer one is dropped.
		Packet pose;
		pose.type = kPose;
		pose.pos[0] = 1.5f;
		pose.flags = kFlagCrouch;
		SetText(pose, "t1x-joel-costume-02-no-backpack");
		a.SetChapter(0x11, 0x22);
		a.Send(pose);
		CHECK(Pump(a, b, now, 2000, inA, inB, [&] { for (auto& p : inB) if (p.type == kPose) return true; return false; }));
		bool sawPose = false;
		for (auto& p : inB)
			if (p.type == kPose) {
				sawPose = true;
				CHECK(p.pos[0] == 1.5f);
				CHECK(p.flags & kFlagCrouch);
				CHECK(GetText(p) == "t1x-joel-costume-02-no-backpack");  // 31 chars: the old 23-char cut is gone
				CHECK(p.chapterNode == 0x11 && p.chapterTask == 0x22);
			}
		CHECK(sawPose);

		// Reliable-type events go through (UDP has no reliability, but on loopback they arrive).
		inB.clear();
		Packet hit;
		hit.type = kEnemy;
		hit.target = 0xABCDEF;
		hit.value = 12.5f;
		a.Send(hit, true);
		Packet door;
		door.type = kDoor;
		door.target = 0x123456;
		a.Send(door, true);
		CHECK(Pump(a, b, now, 2000, inA, inB, [&] { return inB.size() >= 2; }));
		CHECK(inB.size() >= 2 && inB[0].type == kEnemy && inB[0].target == 0xABCDEF && inB[0].value == 12.5f);
		CHECK(inB.size() >= 2 && inB[1].type == kDoor && inB[1].target == 0x123456);

		// An animation list (variable size) arrives whole; the newest one wins.
		{
			std::vector<uint32_t> list = { 0x20003, 2, 0x70007, 0xD7A10667, 0x11, 0x22, 0, 0, 5, 0x2000D, 1,
				0x60008, 0, 1, 0, 1, 0, 0x20004, 0 };
			list.resize(19);
			a.SendAnim(list.data(), 19, 7);
			list[3] = 0xBEEF;
			a.SendAnim(list.data(), 19, 8);
			std::vector<uint32_t> got;
			uint32_t ms = 0;
			CHECK(Pump(a, b, now, 2000, inA, inB, [&] { return b.TakeAnim(got, ms) && ms == 8; }));
			CHECK(got.size() == 19 && got[3] == 0xBEEF && AnimWireValid(got.data(), 19));
		}

		// Ping gets measured.
		Pump(a, b, now, 3500, inA, inB, [&] { return a.Ping() >= 0; });
		CHECK(a.Ping() >= 0);

		// Bye: b goes back to searching at once.
		a.Stop();
		Pump(a, b, now, 2000, inA, inB, [&] { return !b.Connected(); });
		CHECK(!b.Connected());
		b.Stop();
	}
	{
		// Different mod versions never connect, and the newer side learns the other version.
		Link a(10000), b(10001);
		inA.clear(), inB.clear();
		CHECK(a.Start(Cfg("A", 47011, 47012), now));
		CHECK(b.Start(Cfg("B", 47012, 47011), now));
		Pump(a, b, now, 3000, inA, inB, [] { return false; });
		CHECK(!a.Connected() && !b.Connected());
		CHECK(a.PeerOtherVersion(now) == 10001);
		CHECK(b.PeerOtherVersion(now) == 10000);
	}
	{
		// Silence for 15 s: lost, searching again.
		Link a(10000), b(10000);
		inA.clear(), inB.clear();
		CHECK(a.Start(Cfg("A", 47021, 47022), now));
		CHECK(b.Start(Cfg("B", 47022, 47021), now));
		CHECK(Pump(a, b, now, 5000, inA, inB, [&] { return a.Connected() && b.Connected(); }));
		for (int i = 0; i < 1700; ++i) {  // b stops ticking: no answers, no bye
			now += 10;
			a.Tick(now);
		}
		CHECK(a.GetState() == State::Searching);
	}
	{
		// Peer restarts without kBye (crash) before 15 s timeout: pose seq=1 is accepted again.
		Link b(10000);
		CHECK(b.Start(Cfg("B", 47032, 47031), now));
		SOCKET raw = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		sockaddr_in local{};
		local.sin_family = AF_INET;
		local.sin_port = htons(47031);
		CHECK(bind(raw, reinterpret_cast<sockaddr*>(&local), sizeof(local)) == 0);
		sockaddr_in to{};
		to.sin_family = AF_INET;
		inet_pton(AF_INET, "127.0.0.1", &to.sin_addr);
		to.sin_port = htons(47032);
		auto sendRaw = [&](const Packet& p) {
			sendto(raw, reinterpret_cast<const char*>(&p), sizeof(p), 0, reinterpret_cast<sockaddr*>(&to), sizeof(to));
		};
		Packet h1;
		h1.type = kHello;
		h1.modVersion = 10000;
		h1.seq = 111;
		SetText(h1, "A1");
		sendRaw(h1);
		for (int i = 0; i < 10 && !b.Connected(); ++i) {
			now += 10;
			b.Tick(now);
			Sleep(1);
		}
		CHECK(b.Connected());
		Packet p20;
		p20.type = kPose;
		p20.modVersion = 10000;
		p20.seq = 20;
		p20.pos[0] = 2.0f;
		sendRaw(p20);
		std::vector<Packet> got;
		for (int i = 0; i < 10 && got.empty(); ++i) {
			now += 10;
			for (auto& p : b.Tick(now)) if (p.type == kPose) got.push_back(p);
			Sleep(1);
		}
		CHECK(got.size() == 1 && got[0].pos[0] == 2.0f);
		// Restarted peer: new session token in kHello, then kPose with seq = 1.
		Packet h2 = h1;
		h2.seq = 222;
		sendRaw(h2);
		now += 10;
		b.Tick(now);
		Packet p1 = p20;
		p1.seq = 1;
		p1.pos[0] = 3.0f;
		sendRaw(p1);
		got.clear();
		for (int i = 0; i < 10 && got.empty(); ++i) {
			now += 10;
			for (auto& p : b.Tick(now)) if (p.type == kPose) got.push_back(p);
			Sleep(1);
		}
		CHECK(got.size() == 1 && got[0].pos[0] == 3.0f);
		closesocket(raw);
		b.Stop();
	}
	printf(g_fail ? "netsim: %d FAILED\n" : "netsim: all passed\n", g_fail);
	return g_fail ? 1 : 0;
}
