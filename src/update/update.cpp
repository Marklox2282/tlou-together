#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>

#include <cstdlib>
#include <fstream>
#include <iterator>

#include "update/signing.hpp"
#include "update/update.hpp"
#include "update/update_key.hpp"
#include "version.hpp"

namespace update {

namespace {

constexpr size_t kMaxDownload = 16u << 20;
// Why the last Get failed, for the log: HTTP status or WinHTTP error (the old log only said "can't
// check", and the friend's cause could not be found).
thread_local DWORD g_lastStatus = 0, g_lastError = 0;

bool Get(const std::wstring& url, signing::Bytes& out, size_t limit) {
	URL_COMPONENTS parts{};
	parts.dwStructSize = sizeof(parts);
	wchar_t host[256]{}, path[2048]{};
	parts.lpszHostName = host;
	parts.dwHostNameLength = ARRAYSIZE(host);
	parts.lpszUrlPath = path;
	parts.dwUrlPathLength = ARRAYSIZE(path);
	g_lastStatus = g_lastError = 0;
	if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts)) {
		g_lastError = GetLastError();
		return false;
	}
	const bool https = parts.nScheme == INTERNET_SCHEME_HTTPS;
	HINTERNET session = WinHttpOpen(L"tlou-together-updater", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
	HINTERNET conn = session ? WinHttpConnect(session, host, parts.nPort, 0) : nullptr;
	HINTERNET req = conn ? WinHttpOpenRequest(conn, L"GET", path, nullptr, nullptr, nullptr, https ? WINHTTP_FLAG_SECURE : 0) : nullptr;
	bool ok = false;
	if (req) {
		// A home server answers at once or not at all: short connect time, longer for the file itself.
		WinHttpSetTimeouts(req, 3000, 3000, 10000, 30000);
		DWORD status = 0, size = sizeof(status);
		if (WinHttpSendRequest(req, nullptr, 0, nullptr, 0, 0, 0) && WinHttpReceiveResponse(req, nullptr) &&
			WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr) &&
			(g_lastStatus = status) == 200) {
			out.clear();
			ok = true;
			for (DWORD avail = 0; ok && WinHttpQueryDataAvailable(req, &avail) && avail;) {
				const size_t at = out.size();
				if (at + avail > limit) {
					ok = false;
					break;
				}
				out.resize(at + avail);
				DWORD read = 0;
				ok = WinHttpReadData(req, out.data() + at, avail, &read) != FALSE;
				out.resize(at + read);
			}
		}
	}
	if (!ok && !g_lastStatus) g_lastError = GetLastError();
	for (HINTERNET h : { req, conn, session })
		if (h) WinHttpCloseHandle(h);
	return ok;
}

}  // namespace

std::wstring BaseUrl(const std::string& server) {
	std::wstring url(server.begin(), server.end());
	if (!url.empty() && url.back() != L'/') url += L'/';
	return url;
}

void CleanupOld(const std::wstring& dllPath) {
	DeleteFileW((dllPath + L".old").c_str());
	DeleteFileW((dllPath + L".new").c_str());
}

Result Run(uint32_t currentVersion, const std::wstring& dllPath, const std::wstring& baseUrl, LogFn log) {
	signing::Bytes text, dll, sig;
	bool got = false;
	for (int attempt = 0; attempt < 2 && !got; ++attempt) {
		if (attempt) Sleep(1000);
		got = Get(baseUrl + L"version.txt", text, 64);
	}
	if (!got) {
		log("update: can't reach the update server %ls (HTTP %lu, error %lu)", baseUrl.c_str(), g_lastStatus, g_lastError);
		return Result::Failed;
	}
	text.push_back(0);
	const uint32_t latest = static_cast<uint32_t>(strtoul(reinterpret_cast<const char*>(text.data()), nullptr, 10));
	if (latest <= currentVersion) {
		log("update: %s is the latest (server has %s)", version::Name(currentVersion).c_str(), version::Name(latest).c_str());
		return Result::UpToDate;
	}
	log("update: %s available (have %s), downloading", version::Name(latest).c_str(), version::Name(currentVersion).c_str());
	if (!Get(baseUrl + L"winmm.dll", dll, kMaxDownload) || !Get(baseUrl + L"winmm.dll.sig", sig, 256)) {
		log("update: download failed (HTTP %lu, error %lu)", g_lastStatus, g_lastError);
		return Result::Failed;
	}
	const signing::Bytes key(std::begin(kUpdatePublicKey), std::end(kUpdatePublicKey));
	if (dll.size() < 2 || dll[0] != 'M' || dll[1] != 'Z' || !signing::Verify(key, dll, latest, sig)) {
		log("update: %s REJECTED - the signature does not match, not installed", version::Name(latest).c_str());
		return Result::Failed;
	}
	const std::wstring fresh = dllPath + L".new", old = dllPath + L".old";
	{
		std::ofstream f(fresh, std::ios::binary);
		f.write(reinterpret_cast<const char*>(dll.data()), static_cast<std::streamsize>(dll.size()));
		if (!f) {
			log("update: can't write %ls", fresh.c_str());
			return Result::Failed;
		}
	}
	if (!MoveFileExW(dllPath.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) {
		log("update: can't move the running mod aside (error %lu)", GetLastError());
		DeleteFileW(fresh.c_str());
		return Result::Failed;
	}
	if (!MoveFileExW(fresh.c_str(), dllPath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
		log("update: can't put %s in place (error %lu), keeping the current version", version::Name(latest).c_str(), GetLastError());
		MoveFileExW(old.c_str(), dllPath.c_str(), MOVEFILE_REPLACE_EXISTING);
		return Result::Failed;
	}
	log("update: %s installed", version::Name(latest).c_str());
	return Result::Installed;
}

}  // namespace update
