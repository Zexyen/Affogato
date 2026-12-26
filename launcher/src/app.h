// The launcher: one SDL window, RmlUi screens on SDL's GPU API (ui/launcher.rml), the build (BuildRunner) and the start
// of the game (game_host). Screens: title menu, first run (the dump), building, mods, settings.
#pragma once
#include "build_runner.h"
#include "config.h"
#include "RmlUi_Platform_SDL.h"
#include "ui_render.h"
#include <RmlUi/Core.h>
#include <SDL3/SDL.h>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include <algorithm>
#include <cstdio>
#include <cstdlib>

/* test aid: LAUNCHER_SLOWMO=<n> slows every animation n times (RmlUi's clock), so frames of a 0.3 s motion can be grabbed */
struct SlowSystem : SystemInterface_SDL
{
	double slow = 1;
	std::FILE* log_file = nullptr;     // launcher.log: RmlUi's warnings and errors go there too
	std::string last_error;
	explicit SlowSystem(SDL_Window* w, std::FILE* log = nullptr) : SystemInterface_SDL(w), log_file(log) { if (const char* e = std::getenv("LAUNCHER_SLOWMO")) slow = std::max(1.0, std::atof(e)); }
	double GetElapsedTime() override { return SystemInterface_SDL::GetElapsedTime() / slow; }
	bool LogMessage(Rml::Log::Type type, const Rml::String& message) override
	{
		const bool warning = type == Rml::Log::LT_WARNING;
		if (warning || type == Rml::Log::LT_ERROR || type == Rml::Log::LT_ASSERT)
		{
			if (log_file)
			{
				std::fprintf(log_file, "rmlui [%s]: %s\n", warning ? "warn" : "error", message.c_str());
				std::fflush(log_file);
			}
			if (!warning)
				last_error = message;
		}
		return SystemInterface_SDL::LogMessage(type, message);
	}
	// RmlUi's own drops a query (it rebuilds the path from the URL's parts); ui_render.cpp reads a picture's "?a=" alpha
	void JoinPath(Rml::String& out, const Rml::String& document, const Rml::String& path) override
	{
		const size_t q = path.find('?');
		SystemInterface_SDL::JoinPath(out, document, path.substr(0, q));
		if (q != Rml::String::npos)
			out += path.substr(q);
	}
};

struct CheckRow { Rml::String text, right, state; };
struct StepRow { Rml::String num, name, note, right, state; };
struct ModRow { Rml::String name, note, kind; bool on = true; };
struct SettingRow { Rml::String name, note, value; int index = 0; Rml::String bump = "none"; bool off = false; };   // index: the row in setting_defs(); bump: the value's nudge animation after a change
struct MenuRow { Rml::String label, tag; std::string action; bool dim = false; };   // a bar of the title's staircase

class App {
	friend struct GameApp;             // a game's own part (app.cpp)
public:
	~App();
	bool init(int argc, char** argv);
	int run();

private:
	Paths paths;
	std::FILE* log_file = nullptr;     // <run>/launcher.log: this start's versions, drivers and why it stopped
	std::string log_path;
	bool gpu_claimed = false, rml_inited = false;   // how far init got: release_window undoes only that much
	bool draw_err_logged = false;      // a failing frame is logged once, not every refresh
	SDL_Window* window = nullptr;
	SDL_GPUDevice* gpu = nullptr;
	std::unique_ptr<UiRender> render;
	std::unique_ptr<SlowSystem> system;
	TextInputMethodEditor_SDL ime;
	Rml::Context* ctx = nullptr;
	Rml::DataModelHandle model;
	std::vector<SDL_Gamepad*> pads;
	int prompts = 4;                // footer hints: 1 Switch, 2 PlayStation, 3 Xbox, 4 keyboard
	bool prompts_fixed = false;     // [general] button_prompts names one; else they follow what was used last
	void prompts_read();
	void prompts_use(int family);
	void prompts_use(SDL_Gamepad* pad);
	bool mirrored(Rml::Input::KeyIdentifier k, SDL_JoystickID pad);
	std::vector<std::vector<Rml::byte>> font_data;

