// Two mods on one PC over UDP (127.0.0.1): handshake, states, version mismatch, old mods, timeout,
// a partner restarting. Prints "netsim: all passed" and exits 0 when everything passed.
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

// A raw UDP socket on `port` that sends to `peerPort` (an "other" mod or a restarted partner).
struct Raw {
	SOCKET s = INVALID_SOCKET;
	sockaddr_in to{};
	Raw(uint16_t port, uint16_t peerPort) {
		s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		sockaddr_in local{};
		local.sin_family = AF_INET;
		local.sin_port = htons(port);
		CHECK(bind(s, reinterpret_cast<sockaddr*>(&local), sizeof(local)) == 0);
		to.sin_family = AF_INET;
		inet_pton(AF_INET, "127.0.0.1", &to.sin_addr);
		to.sin_port = htons(peerPort);
	}
	~Raw() { closesocket(s); }
	void Send(const void* p, int len) { sendto(s, static_cast<const char*>(p), len, 0, reinterpret_cast<sockaddr*>(&to), sizeof(to)); }
};

#include "locator.hpp"
#include "version.hpp"
int main() {
	WSADATA wsa;
	WSAStartup(MAKEWORD(2, 2), &wsa);  // the raw sockets below outlive the links' own startup/cleanup
	uint64_t now = 100000;
	std::vector<Packet> inA, inB;
	{
		Link a(version::kCode), b(version::kCode);
		CHECK(a.Start(Cfg("Alice", 47001, 47002), now));
		CHECK(b.Start(Cfg("Bob", 47002, 47001), now));
		CHECK(Pump(a, b, now, 5000, inA, inB, [&] { return a.Connected() && b.Connected(); }));
		CHECK(a.PeerName() == "Bob");
		CHECK(b.PeerName() == "Alice");
		CHECK(a.Host() != b.Host());  // exactly one leads
		CHECK(a.Host());              // smaller port

		// A state arrives with the chapter and the hero.
		Packet st;
		st.type = kState;
		st.flags = kFlagInLevel | kFlagCutscene;
		SetText(st, "joel");
		a.SetChapter(0x11, 0x22);
		a.Send(st);
		CHECK(Pump(a, b, now, 2000, inA, inB, [&] { for (auto& p : inB) if (p.type == kState) return true; return false; }));
		bool saw = false;
		for (auto& p : inB)
			if (p.type == kState) {
				saw = true;
				CHECK(p.flags == (kFlagInLevel | kFlagCutscene));
				CHECK(GetText(p) == "joel");
				CHECK(p.chapterNode == 0x11 && p.chapterTask == 0x22);
			}
		CHECK(saw);
        // Exercise the full path from peer position through UDP to a camera-relative HUD label.
        inB.clear();
        sync4::Frame local{0x11,0x22,"joel",true,false,true,{}};
        auto remote=local;
        remote.point={3,0,4};
        remote.rotation={0,1,0,0};
        a.Send(sync4::encode(remote));
        CHECK(Pump(a,b,now,2000,inA,inB,[&] {
            for(auto& p:inB) if(p.type==kState) return true;
            return false;
        }));
        sync4::Track track;
        for(auto& p:inB) if(p.type==kState) track.accept(sync4::decode(p),now);
        auto view=track.sample(local,now);
        CHECK(view.rotation==remote.rotation);
        locator::Target target{view.mode,local.point,view.pos,false,now};
        CHECK(locator::label(target,{0,0,0,1},false,now)=="Partner  5.0 m  ahead right");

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
		// Different mod versions never connect, and each side learns the other version.
		Link a(30000), b(30001);
		inA.clear(), inB.clear();
		CHECK(a.Start(Cfg("A", 47011, 47012), now));
		CHECK(b.Start(Cfg("B", 47012, 47011), now));
		Pump(a, b, now, 3000, inA, inB, [] { return false; });
		CHECK(!a.Connected() && !b.Connected());
		CHECK(a.PeerOtherVersion(now) == 30001);
		CHECK(b.PeerOtherVersion(now) == 30000);
	}
	{
		// Packets of the older mods are recognised as another version, never parsed.
		bool other = false;
		uint8_t old[128]{};
		memcpy(old, &kMagicV2, 4);
		old[4] = 5;
		CHECK(!Valid(old, sizeof(old), &other) && other);
		memcpy(old, &kMagicOld, 4);
		CHECK(!Valid(old, 96, &other) && other);
		Packet p;
		CHECK(Valid(&p, sizeof(p), &other) && !other);
		CHECK(!Valid("hello", 5, &other) && !other);
	}
	{
		// Silence for 15 s: lost, searching again.
		Link a(version::kCode), b(version::kCode);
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
		// Partner restarts without kBye (crash) before the 15 s timeout: state seq=1 is accepted again.
		Link b(30000);
		CHECK(b.Start(Cfg("B", 47032, 47031), now));
		Raw raw(47031, 47032);
		Packet h1;
		h1.type = kHello;
		h1.modVersion = 30000;
		h1.seq = 111;
		SetText(h1, "A1");
		raw.Send(&h1, sizeof(h1));
		for (int i = 0; i < 10 && !b.Connected(); ++i) {
			now += 10;
			b.Tick(now);
			Sleep(1);
		}
		CHECK(b.Connected());
		auto receiveState = [&](float x) {
			for (int i = 0; i < 10; ++i) {
				now += 10;
				for (auto& p : b.Tick(now))
					if (p.type == kState) return p.pos[0] == x;
				Sleep(1);
			}
			return false;
		};
		Packet s20;
		s20.type = kState;
		s20.modVersion = 30000;
		s20.seq = 20; s20.aux = 111;
		s20.pos[0] = 2.0f;
		raw.Send(&s20, sizeof(s20));
		CHECK(receiveState(2.0f));
		// An older state after a newer one is dropped.
		Packet s19 = s20;
		s19.seq = 19;
		s19.pos[0] = 9.0f;
		raw.Send(&s19, sizeof(s19));
		CHECK(!receiveState(9.0f));
		// Restarted partner: new session token in kHello, then seq = 1.
		Packet h2 = h1;
		h2.seq = 222;
		raw.Send(&h2, sizeof(h2));
		now += 10;
		b.Tick(now);
		Packet s1 = s20;
		raw.Send(&h1, sizeof(h1)); // delayed greeting
		raw.Send(&s20, sizeof(s20)); // delayed pre-restart state
		s1.seq = 1; s1.aux = 222;
		s1.pos[0] = 3.0f;
		raw.Send(&s1, sizeof(s1));
		CHECK(receiveState(3.0f));
		b.Stop();
	}
	WSACleanup();
	printf(g_fail ? "netsim: %d FAILED\n" : "netsim: all passed\n", g_fail);
	return g_fail ? 1 : 0;
}
