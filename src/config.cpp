#include "config.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

constexpr const char* kDefault =
	"; tlou-together settings. Lines starting with ; are comments.\n"
	"; name = shown to your partner; empty = your Steam name.\n"
	"; peer_ip = empty: connect through Steam (lobby or F8). An IP: direct UDP on a LAN.\n"
	"; port, peer_port = UDP ports for peer_ip mode.\n"
    "; F7: partner locator. F9: offline trail. F6: disconnect. Updates disabled.\n"
    "name=\npeer_ip=\nport=7777\npeer_port=7777\n";

std::string Trim(std::string s) {
	while (!s.empty() && strchr(" \t\r\n", s.back())) s.pop_back();
	size_t i = 0;
	while (i < s.size() && strchr(" \t", s[i])) ++i;
	return s.substr(i);
}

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