	// what the screens show (the data model "ag")
	Rml::String screen = "title";
	bool built = false, status_bad = false;
	Rml::String status_line, footer_info, version, menu_focus = "play", when_built;
	int mods_on = 0;
	std::vector<MenuRow> menu;
	Rml::String update_tag;            // a newer release to install, or empty
	bool stale = false;                // built by another release than this launcher, or with a mod deleted since: rebuild before Play
	std::string mod_gone;              // that mod
	Rml::String dump;                  // the dump's folder, or the game's package (.nup, .xci, .nsp)
	Rml::String update_file, keys_file;   // a package's update (optional) and prod.keys
	Rml::String dump_seen;             // the three as tick() last saw them: picked or typed, a change is checked anew
	bool is_package = false, is_nup = false;   // which of the package's rows show (a .nup needs no keys)
	bool checking = false, verified = false;
	bool move_dump = false;   // setup moves the dump's game data into the build folder instead of copying it
	bool dump_modified = false;    // the last check found files that differ from the supported version
	bool accept_modified = false;  // setup runs with --accept-modified: such a dump is used anyway
	std::vector<CheckRow> checks;
	bool building = false, converting = false;   // converting: the textures (building is true then too)
	float progress = 0;
	int percent = 0;
	Rml::String phase, build_aside, build_line, build_error;
	bool show_log = false;             // the build screen's log box
	std::vector<StepRow> steps;
	std::vector<Rml::String> log;
	std::vector<ModRow> mods;
	std::vector<ModEntry> mod_entries;
	Rml::String mods_summary, mods_error;
	bool mods_rebuild = false;
	std::vector<SettingRow> settings;  // the rows of the tab shown
	int tab = 0;
	int row_count = 0;                // rows of the tab shown
	bool leaving = false;                  // a screen is on its way out (its leaving animations play); next_screen then opens
	Rml::String next_screen; double leave_at = 0;
	int bump_count[64] = {};               // per setting row: how many changes, signed by the last one
	Rml::String app_name = PROJECT_NAME;
	Rml::String tex_note, tex_action, tex_switch;  // settings: the converted textures (#54); tex_switch: "Turn off"/"Turn on" (#136)
	bool tex_remove = false;
	std::string icon_file;                 // the shortcut's, when a game's own part (GameApp) chose another than img/icon.png
	Rml::String shortcut_note = "Starts the game without the launcher";   // settings: the desktop shortcut (#143), then where it is
	Rml::String vendor_note;               // settings, Upscaling: the vendors' upscaler files (agbuild runtimes), or the download's state
	Rml::String vendor_why;                // why the last download failed, whole
	bool get_dlss = false, get_fsr4 = false, get_xess = false, vendor_row = false;   // their Get buttons; vendor_row: this system uses one of them
	int vendor_seen = 0;                   // the download's state as the row last showed it

	// work for the main loop
	BuildRunner runner;
	enum class Job { none, verify, build, textures } job = Job::none;
	bool running = true, want_play = false, want_focus = true;
	int program = 0;                   // the program the next Play starts (game_host.h; a program switch sets it)
	bool after_switch = false;
	bool play_only = false;            // --play: the game starts at once, and the launcher ends with it
	bool update_offered = false;       // --play held for a newer release once; Play then starts the game and still ends with it
	bool play_after_stop = false;      // Play during the texture conversion: it is stopped, and the game starts when it has
	Rml::Input::KeyIdentifier nav_key = Rml::Input::KI_UNKNOWN;   // the last press and where it came from (mirrored)
	SDL_JoystickID nav_pad = 0;
	Uint64 nav_ms = 0;
	bool typed = false;                // the dump folder's box was typed or clicked in since the screen opened
	int returned_code = -1;            // --returned <code>: the game just ended
	std::mutex picked_mutex;
	std::string picked_path, picked_what;   // from a file or folder dialog (another thread), and the box it is for
	bool picked = false;
	SDL_AudioStream* sound_stream = nullptr;   // navigation sounds (issue 141): open from the first one until Play
	bool sound_failed = false;
	Rml::Element* last_focus = nullptr;        // the control the focus was in at the last frame
	int update_seen = 0;               // the update's state and line as the title last showed them
	Rml::String update_message;

	void open_log();
	void close_log();
	void log_line(const char* fmt, ...);
	void fail(const std::string& message);
	bool create_window();
	bool create_ui();
	void bind_model();
	void handle(SDL_Event& ev);
	bool key(Rml::Input::KeyIdentifier k);
	void hover_focus();
	bool hint_click(float x);
	void back();
	void tick();
	void draw();
	void render_to(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* target, Uint32 w, Uint32 h);
	void save_shot(const char* path);
	void rescale();
	void focus_first();

	void go(const Rml::String& to);
	void go_now(const Rml::String& to);
	void refresh_title();
	void refresh_build();
	void refresh_mods();
	void refresh_settings(int bumped = -1);
	void set_tab(int t);
	void step_setting(int index, int dir);
	void convert_textures();
	void remove_textures();
	void switch_textures();
	void get_runtimes(const char* vendor);
	void toggle_mod(int index);
	void check_dump();
	void start_build();
	void browse(const std::string& what);
	void dump_changed();
	std::vector<std::string> dump_args() const;
	void play();
	void release_window();
	void sound(int which);
	void close_sound();
};

// affogato-launcher --prepare <agbuild setup's arguments>: the build without a window, for RecompLauncher's setup step (app.cpp)
int prepare_main(int argc, char** argv);
