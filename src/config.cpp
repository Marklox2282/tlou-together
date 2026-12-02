#include "config.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

constexpr const char* kDefault =
	"; tlou-coop settings. Lines starting with ; are comments.\n"
	"; name       = shown to your partner; empty = your Steam name.\n"
	"; peer_ip    = empty: connect through Steam (lobby or F8). An IP: direct UDP on a LAN.\n"
	"; port, peer_port = UDP ports for peer_ip mode.\n"
	"; shared_death = on: when your partner dies you reload your checkpoint too.\n"
	"; enemies_see_partner = on: enemies attack your partner's character as well.\n"
	"; partner_outline = on: your partner is outlined through walls when more than 12 m away.\n"
	"; follow_chapter = on: the guest loads the host's chapter when they are in different chapters.\n"
	"; auto_update = on: at game start download a newer signed version of the mod.\n"
	"; puppet_mode = on: the copy has no walking of its own and is placed exactly at your partner every frame (F11 toggles).\n"
	"; simulate_empty = on: test mode - the mod pretends the level has no NPC to copy (try F9 there).\n"
	"name=\npeer_ip=\nport=7777\npeer_port=7777\nshared_death=on\nenemies_see_partner=on\npartner_outline=on\nfollow_chapter=on\nauto_update=on\nsimulate_empty=off\npuppet_mode=off\n";

std::string Trim(std::string s) {
	while (!s.empty() && strchr(" \t\r\n", s.back())) s.pop_back();
	size_t i = 0;
	while (i < s.size() && strchr(" \t", s[i])) ++i;
	return s.substr(i);
}

bool On(const std::string& v) { return v != "off" && v != "0" && v != "false" && v != "no"; }

}  // namespace

Config ParseConfig(const std::string& text) {
	Config c;
	size_t start = 0;
	while (start < text.size()) {
		size_t end = text.find('\n', start);
		if (end == std::string::npos) end = text.size();
		const std::string line = text.substr(start, end - start);
		start = end + 1;
		const size_t eq = line.find('=');
		if (line.empty() || line[0] == ';' || line[0] == '#' || eq == std::string::npos) continue;
		const std::string key = Trim(line.substr(0, eq)), value = Trim(line.substr(eq + 1));
		if (key == "name") c.name = value;
		else if (key == "peer_ip") c.peerIp = value;
		else if (key == "port") c.port = static_cast<uint16_t>(atoi(value.c_str()));
		else if (key == "peer_port") c.peerPort = static_cast<uint16_t>(atoi(value.c_str()));
		else if (key == "shared_death") c.sharedDeath = On(value);
		else if (key == "enemies_see_partner") c.enemiesSeePartner = On(value);
		else if (key == "partner_outline") c.partnerOutline = On(value);
		else if (key == "follow_chapter") c.followChapter = On(value);
		else if (key == "puppet_mode") c.puppetMode = On(value);
		else if (key == "simulate_empty") c.simulateEmpty = On(value);
		else if (key == "auto_update") c.autoUpdate = On(value);
	}
	return c;
}

Config LoadConfig(const std::wstring& path) {
	if (path.empty()) return {};
	FILE* f = nullptr;
	if (_wfopen_s(&f, path.c_str(), L"rb") || !f) {
		if (!_wfopen_s(&f, path.c_str(), L"wb") && f) {
			fputs(kDefault, f);
			fclose(f);
		}
		return ParseConfig(kDefault);
	}
	std::string text;
	char buf[1024];
	for (size_t n; (n = fread(buf, 1, sizeof(buf), f)) > 0;) text.append(buf, n);
	fclose(f);
	return ParseConfig(text);
}
