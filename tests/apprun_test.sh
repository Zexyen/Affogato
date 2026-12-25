#!/bin/sh
# launcher/linux/AppRun.in: where an AppImage run as one file plays from, and that a player's files there are kept.
set -e
cd "$(dirname "$0")/.."
t="$(mktemp -d)"
trap 'rm -rf "$t"' EXIT
app() {      # an AppDir with this PROJECT_APPIMAGE_DIR
	mkdir -p "$t/app/build" "$t/app/config"
	sed -e 's/@AG_NAME@/My Game/g; s/@AG_APPIMAGE_NAME@/MyGame/g; s/@AG_LAUNCHER@/my-game/g' -e "s/@AG_APPIMAGE_DIR@/$1/" launcher/linux/AppRun.in > "$t/app/AppRun"
	printf '#!/bin/sh\necho "$0 $*"\n' > "$t/app/build/my-game"
	echo new > "$t/app/config/a.ini"; echo new > "$t/app/config/b.ini"
	chmod +x "$t/app/AppRun" "$t/app/build/my-game"
}
run() { XDG_DATA_HOME="$t/share" APPIMAGE="$t/dl/x.AppImage" "$t/app/AppRun" --play; }
mkdir -p "$t/dl" "$t/share"
app ""
[ "$(run)" = "$t/dl/MyGame/build/my-game --play" ]      # beside the AppImage
[ "$(APPIMAGE= "$t/app/AppRun")" = "$t/app/build/my-game " ]      # unpacked: in place
app my-game
mkdir -p "$t/share/my-game/build/userdata" "$t/share/my-game/config"
echo save > "$t/share/my-game/build/userdata/s"; echo mine > "$t/share/my-game/config/a.ini"
[ "$(run)" = "$t/share/my-game/build/my-game --play" ]      # into the older version's folder
[ "$(cat "$t/share/my-game/build/userdata/s" "$t/share/my-game/config/a.ini" "$t/share/my-game/config/b.ini" | tr '\n' ' ')" = "save mine new " ]
[ ! -e "$t/share/my-game.part" ] && [ ! -e "$t/share/my-game/launcher.new" ]
rm -rf "$t/share/my-game"
[ "$(run)" = "$t/share/my-game/build/my-game --play" ]      # a first install
echo "apprun_test: ok"
