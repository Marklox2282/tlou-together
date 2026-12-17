// Manual check of the updater against a running tools/update_server.py:
//   updatetest <base url> <dll path>   -> prints the result (0 up to date, 1 installed, 2 failed)
#include <cstdarg>
#include <cstdio>
#include <string>

#include "update/update.hpp"
#include "version.hpp"

static void Print(const char* fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	printf("\n");
}

int main(int argc, char** argv) {
	if (argc != 3) return 2;
	const std::string dll = argv[2];
	const auto r = update::Run(version::kCode, std::wstring(dll.begin(), dll.end()), update::BaseUrl(argv[1]), Print);
	printf("result %d\n", static_cast<int>(r));
	return static_cast<int>(r);
}
