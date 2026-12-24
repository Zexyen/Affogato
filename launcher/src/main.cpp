// The launcher (see app.h). affogato-launcher [--play] [--returned <exit code>]: --play starts the game at once and
// ends when it does (a Steam shortcut, Playnite, a desktop entry), unless an update is out (launcher.ini check_updates) or the game needs a build;
// --returned is how the launcher starts itself again after the game ended in its window (game_host.cpp).
// affogato-launcher --prepare <agbuild setup's arguments> builds with no window, for RecompLauncher (recomplauncher.json).
// --data <folder>, with either: the player's own files go there (config.h).
#include "app.h"
#include "project_env.h"
#include <cstring>

int main(int argc, char** argv)
{
	project_env();
	if (argc > 1 && !std::strcmp(argv[1], "--prepare"))
		return prepare_main(argc, argv);
	App app;
	if (!app.init(argc, argv))
		return 1;
	return app.run();
}
