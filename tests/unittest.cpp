// Tests for the code that does not need the game. Prints "unittest: N passed, M failed".
#include <cctype>
#include <cstdio>
#include <string>

#include "config.hpp"
#include "game/hero.hpp"
#include "net/protocol.hpp"
#include "update/signing.hpp"
#include "version.hpp"

namespace {
int g_pass = 0, g_fail = 0;

void Check(bool ok, const char* what, int line) {
	if (ok) ++g_pass;
	else {
		++g_fail;
		printf("FAIL line %d: %s\n", line, what);
	}
}
#define CHECK(x) Check((x), #x, __LINE__)
}  // namespace

int main() {
	// hero names from arts
	CHECK(hero::FromArt("t1x-joel-costume-02-no-backpack") == "joel");
	CHECK(hero::FromArt("t1x-ellie-costume-winter") == "ellie");
	CHECK(hero::FromArt("t1x-sarah-costume-01") == "sarah");
	CHECK(hero::FromArt("t1x-tool-clump-cleaning-rod").empty());
	CHECK(hero::FromArt("survivor-m-04").empty());
	CHECK(hero::FromArt("").empty());
	CHECK(hero::IsPlayable("joel") && hero::IsPlayable("ellie") && hero::IsPlayable("sarah"));
	CHECK(!hero::IsPlayable("tess") && !hero::IsPlayable(""));

	// config
	CHECK(ParseConfig("name=Mark\n").name == "Mark");
	CHECK(ParseConfig("; name=x\nname =  Meows \r\n").name == "Meows");
	CHECK(ParseConfig("").name.empty());

	// lobby codes: round trip, look-alike letters, garbage
	{
		const net::LobbyKey k{ 0x0186000012345678ull, 0xABCDE };
		const std::string code = net::LobbyCode(k);
		CHECK(code.size() == 13 && code[4] == '-' && code[8] == '-');
		const net::LobbyKey back = net::LobbyFromCode(code);
		CHECK(back.lobby == k.lobby && back.secret == k.secret);
		std::string lower = code;
		for (char& c : lower) c = static_cast<char>(tolower(c));
		CHECK(net::LobbyFromCode("  " + lower + "\r\n").lobby == k.lobby);
		CHECK(net::LobbyFromCode("hello").lobby == 0);
		CHECK(net::LobbyFromCode("").lobby == 0);
		CHECK(net::LobbyCode({ 0x1100000012345678ull, 1 }).empty());  // not a Steam lobby id
		CHECK(net::Admit(5, 5, false) && net::Admit(5, 1, true) && !net::Admit(5, 1, false) && !net::Admit(0, 0, false));
	}

	// update signatures: valid only for the same file and the same version number
	{
		signing::Bytes priv, pub, sig;
		const signing::Bytes file = { 'M', 'Z', 1, 2, 3 };
		CHECK(signing::GenerateKey(priv, pub));
		CHECK(signing::Sign(priv, file, 30001, sig));
		CHECK(signing::Verify(pub, file, 30001, sig));
		CHECK(!signing::Verify(pub, file, 30002, sig));  // an older signed build can't pose as a newer one
		signing::Bytes changed = file;
		changed[4] ^= 1;
		CHECK(!signing::Verify(pub, changed, 30001, sig));
		sig[0] ^= 1;
		CHECK(!signing::Verify(pub, file, 30001, sig));
	}

	// version
	CHECK(version::Name(30102).rfind("3.1.2", 0) == 0);

	printf("unittest: %d passed, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
