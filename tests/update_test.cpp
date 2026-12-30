/* The updater has to take a good download when something else is printed before its checksum (Steam's overlay makes ld.so do
 * that, Hotel Luigi #277), and still refuse a damaged one. Runs a stand-in curl and agbuild (shell scripts) from <folder>,
 * an empty folder of its own.
 * Build & run (Linux/macOS):
 *   c++ -std=c++17 -DAG_SHARED_DIR='""' -DAG_UI_DIR='""' -Ilauncher/src -Iruntime -Igames/standin/runtime \
 *     tests/update_test.cpp launcher/src/config.cpp launcher/src/platform.cpp $(pkg-config --cflags --libs sdl3) \
 *     -o /tmp/update_test && /tmp/update_test "$(mktemp -d)" */
#include "project_names.h"
#undef PROJECT_REPO
#define PROJECT_REPO "a/b"    // the stand-in game has none, and then the updater never looks
#define AG_VERSION "v0.0.1"
#include "../launcher/src/update.cpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <thread>

namespace fs = std::filesystem;

static void script(const std::string& file, const std::string& text)
{
	std::ofstream(file) << "#!/bin/sh\n" << text;
	fs::permissions(file, fs::perms::owner_all);
}

static update::State wait_while(update::State busy, std::string& message)
{
	std::string tag;
	update::State st;
	for (int i = 0; (st = update::state(tag, message)) == busy && i < 1000; i++)
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	return st;
}

int main(int argc, char** argv)
{
	if (argc != 2)
		return 2;
	const std::string dir = argv[1], good(64, 'a'), bad(64, 'b');
	Paths paths;
	paths.repo = dir + "/repo";
	paths.build = paths.repo + "/build";
	paths.config = paths.repo + "/config";
	fs::create_directories(paths.build);
	fs::create_directories(paths.config);
	fs::create_directories(dir + "/bin");
	fs::create_directories(dir + "/release/game");
	std::ofstream(dir + "/release/game/new.txt") << "new";
	std::string json = "{\"tag_name\":\"v0.0.2\"";
	for (const char* os : {"-linux-x86_64.tar.gz", "-linux-aarch64.tar.gz", "-macos-arm64.tar.gz"})
		json += ",\"digest\":\"sha256:" + good + "\",\"browser_download_url\":\"https://x/game" + os + "\"";
	std::ofstream(dir + "/latest.json") << json << "}";
	script(dir + "/bin/curl", "while [ $# -gt 0 ]; do [ \"$1\" = -o ] && exec tar -czf \"$2\" -C '" + dir + "/release' game; shift; done\n"
		"cat '" + dir + "/latest.json'\n");
	setenv("PATH", (dir + "/bin:" + std::getenv("PATH")).c_str(), 1);
	unsetenv("RECOMPLAUNCHER");
	const std::string noise = "echo \"ERROR: ld.so: object 'gameoverlayrenderer.so' from LD_PRELOAD cannot be preloaded: ignored.\" >&2\n";

	std::string message;
	update::check(paths);
	bool ok = wait_while(update::State::checking, message) == update::State::available;
	std::printf("%s: the update is offered\n", ok ? "ok" : "FAIL");
	script(paths.build + "/agbuild", noise + "echo " + bad + "\n");
	update::start(paths);
	bool refused = wait_while(update::State::working, message) == update::State::failed && message.find("checksum mismatch") != std::string::npos;
	std::printf("%s: another checksum is refused: %s\n", refused ? "ok" : "FAIL", message.c_str());
	script(paths.build + "/agbuild", noise + "echo " + good + "\n");
	update::start(paths);
	bool taken = wait_while(update::State::working, message) == update::State::done && fs::exists(paths.repo + "/new.txt");
	std::printf("%s: the right one after ld.so's line is installed %s\n", taken ? "ok" : "FAIL", message.c_str());
	ok = ok && refused && taken;
	std::puts(ok ? "PASS" : "FAIL");
	return !ok;
}
