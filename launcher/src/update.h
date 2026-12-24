// Updates a release in place from the latest GitHub release: checked at start, installed when the player asks. The
// archive is downloaded with the system's curl, checked against the SHA-256 digest GitHub lists for it (agbuild sha256) and unpacked
// with the system's tar (Windows 10 and 11 ship curl and tar). Its files are then moved over this folder's, keeping
// config/; the files they replace go to build/update and are deleted at the next start. The build then redoes the
// steps the new sources feed (tools/agbuild/src/setup.rs REDO_ON_UPDATE).
#pragma once
#include "config.h"
#include <string>

namespace update {

enum class State { none, checking, available, working, failed, done };   // checking: check() has not heard from GitHub yet

// config/launcher.ini check_updates (on unless it says off)
bool enabled(const Paths& paths);
// in the background (State::checking until GitHub answers, at most 20 s); only in a release build (AG_VERSION vX.Y.Z),
// with check_updates on and not under RecompLauncher
void check(const Paths& paths);
// the player turned the checks off: a check under way or an offered release is dropped (not an install)
void cancel();
// downloads and installs the release check() found, in the background
void start(const Paths& paths);
// where it is: the release's tag, and a line for the screen
State state(std::string& tag, std::string& message);
// starts this program again (the new one); on Windows it waits for it, so whatever started this launcher sees it run on
void restart(const Paths& paths);

}
