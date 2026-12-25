# The launcher. Builds the game from the player's dump (agbuild setup) and plays it in the same window
# (build/libaffogato.so). SDL3 + RmlUi on SDL's GPU API; Linux, Windows (llvm-mingw) and macOS (the game runs as
# build/<slug>-game there, as on Windows).
#
#     cmake -S launcher -B build/launcher -G Ninja -DCMAKE_BUILD_TYPE=Release        (a project: -S affogato/launcher)
#     cmake --build build/launcher                      -> build/<slug>-launcher (Windows: build/<slug>-launcher.exe, and
#                                                          <slug>-launcher.exe at the top, which starts it)
#
# The names come from the game's project.h. games/<slug>/launcher may hold the game's own look, each part optional:
#     ui/launcher.rml (and what it uses)    the screens, in place of the shared ui/
#     launcher_art.h                        pictures they draw by name (src/ui_render.cpp, game_picture)
#     launcher_app.h                        what they do beyond the shared screens (src/app.cpp, GameApp)
#     launcher.ico                          the Windows programs' icon
#
# Needs the system's SDL3 (3.2 or newer) and FreeType. RmlUi is fetched at the pinned tag below, or taken from
# -DRMLUI_SOURCE_DIR=<folder> (an RmlUi checkout of that tag) when there is no network.
cmake_minimum_required(VERSION 3.20)
project(affogato_launcher LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE Release)
endif()

find_package(SDL3 REQUIRED CONFIG)
find_package(Freetype REQUIRED)

set(RMLUI_TAG 6.3)
set(RMLUI_SOURCE_DIR "" CACHE PATH "An RmlUi ${RMLUI_TAG} checkout to use instead of fetching it")
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(RMLUI_SAMPLES OFF CACHE BOOL "" FORCE)
set(RMLUI_FONT_ENGINE freetype CACHE STRING "" FORCE)
set(RMLUI_PRECOMPILED_HEADERS OFF CACHE BOOL "" FORCE)
include(FetchContent)

