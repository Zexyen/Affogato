/* The launcher's BuildRunner keeps what agbuild prints after a step's FAILED line as the reason (the Building screen said
 * only "The deps step failed; see build/logs.", and deps writes no log there), and counts the files convert unpacks.
 * Runs a stand-in agbuild (a shell script) from <folder>, an empty folder of its own.
 * Build & run (Linux/macOS):
 *   c++ -std=c++17 -Ilauncher/src tests/build_runner_test.cpp launcher/src/build_runner.cpp launcher/src/config.cpp \
 *     launcher/src/platform.cpp $(pkg-config --cflags --libs sdl3) -o /tmp/build_runner_test && /tmp/build_runner_test "$(mktemp -d)" */
#include "build_runner.h"
#include <SDL3/SDL_timer.h>
#include <cstdio>
#include <filesystem>
#include <fstream>

static bool check(bool ok, const char* what)
{
	std::printf("%s: %s\n", ok ? "ok" : "FAIL", what);
	return ok;
}

int main(int argc, char** argv)
{
	if (argc != 2)
		return 2;
	namespace fs = std::filesystem;
	const std::string repo = argv[1], exe = repo + "/build/agbuild";
	fs::create_directories(repo + "/build");
	std::ofstream(exe) << "#!/bin/sh\n"
		"echo 'runtimes: not downloaded (above), the build goes on'\n"
		"echo '[1/10] deps ...'; echo '  clang 22'; echo '[1/10] deps: ok  0.1s'\n"
		"echo '[3/10] convert ...'; echo '  extracting romfs: [40/120] 1.00 / 3.00 GB'; sleep 1\n"
		"echo '[3/10] convert: FAILED'; echo 'the first line of why'; echo '  and the second'; exit 1\n";
	fs::permissions(exe, fs::perms::owner_all);
	BuildRunner r;
	if (!check(r.start(repo, {}), "the stand-in agbuild starts"))
		return 1;
	bool counted = false;
	while (r.running())
	{
		r.poll();
		counted |= r.current == "convert" && r.compiled == 40 && r.to_compile == 120;
		SDL_Delay(10);
	}
	bool ok = check(r.exit_code == 1 && r.failed == "convert", "the failed step");
	ok &= check(r.reason == "the first line of why and the second", "the reason after FAILED");
	ok &= check(counted, "convert's unpacked files");
	ok &= check(r.runtimes.size() == 1, "the runtimes lines");
	ok &= check(r.done.size() == 1 && r.done[0] == "deps", "the finished step");
	std::puts(ok ? "PASS" : "FAIL");
	return !ok;
}