# The game this launcher is for, found as tools/agbuild/build.rs finds it: games/<slug> of the project whose affogato/
# folder this checkout is, else the stand-in
get_filename_component(AG_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." REALPATH)
get_filename_component(AG_PARENT "${AG_ROOT}/.." REALPATH)
get_filename_component(AG_FOLDER "${AG_ROOT}" NAME)
set(AG_PROJECT "${AG_ROOT}")
set(AG_GAME "${AG_ROOT}/games/standin")
set(AG_SHARED_DIR "")
if(AG_FOLDER STREQUAL "affogato" AND IS_DIRECTORY "${AG_PARENT}/games")
	file(GLOB AG_FOUND "${AG_PARENT}/games/*/runtime/project.h")
	list(LENGTH AG_FOUND AG_COUNT)
	if(NOT AG_COUNT EQUAL 1)
		message(FATAL_ERROR "${AG_PARENT}/games: one folder with a runtime/project.h is needed, found ${AG_COUNT}: ${AG_FOUND}")
	endif()
	get_filename_component(AG_GAME "${AG_FOUND}/../.." ABSOLUTE)
	set(AG_PROJECT "${AG_PARENT}")
	set(AG_SHARED_DIR "affogato/")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${AG_GAME}/runtime/project.h")
foreach(k NAME SLUG)
	file(STRINGS "${AG_GAME}/runtime/project.h" AG_LINE REGEX "^#define PROJECT_${k} \"")
	if(NOT AG_LINE MATCHES "\"([^\"]+)\"")
		message(FATAL_ERROR "${AG_GAME}/runtime/project.h: no PROJECT_${k}")
	endif()
	set(AG_${k} "${CMAKE_MATCH_1}")
endforeach()
set(AG_LAUNCHER "${AG_SLUG}-launcher")    # runtime/project_names.h has the same default
file(STRINGS "${AG_GAME}/runtime/project.h" AG_LINE REGEX "^#define PROJECT_LAUNCHER \"")
if(AG_LINE MATCHES "\"([^\"]+)\"")
	set(AG_LAUNCHER "${CMAKE_MATCH_1}")
endif()
set(AG_APPIMAGE_DIR "")    # linux/AppRun.in
file(STRINGS "${AG_GAME}/runtime/project.h" AG_LINE REGEX "^#define PROJECT_APPIMAGE_DIR \"")
if(AG_LINE MATCHES "\"([^\"]+)\"")
	set(AG_APPIMAGE_DIR "${CMAKE_MATCH_1}")
endif()
set(AG_APPIMAGE_NAME "${AG_NAME}")
file(STRINGS "${AG_GAME}/runtime/project.h" AG_LINE REGEX "^#define PROJECT_APPIMAGE_NAME \"")
if(AG_LINE MATCHES "\"([^\"]+)\"")
	set(AG_APPIMAGE_NAME "${CMAKE_MATCH_1}")
endif()
# the screens and the icon: the game's own, else the shared ones
set(AG_UI "${CMAKE_CURRENT_SOURCE_DIR}/ui")
if(EXISTS "${AG_GAME}/launcher/ui/launcher.rml")
	set(AG_UI "${AG_GAME}/launcher/ui")
endif()
file(RELATIVE_PATH AG_UI_DIR "${AG_PROJECT}" "${AG_UI}")
set(AG_ICO "${CMAKE_CURRENT_SOURCE_DIR}/win32/launcher.ico")
if(EXISTS "${AG_GAME}/launcher/launcher.ico")
	set(AG_ICO "${AG_GAME}/launcher/launcher.ico")
endif()

if(RMLUI_SOURCE_DIR)
	FetchContent_Declare(rmlui SOURCE_DIR "${RMLUI_SOURCE_DIR}")
else()
	FetchContent_Declare(rmlui GIT_REPOSITORY https://github.com/mikke89/RmlUi.git GIT_TAG ${RMLUI_TAG} GIT_SHALLOW TRUE)
endif()
FetchContent_MakeAvailable(rmlui)
set(RMLUI_BACKENDS "${rmlui_SOURCE_DIR}/Backends")

add_executable(launcher
	src/main.cpp
	src/app.cpp
	src/build_runner.cpp
	src/config.cpp
	src/game_host.cpp
	src/platform.cpp
	src/ui_render.cpp
	src/update.cpp
	"${RMLUI_BACKENDS}/RmlUi_Platform_SDL.cpp"
	"${RMLUI_BACKENDS}/RmlUi_Renderer_SDL_GPU.cpp")
# src/shim: <SDL3_image/SDL_image.h> for RmlUi's SDL GPU renderer, without the SDL3_image library (ui_render.cpp
# makes every picture the screens use; files are loaded as PNG or BMP)
target_include_directories(launcher PRIVATE src src/shim "${AG_GAME}/runtime" "${AG_GAME}/launcher" ../runtime "${RMLUI_BACKENDS}")
set(AG_VERSION "dev build" CACHE STRING "The version shown in the launcher (release builds pass the tag, e.g. v0.1.0)")
target_compile_definitions(launcher PRIVATE RMLUI_SDL_VERSION_MAJOR=3 AG_VERSION="${AG_VERSION}"
	AG_SHARED_DIR="${AG_SHARED_DIR}" AG_UI_DIR="${AG_UI_DIR}")
target_link_libraries(launcher PRIVATE RmlUi::Core SDL3::SDL3 ${CMAKE_DL_LIBS})
# beside <slug>-game, game.so and libaffogato.so: the launcher finds the repository from its own place (build/..)
# $ORIGIN: a release ships libSDL3.so.0 beside it, which libaffogato.so (also $ORIGIN) then shares
if(APPLE)
	set(AG_ORIGIN "@loader_path")
else()
	set(AG_ORIGIN "$ORIGIN")
endif()
set_target_properties(launcher PROPERTIES OUTPUT_NAME "${AG_LAUNCHER}" RUNTIME_OUTPUT_DIRECTORY "${AG_PROJECT}/build"
	BUILD_RPATH "${AG_ORIGIN}")
if(APPLE)
	# build/<name>.app: the same program in a bundle, for Finder and the Dock (macos/make_app.sh)
	configure_file(macos/Info.plist.in "${CMAKE_CURRENT_BINARY_DIR}/Info.plist" @ONLY)
	add_custom_command(TARGET launcher POST_BUILD
		COMMAND "${CMAKE_CURRENT_SOURCE_DIR}/macos/make_app.sh" "$<TARGET_FILE:launcher>" "${CMAKE_CURRENT_BINARY_DIR}/Info.plist"
			"${AG_UI}/img/icon.png" "${AG_PROJECT}/build/${AG_NAME}.app"
		VERBATIM)
elseif(UNIX)
	# a release's AppImage files (.github/workflows/release.yml)
	configure_file(linux/AppRun.in "${CMAKE_CURRENT_BINARY_DIR}/linux/AppRun" @ONLY)
	configure_file(linux/launcher.desktop.in "${CMAKE_CURRENT_BINARY_DIR}/linux/${AG_LAUNCHER}.desktop" @ONLY)
endif()
if(WIN32)
	# a window program (no console), with UTF-8 as its code page (win32/launcher.rc.in); C++ runtime linked in, so that it
	# needs nothing beside it but SDL3.dll
	configure_file(win32/launcher.rc.in "${CMAKE_CURRENT_BINARY_DIR}/launcher.rc" @ONLY)
	target_sources(launcher PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/launcher.rc")
	set_target_properties(launcher PROPERTIES WIN32_EXECUTABLE ON)
	target_link_options(launcher PRIVATE -static)
	target_link_libraries(launcher PRIVATE ole32 uuid)    # the desktop shortcut (IShellLink, platform.cpp)
	# <slug>-launcher.exe at the top of a release: starts build/<slug>-launcher.exe (Windows has no symbolic link to ship there)
	add_executable(launcher-start WIN32 win32/start.c "${CMAKE_CURRENT_BINARY_DIR}/launcher.rc")
	target_include_directories(launcher-start PRIVATE "${AG_GAME}/runtime" ../runtime)
	target_compile_options(launcher-start PRIVATE -municode)
	target_link_options(launcher-start PRIVATE -static -municode)
	set_target_properties(launcher-start PROPERTIES OUTPUT_NAME "${AG_LAUNCHER}" RUNTIME_OUTPUT_DIRECTORY "${AG_PROJECT}")
endif()
