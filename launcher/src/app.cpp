#include "app.h"
#include "game_host.h"
#include "platform.h"
#include "ui_render.h"
#include "update.h"
#include "game_options.h"   // the game's languages, and which rows it has
#include <algorithm>
#include <cmath>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <thread>
#include <sys/stat.h>

namespace {

// the layout size of every screen, in dp; the window scales it (rescale)
constexpr float LAYOUT_W = 1280, LAYOUT_H = 800;

// the build's steps as five rows a player follows, and how much of the whole build each step is (about)
struct Group { const char *num, *name, *note; std::vector<std::string> steps; };
const std::vector<Group>& groups()
{
	static const std::vector<Group> g = {
		{"01", "Check your dump", "Tools, version and every data file", {"deps", "verify"}},
		{"02", "Unpack and apply mods", "Code files and your code mods", {"convert", "mods"}},
		{"03", "Translate the code", "Switch code to portable C", {"tables", "lift"}},
		{"04", "Compile", "The longest step", {"compile"}},
		{"05", "Link and finish", "The game library and its self-test", {"link",
#define STEP(name, ...) name,
			GAME_STEPS(STEP) "check"}},
#undef STEP
	};
	return g;
}
float weight(const std::string& step)
{
	static const std::vector<std::pair<std::string, float>> w = {{"deps", 1}, {"verify", 6}, {"convert", 1}, {"mods", 1}, {"tables", 4},
		{"lift", 20}, {"compile", 47}, {"link", 18},
#define STEP(name, weight, doing) {name, weight},
		GAME_STEPS(STEP) {"check", 2}};
#undef STEP
	float all = 0, mine = 0;
	for (auto& [s, v] : w)
		all += v, mine = s == step ? v : mine;
	return mine / all;
}
int step_index(const std::string& step)
{
	const auto& s = BuildRunner::steps();
	auto it = std::find(s.begin(), s.end(), step);
	return it == s.end() ? -1 : int(it - s.begin());
}
const char* phase_of(const std::string& step)
{
	static const std::vector<std::pair<std::string, const char*>> p = {{"deps", "checking tools"}, {"verify", "checking your dump"},
		{"convert", "unpacking"}, {"mods", "applying mods"}, {"tables", "reading the SDK"}, {"lift", "translating"},
		{"compile", "compiling"}, {"link", "linking"},
#define STEP(name, weight, doing) {name, doing},
		GAME_STEPS(STEP) {"check", "self-testing"}};
#undef STEP
	for (auto& [s, v] : p)
		if (s == step)
			return v;
	return "working";
}

struct SettingDef {
	const char *key, *name, *note;
	std::vector<std::pair<const char*, const char*>> options;   // value in the file, what the screen shows
	int tab = 0;                                                // the section of the settings screen: 0 Display, 1 Graphics, 2 Upscaling, 3 Controls, 4 General
	const char *dflt = nullptr;                                 // the reader's value when the key is not in the file; else the first option
	const char *file = "/graphics.ini", *section = "";
};
#if defined(_WIN32)
#define UPSCALER_NOTE "DLSS, FSR 4 and XeSS need their files (below)"
#elif defined(__linux__) && defined(__x86_64__)
#define UPSCALER_NOTE "DLSS: file below; FSR 4 and XeSS: Windows"
#else
#define UPSCALER_NOTE "DLSS: Windows/Linux PCs; FSR 4, XeSS: Windows"
#endif
// The rows, names and values of the game's own PC settings panel (runtime/pcmenu.c), in its order, so the two read alike.
// recomplauncher.json has the same rows (tools/agbuild/tests/recomplauncher.rs reads this table and compares).
const std::vector<SettingDef>& setting_defs()
{
	static const std::vector<SettingDef> d = {
		{"window", "Display mode", "Windowed, or the monitor the window is on", {{"windowed", "Windowed"}, {"borderless", "Borderless"}, {"fullscreen", "Fullscreen"}}, 0},
		{"size", "Window size", "The window in windowed mode",     // the file's width and height (read_setting)
			{{"1280x720", "1280 × 720"}, {"1600x900", "1600 × 900"}, {"1920x1080", "1920 × 1080"}, {"2560x1440", "2560 × 1440"}, {"3840x2160", "3840 × 2160"}}, 0},
		{"vsync", "Vertical sync", "Auto locks to a multiple of the target rate",
			{{"auto", "Auto"}, {"display", "Display"}, {"clock", "Clock"}, {"off", "Off"}, {"on", "On"}, {"mailbox", "Mailbox"}}, 0},
		{"frame_rate", "Frame rate", "30 to 960 fps (any integer in graphics.ini); next start",
			{{"30", "30 fps"}, {"40", "40 fps"}, {"60", "60 fps"}, {"90", "90 fps"}, {"120", "120 fps"}, {"144", "144 fps"}, {"165", "165 fps"}, {"180", "180 fps"},
			 {"240", "240 fps"}, {"360", "360 fps"}, {"480", "480 fps"}, {"720", "720 fps"}, {"960", "960 fps"}}, 0, GAME_STR(GAME_FPS)},
		{"cutscene_fps", "Cutscene frame rate", "30 or 60 fps when frame rate is 60; matches target above 60",
			{{"30", "30 fps"}, {"60", "60 fps"}}, 0},
		{"graphics_preset", "Graphics preset", "Sets the quality settings below together; each can still be changed after",
			{{"low", "Low"}, {"medium", "Medium"}, {"high", "High"}, {"ultra", "Ultra"}}, 1, "medium"},     // no key of the file: read_setting
		{"resolution_scale", "Internal resolution", "What the game renders at, times its own size",
#define SCALE_OPTION(v) {v, v " ×"},
			{GAME_SCALES(SCALE_OPTION)}, 1, "1.0"},
		{"shadow_scale", "Shadow resolution", "Shadow map multiplier. Higher values use more GPU and VRAM.", {{"1", "1 ×"}, {"2", "2 ×"}, {"4", "4 ×"}}, 1, "1"},
		{"console_mode", "Console mode", "Handheld renders smaller, lighter on the GPU; next start", {{"docked", "Docked"}, {"handheld", "Handheld"}}, 1},
		{"ray_tracing", "Ray tracing (Experimental)", "Vulkan hardware ray tracing; F6 in the game cycles it live",
			{{"off", "Off"}, {"path_tracing", "Path tracing"}, {"hybrid", "Hybrid"}}, 1, "off"},
		{"upscaler", "Upscaling", UPSCALER_NOTE,
			{{"off", "Off"}, {"fsr3", "FSR 3 Native AA"}, {"fsr3_quality", "FSR 3 Quality"}, {"fsr3_balanced", "FSR 3 Balanced"}, {"fsr3_performance", "FSR 3 Performance"}, {"fsr3_ultra_performance", "FSR 3 Ultra Performance"},
			 {"dlaa", "DLAA"}, {"dlss_quality", "DLSS Quality"}, {"dlss_balanced", "DLSS Balanced"}, {"dlss_performance", "DLSS Performance"}, {"dlss_ultra_performance", "DLSS Ultra Performance"},
			 {"fsr4", "FSR 4 Native AA"}, {"fsr4_quality", "FSR 4 Quality"}, {"fsr4_balanced", "FSR 4 Balanced"}, {"fsr4_performance", "FSR 4 Performance"}, {"fsr4_ultra_performance", "FSR 4 Ultra Performance"},
			 {"xess", "XeSS Native AA"}, {"xess_quality", "XeSS Quality"}, {"xess_balanced", "XeSS Balanced"}, {"xess_performance", "XeSS Performance"}, {"xess_ultra_performance", "XeSS Ultra Performance"},
			 {"fsr1", "FSR 1"}, {"fsr1_quality", "FSR 1 Quality"}, {"fsr1_balanced", "FSR 1 Balanced"}, {"fsr1_performance", "FSR 1 Performance"}, {"fsr1_ultra_performance", "FSR 1 Ultra Performance"},
			 {"taa", "TAA"}, {"taa_quality", "TAA Quality"}, {"taa_balanced", "TAA Balanced"}, {"taa_performance", "TAA Performance"}, {"taa_ultra_performance", "TAA Ultra Performance"}}, 2},
		{"sharpness", "Sharpness", "Sharpens the picture after the upscaler; needs Upscaling on",
			{{"0", "Off"}, {"20", "20 %"}, {"40", "40 %"}, {"60", "60 %"}, {"80", "80 %"}, {"100", "100 %"}}, 2},
		{"frame_generation", "Frame generation", "Motion Warp: built in; FSR/DLSS: DLLs + upscaler", {{"off", "Off"}, {"on", "On"}}, 2},
		{"frame_generator", "Frame generation: type", "Motion Warp (built in), FSR, or DLSS (RTX 40+)", {{"fsr", "FSR"}, {"dlss", "DLSS"}, {"warp", "Motion Warp"}}, 2},
		{"frame_generation_hud", "Frame generation: HUD", "On keeps the HUD sharp on generated pictures", {{"on", "On"}, {"off", "Off"}}, 2},
		{"hdr", "HDR", "Auto follows the desktop's HDR; lights go above white", {{"auto", "Auto"}, {"off", "Off"}, {"on", "On"}}, 1},
		{"hdr_format", "HDR format", "HDR10 (10-bit PQ) or scRGB (16-bit linear float)", {{"hdr10", "HDR10"}, {"scrgb", "scRGB"}}, 1},
		{"hdr_paper_white", "HDR white", "The game's white with HDR on; Auto is the desktop's",
			{{"auto", "Auto"}, {"100", "100 nits"}, {"150", "150 nits"}, {"200", "200 nits"}, {"250", "250 nits"}, {"300", "300 nits"}, {"400", "400 nits"}}, 1},
		{"hdr_peak", "HDR peak", "Your monitor's peak brightness, for the scene's lights",
			{{"auto", "Auto"}, {"400", "400 nits"}, {"600", "600 nits"}, {"800", "800 nits"}, {"1000", "1000 nits"}, {"1500", "1500 nits"}, {"2000", "2000 nits"}, {"4000", "4000 nits"}}, 1},
		{"hdr_gamma", "HDR gamma", "Gamma 2.2 (deep blacks) or sRGB (lighter darks)", {{"2.2", "Gamma 2.2"}, {"srgb", "sRGB"}}, 1},
		{"aspect", "Picture fit", "Keep the picture's shape, or fill the window", {{"keep", "Keep shape"}, {"stretch", "Stretch"}}, 1},
		{"aspect_ratio", "Aspect ratio", "The game's picture; Auto follows the monitor's shape; next start",
			{{"16:9", "16:9"}, {"auto", "Auto"}, {"16:10", "16:10"}, {"21:9", "21:9"}, {"32:9", "32:9"}}, 1},
		{"hud_area", "HUD area", "Other shapes than 16:9: the HUD's corners at the screen's edges, or in the middle 16:9",
			{{"screen", "Screen"}, {"16:9", "16:9"}}, 1},
		{"film_grain", "Film grain", "The game's moving noise; the vignette stays", {{"on", "On"}, {"off", "Off"}}, 1},
		{"deband", "Debanding", "Smooths the colour bands of dark skies and fog", {{"on", "On"}, {"off", "Off"}}, 1},
		{"color_depth", "Colour depth", "Finer colour steps in fog, glows and dark skies; next start", {{"8", "8-bit (Game)"}, {"16", "16-bit"}}, 1},
		{"ambient_occlusion", "Ambient occlusion", "Soft shadows where surfaces meet. Costs some GPU time.", {{"off", "Off"}, {"on", "On"}}, 1},
		{"ambient_occlusion_strength", "AO strength", "How dark the ambient occlusion gets; lower is subtler.",
			{{"5", "5 %"}, {"10", "10 %"}, {"15", "15 %"}, {"20", "20 %"}, {"25", "25 %"}, {"30", "30 %"}, {"35", "35 %"}, {"40", "40 %"}, {"45", "45 %"}, {"50", "50 %"}, {"55", "55 %"}, {"60", "60 %"}, {"65", "65 %"}, {"70", "70 %"}, {"75", "75 %"}, {"80", "80 %"}, {"85", "85 %"}, {"90", "90 %"}, {"95", "95 %"}, {"100", "100 %"}}, 1, "20"},
		{"ambient_occlusion_radius", "AO radius", "How far the ambient occlusion reaches.",
			{{"0.1", "0.1 m"}, {"0.15", "0.15 m"}, {"0.2", "0.2 m"}, {"0.25", "0.25 m"}, {"0.3", "0.3 m"}, {"0.4", "0.4 m"}, {"0.5", "0.5 m"}, {"0.75", "0.75 m"}, {"1", "1 m"}, {"1.5", "1.5 m"}, {"2", "2 m"}, {"3", "3 m"}, {"4", "4 m"}}, 1, "0.25"},
		{"hud_upscale", "HUD upscaling", "Sharpens HUD and UI textures on the GPU. 2x uses less VRAM; 4x is sharpest for 4K.", {{"off", "Off"}, {"2x", "2x"}, {"4x", "4x"}}, 1, "off"},
		{"model_lod", "Model detail", "Highest keeps the finest detail at any distance", {{"game", "Game"}, {"highest", "Highest"}}, 1},
		{"effects", "Effects", "Reduced shows fewer of the game's effects", {{"game", "Game"}, {"reduced", "Reduced"}}, 1},
		{"button_prompts", "Button prompts", "Auto follows what you use",
			{{"auto", "Auto"}, {"playstation", "PlayStation"}, {"xbox", "Xbox"}, {"switch", "Switch"}, {"keyboard", "Keyboard"}}, 3, nullptr, "/controllers.ini", "general"},
		{"swap_confirm", "Swap Confirm", "Menus only: B confirms, A goes back", {{"off", "Off"}, {"on", "On"}}, 3, nullptr, "/controllers.ini", "general"},
		{"layout", "Face buttons", "Position (Switch) or printed letter on pads",
			{{"auto", "Auto"}, {"positional", "Position"}, {"labels", "Printed letter"}}, 3, nullptr, "/controllers.ini", "general"},
		{"xbox_buttons", "Xbox buttons", "How Xbox prompts look: plain white or coloured",
			{{"plain", "Plain"}, {"coloured", "Coloured"}}, 3, nullptr, "/controllers.ini", "general"},
		{"deadzone", "Stick dead zone", "Raise it if the character or the camera moves on its own",
			{{"0.00", "0 %"}, {"0.05", "5 %"}, {"0.10", "10 %"}, {"0.15", "15 %"}, {"0.20", "20 %"}, {"0.25", "25 %"}, {"0.30", "30 %"}, {"0.35", "35 %"}, {"0.40", "40 %"}, {"0.45", "45 %"}, {"0.50", "50 %"}}, 3, "0.10", "/controllers.ini", "general"},
		{"invert_camera_x", "Invert camera X", "A controller's right stick, left and right", {{"off", "Off"}, {"on", "On"}}, 3, nullptr, "/controllers.ini", "general"},
		{"invert_camera_y", "Invert camera Y", "A controller's right stick, up and down", {{"off", "Off"}, {"on", "On"}}, 3, nullptr, "/controllers.ini", "general"},
		{"rumble_strength", "Rumble", "How strongly controllers vibrate",
			{{"0.00", "Off"}, {"0.25", "25 %"}, {"0.50", "50 %"}, {"0.75", "75 %"}, {"1.00", "100 %"}}, 3, "1.00", "/controllers.ini", "general"},
		{"hd_rumble", "HD rumble", "On a DualSense or Switch Pro, over USB or Bluetooth; other controllers have plain rumble", {{"off", "Off"}, {"on", "On"}}, 3, "on", "/controllers.ini", "general"},
		{"mash_assist", "Mash assist", "Hold the button instead of pressing it rapidly", {{"off", "Off"}, {"on", "On"}}, 3, nullptr, "/controllers.ini", "general"},
		{"input", "Input devices", "Pads, keyboard + mouse, or both together",
			{{"both", "Both"}, {"keyboard", "Keyboard only"}, {"controller", "Controller only"}}, 3, nullptr, "/controllers.ini", "general"},
		{"mouse_camera", "Mouse camera", "The mouse turns the camera; Right stick: with the stick's dead zone and top speed",
			{{"off", "Off"}, {"stick", "Right stick"}, {"on", "On"}}, 3, GAME_MOUSE_CAMERA_DEFAULT, "/controllers.ini", "keyboard"},
		{"mouse_invert_y", "Mouse invert Y", "On: the mouse up turns the camera down",
			{{"off", "Off"}, {"on", "On"}}, 3, nullptr, "/controllers.ini", "keyboard"},
		{"mouse_spin", "Mouse spin", "Circle the mouse to spin the stick where the game asks for it",
			{{"off", "Off"}, {"on", "On"}}, 3, "on", "/controllers.ini", "keyboard"},
#define LANG_OPTION(code, name) {code, name},
		{"language", "Language", "The game's language; Auto follows the system's; next start", {{"auto", "Auto"}, GAME_LANGUAGES(LANG_OPTION)}, 4},
#undef LANG_OPTION
		{"frame_time_overlay", "Performance overlay", "Frame rate and frame time at the top right of the picture", {{"off", "Off"}, {"on", "On"}}, 4},
		{"audio_output", "Audio output", "Surround sends the game's own 5.1 mix to your sound device; next start", {{"stereo", "Stereo"}, {"surround", "Surround (5.1)"}}, 4, "stereo"},
		{"volume", "Volume", "100 % is the game's own level; above it loud passages can distort",
			{{"0", "Muted"}, {"25", "25 %"}, {"50", "50 %"}, {"75", "75 %"}, {"100", "100 %"}, {"125", "125 %"}, {"150", "150 %"}, {"175", "175 %"}, {"200", "200 %"}}, 4, "100"},
#define SWITCH_OPTION(id, key, name, note, help) {key, name, note, {{"on", "On"}, {"off", "Off"}}, 4},
		GAME_SWITCHES(SWITCH_OPTION)
#undef SWITCH_OPTION
#define SWITCH_OPTION(id, key, name, note, help) {key, name, note, {{"off", "Off"}, {"on", "On"}}, 3, nullptr, "/controllers.ini", "general"},
		GAME_PAD_SWITCHES(SWITCH_OPTION)
#undef SWITCH_OPTION
		{"multiplayer", "Play over", "The game's local wireless play with other players: Steam lobbies (Steam must be running) or this network", {{"off", "Off"}, {"steam", "Steam"}, {"lan", "LAN"}}, 4, GAME_MP_DEFAULT},
		{"steam_lobby_privacy", "Steam lobby privacy", "Who sees and can join a room you host over Steam", {{"friends", "Friends only"}, {"public", "Public"}, {"private", "Private"}}, 4, "friends"},
		// the launcher's own (config/launcher.ini; the game never reads it): App::sound, update::check
		{"sounds", "Launcher sounds", "Soft ticks as you move through these screens", {{"on", "On"}, {"off", "Off"}}, 4, nullptr, "/launcher.ini"},
		{"check_updates", "Check for updates", "Asks GitHub for a newer release at each start", {{"on", "On"}, {"off", "Off"}}, 4, nullptr, "/launcher.ini"},
#ifdef LAUNCHER_ROWS
		LAUNCHER_ROWS
#endif
	};
	return d;
}
const char* default_value(const SettingDef& d) { return d.dflt ? d.dflt : d.options.front().first; }
bool same_value(const std::string& a, const std::string& b)
{
	char *ea = nullptr, *eb = nullptr;
	double x = std::strtod(a.c_str(), &ea), y = std::strtod(b.c_str(), &eb);
	if (ea != a.c_str() && !*ea && eb != b.c_str() && !*eb)
		return std::fabs(x - y) < 1e-6;
	return SDL_strcasecmp(a.c_str(), b.c_str()) == 0;
}
int option_index(const SettingDef& d, const std::string& value)
{
	for (size_t i = 0; i < d.options.size(); i++)
		if (same_value(d.options[i].first, value))
			return int(i);
	return -1;
}
// a value's first two numbers (1.4; 1366x768; 16:10), false when it starts with none (auto, game)
bool numbers(const char* s, double& a, double& b)
{
	char* e = nullptr;
	a = std::strtod(s, &e);
	b = e != s && *e ? std::strtod(e + 1, nullptr) : 0;
	return e != s;
}
bool before(double a0, double a1, double b0, double b1) { return a0 < b0 || (a0 == b0 && a1 < b1); }
// the option a press goes to. From a value not in the list (another version's, or the file edited by hand) the nearest
// one that way by its numbers (1.4 -> 1.2 or 1.6, 1280x800 -> 1280x720 or 1600x900); past the ends it wraps, as the list does
int next_option(const SettingDef& d, const std::string& value, int dir)
{
	const int n = int(d.options.size());
	if (const int i = option_index(d, value); i >= 0)
		return (i + dir + n) % n;
	double v0, v1, o0, o1, b0 = 0, b1 = 0;
	int best = -1, any = 0;                      // any: how many options are numbers
	for (int k = 0, num = numbers(value.c_str(), v0, v1); k < n && num; k++)
	{
		if (!numbers(d.options[size_t(k)].first, o0, o1))
			continue;
		any++;
		if ((dir > 0 ? before(v0, v1, o0, o1) : before(o0, o1, v0, v1)) && (best < 0 || (dir > 0 ? before(o0, o1, b0, b1) : before(b0, b1, o0, o1))))
			best = k, b0 = o0, b1 = o1;
	}
	if (any == 1 && best < 0)                    // one number among words: the words' end of the list
		return numbers(d.options[0].first, o0, o1) ? n - 1 : 0;
	return best >= 0 ? best : dir > 0 ? 0 : n - 1;
}
// what the graphics presets set (game_options.h), as runtime/pcmenu.c's k_presets: Low, Medium (the file's defaults), High, Ultra
#define PRESET_KEY(key, ...) {key, {__VA_ARGS__}},
const struct { const char *key, *val[4]; } k_presets[] = { GAME_GFX_PRESETS(PRESET_KEY) };
#undef PRESET_KEY
// a row's value in its file. Window size is two keys there, width and height (runtime/pcmenu.c's A_SIZE does the same)
std::string read_setting(const std::string& config, const SettingDef& d)
{
	const std::string ini = config + d.file;
	if (!std::strcmp(d.key, "size"))
		return ini_get(ini, "", "width", "1280") + "x" + ini_get(ini, "", "height", "720");   // gfx_options.c's defaults
	if (!std::strcmp(d.key, "rumble_strength") && ini_get(ini, d.section, "rumble", "on") == "off")
		return "0.00";
	if (!std::strcmp(d.key, "graphics_preset"))        // the one its keys match
	{
		if (ini_get(ini, "", "profile", "") == "low")      // an older version's file: the game's next start makes it so (gfx_ini_refresh)
			return "low";
		for (size_t p = 0; p < d.options.size(); p++)
			if (std::all_of(std::begin(k_presets), std::end(k_presets), [&](const auto& k) {
					return !game_row(k.key) || same_value(ini_get(ini, "", k.key, k.val[1]), k.val[p]); }))
				return d.options[p].first;
		return "Custom";
	}
	return ini_get(ini, d.section, d.key, default_value(d));
}
// aspect_ratio as gfx_options.c reads it: 16:9, or nothing it takes
bool aspect_is_169(const std::string& v)
{
	float a = 0, b = 1;
	if (SDL_strcasecmp(v.c_str(), "auto") == 0)
		return false;
	const float r = std::sscanf(v.c_str(), "%f:%f", &a, &b) >= 1 && b > 0 ? a / b : 0;
	return !(r >= 0.25f && r <= 8.f) || std::fabs(r - 16.f / 9.f) < 0.005f;
}
// rows that do nothing now are greyed out: borderless and fullscreen take the monitor's size (pcmenu.c's lock 3), and the HUD
// area is for a picture that is not 16:9 (its lock 4)
bool setting_off(const std::string& config, const SettingDef& d)
{
	if (!std::strcmp(d.key, "size"))
		return ini_get(config + d.file, "", "window", "windowed") != "windowed";
	return !std::strcmp(d.key, "hud_area") && aspect_is_169(ini_get(config + d.file, "", "aspect_ratio", "16:9"));
}
void write_setting(const std::string& config, const SettingDef& d, const std::string& value)
{
	const std::string ini = config + d.file;
	if (!std::strcmp(d.file, "/graphics.ini") && ini_get(ini, "", "profile", "") == "low")
		ini_set(ini, "", "profile", "custom");         // else the game's next start would put the Low preset over this choice
	if (!std::strcmp(d.key, "graphics_preset"))
	{
		for (const auto& k : k_presets)
			if (const int p = option_index(d, value); p >= 0 && game_row(k.key))
				ini_set(ini, "", k.key, k.val[p]);
		return;
	}
	if (const size_t x = value.find('x'); !std::strcmp(d.key, "size") && x != std::string::npos)
	{
		ini_set(ini, "", "width", value.substr(0, x));
		ini_set(ini, "", "height", value.substr(x + 1));
	}
	else
		ini_set(ini, d.section, d.key, value);
	if (!std::strcmp(d.key, "rumble_strength") && std::atof(value.c_str()) > 0 && ini_get(ini, d.section, "rumble", "on") == "off")
		ini_set(ini, d.section, "rumble", "on");  // (as nnpad_rumble_set does)
}

std::string minutes(double s)
{
	char b[32];
	std::snprintf(b, sizeof b, s < 60 ? "%.0f s" : "%.0f min", s < 60 ? s : s / 60);
	return b;
}

// converted textures (a BC7 pack of the game's ASTC textures, runtime/tex_pack.c), made by `agbuild textures`: project.h's
// GAME_TEXTURES_GB, the disk space they take, with room to spare
const bool TEXTURES = GAME_TEXTURES_GB > 0;
const double TEX_NEED = GAME_TEXTURES_GB * 1.25e9;
double folder_bytes(const std::string& dir)
{
	std::error_code ec;
	double used = 0;
	for (const auto& e : std::filesystem::directory_iterator(dir, ec))
		if (e.is_regular_file(ec))
			used += double(e.file_size(ec));
	return used;
}

// why BuildRunner::start failed: a checkout where agbuild was never built is told how to build it
const char* start_error(const std::string& repo)
{
	return build_command(repo, "setup").empty() ? NO_BUILD_TOOL : "The build tool cannot be started.";
}

// The vendors' upscaler files: agbuild runtimes downloads them, once the player pressed Get DLSS / Get FSR 4 / Get XeSS under
// the licence the Upscaling tab names, in the background; one download at a time. gen counts its changes for tick().
struct VendorFetch {
	std::mutex m;
	bool busy = false;
	int gen = 0;
	std::string said;      // the last download's last line: what it did, or why not
};
VendorFetch& vendor_fetch()
{
	static VendorFetch* v = new VendorFetch;   // never freed: a download still running at exit finds it
	return *v;
}
#if defined(_WIN32) || (defined(__linux__) && defined(__x86_64__))
// the file the game looks for beside affogato-launcher(.exe), in its pinned version or the player's own (runtime/nvn_vk_dlss.c)
bool has_dlss(const std::string& root)
{
#ifdef _WIN32
	return file_exists(root + "/nvngx_dlss.dll");    // (frame generation's nvngx_dlssg.dll is optional: the game's log says when it is missing)
#else
	std::error_code ec;
	for (const auto& e : std::filesystem::directory_iterator(root, ec))
		if (e.path().filename().string().rfind("libnvidia-ngx-dlss.so", 0) == 0)
			return true;
	return false;
#endif
}
#endif

} // namespace

// a game's own part of the launcher: games/<slug>/launcher/launcher_app.h, a friend of App with these functions
#if __has_include("launcher_app.h")
#include "launcher_app.h"
#else
struct GameApp {
	static void bind(App&, Rml::DataModelConstructor&) {}                  // its variables and events, as bind_model's
	static void refresh(App&) {}                                           // with every refresh_settings, and at the start
	static bool picked(App&, const std::string&, const std::string&) { return false; }   // what browse(what) gave; true when `what` is the game's
	static bool tick(App&) { return false; }                               // every turn of the loop; true draws the next frame too
	static const SDL_DialogFileFilter* filters(const std::string&) { return nullptr; }   // two of them, for a file dialog of the game's
};
#endif

// ---------------------------------------------------------------------------------------------------- start and loop
App::~App()
{
	release_window();
	if (window)
		SDL_DestroyWindow(window);
	close_log();
}

// written fresh at every start: the Windows launcher has no console, so a start that stops leaves its reason here
void App::open_log()
{
	std::error_code ec;
	std::filesystem::create_directories(paths.logs, ec);
	log_path = paths.logs + "/launcher.log";
	log_file = std::fopen(log_path.c_str(), "wb");
	const int v = SDL_GetVersion();
	log_line("launcher: %s (SDL %d.%d.%d)", AG_VERSION, SDL_VERSIONNUM_MAJOR(v), SDL_VERSIONNUM_MINOR(v), SDL_VERSIONNUM_MICRO(v));
	log_line("launcher: repo=%s%s%s", paths.repo.c_str(), paths.data.empty() ? "" : " data=", paths.data.c_str());
}

void App::close_log()
{
	if (system)
		system->log_file = nullptr;
	if (log_file)
		std::fclose(log_file);
	log_file = nullptr;
}

void App::log_line(const char* fmt, ...)
{
	if (!log_file)
		return;
	va_list ap;
	va_start(ap, fmt);
	std::vfprintf(log_file, fmt, ap);
	va_end(ap);
	std::fputc('\n', log_file);
	std::fflush(log_file);
}

// a start that cannot go on: stderr, the log, and on Windows a message box naming the log (LAUNCHER_NO_DIALOG: none)
void App::fail(const std::string& message)
{
	std::fprintf(stderr, "launcher: %s\n", message.c_str());
	log_line("launcher: ERROR: %s", message.c_str());
	release_window();
	if (window)
		SDL_DestroyWindow(window);
	window = nullptr;
	close_log();
#ifdef _WIN32
	if (!std::getenv("LAUNCHER_NO_DIALOG"))
		SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, PROJECT_NAME, (message + "\n\nLog: " + log_path).c_str(), nullptr);
#endif
}

bool App::init(int argc, char** argv)
{
	paths = Paths::find(argc, argv);
	open_log();
	for (int i = 1; i < argc; i++)
		if (!std::strcmp(argv[i], "--returned") && i + 1 < argc)
			returned_code = std::atoi(argv[i + 1]);
		else if (!std::strcmp(argv[i], "--play"))
			want_play = play_only = true;
		else if (!std::strcmp(argv[i], "+connect_lobby") && i + 1 < argc)      // Steam started it from an invite: mp_net.c takes it from here
			set_env("AG_JOIN_LOBBY", argv[++i], true);
	if (returned_code == PROGRAM_SWITCH_EXIT)
	{                                            // the game ended with nn::oe::ExecuteProgram: the program it asked for, now
		const int p = program_switch_target(paths);
		if (p >= 0)
			program = p, after_switch = want_play = true;
	}
	SDL_SetAppMetadata(PROJECT_NAME, nullptr, PROJECT_SLUG);
	if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD | SDL_INIT_EVENTS))
	{
		fail(std::string("SDL cannot start: ") + SDL_GetError());
		return false;
	}
	const char* driver = SDL_GetCurrentVideoDriver();
	log_line("launcher: video driver=%s", driver ? driver : "(none)");
	if (!create_window() || !create_ui())
	{
		SDL_Quit();
		return false;
	}
	SetupState st = SetupState::read(paths.build);
	dump = st.dump, update_file = st.update, keys_file = st.keys;
	dump_changed();                         // (the boxes were made when the model was, still empty)
	refresh_title();
	refresh_build();
	update::check(paths);
	if (const char* t = std::getenv("LAUNCHER_TAB"))       // test aid: the settings' section
		tab = std::atoi(t) % 5, model.DirtyVariable("tab");   // (the model was made with section 0)
	if (const char* s = std::getenv("LAUNCHER_SCREEN"))    // test aid: start on another screen (setup, build, mods, settings)
		go(s);
	if (const char* shot = std::getenv("LAUNCHER_SHOT"); shot && shot[0])
	{                                                      // test aid: a picture of the first screen, the window never shown
		save_shot(shot);
		running = false;
		return true;
	}
	SDL_ShowWindow(window);
	rescale();
	return true;
}

bool App::create_window()
{
	SDL_Rect usable{0, 0, 1920, 1080};
	SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &usable);
	float scale = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
	scale = scale > 0 ? scale : 1;
	int w = int(LAYOUT_W * scale), h = int(LAYOUT_H * scale);
	if (w > usable.w * 0.9f || h > usable.h * 0.9f)
	{
		float f = std::min(usable.w * 0.9f / w, usable.h * 0.9f / h);
		w = int(w * f);
		h = int(h * f);
	}
	// a Vulkan window: the game makes its own Vulkan surface on it after the launcher lets go (runtime/display.c)
#ifdef __APPLE__
	// macOS: the screens are drawn with Metal (SDL's GPU API has no Vulkan there), and the game makes a window of its own
	const SDL_WindowFlags api = SDL_WINDOW_METAL;
	const SDL_GPUShaderFormat shaders = SDL_GPU_SHADERFORMAT_MSL;
	const char* api_name = "Metal";
#else
	const SDL_WindowFlags api = SDL_WINDOW_VULKAN;
	const SDL_GPUShaderFormat shaders = SDL_GPU_SHADERFORMAT_SPIRV;
	const char* api_name = "Vulkan";
#endif
	// hidden until the GPU device and the screens are ready (init): a start that stops never flashes an empty window
	window = SDL_CreateWindow(PROJECT_NAME, w, h, api | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
	if (!window)
	{
		fail(std::string("no window: ") + SDL_GetError());
		return false;
	}
	SDL_SetWindowMinimumSize(window, 640, 400);
	gpu = SDL_CreateGPUDevice(shaders, false, nullptr);
	gpu_claimed = gpu && SDL_ClaimWindowForGPUDevice(gpu, window);
	if (!gpu_claimed)
	{
		fail(std::string(gpu ? "the launcher's window cannot be used with " : "no device for the launcher's screens with ") + api_name + ": " + SDL_GetError() +
			"\n\nMake sure your graphics driver is up to date and supports " + api_name + ".");
		return false;
	}
	const char* driver = SDL_GetGPUDeviceDriver(gpu);
	log_line("launcher: GPU driver=%s", driver ? driver : "(none)");
	// mailbox when there is one, as the game does (runtime/nvn_vk.c): KWin 6.8 gave a FIFO window 20 frames a second
	// (vkcube too). Mailbox does not wait for the display, so run() keeps the frames to its refresh. SDL keeps the mode
	// for the swapchain it makes again when the hidden window is shown
	const bool mailbox = SDL_WindowSupportsGPUPresentMode(gpu, window, SDL_GPU_PRESENTMODE_MAILBOX) &&
		SDL_SetGPUSwapchainParameters(gpu, window, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, SDL_GPU_PRESENTMODE_MAILBOX);
	log_line("launcher: present mode=%s", mailbox ? "mailbox" : "vsync");
	return true;
}

bool App::create_ui()
{
	// the system interface first: the renderer's shader and pipeline errors then reach launcher.log
	system = std::make_unique<SlowSystem>(window, log_file);
	Rml::SetSystemInterface(system.get());
	UiRender::ui = paths.ui;
	render = std::make_unique<UiRender>(gpu, window);
	if (!system->last_error.empty())
	{
		fail("the launcher's renderer cannot start: " + system->last_error);
		return false;
	}
	Rml::SetRenderInterface(render.get());
	Rml::SetTextInputHandler(&ime);
	Rml::Initialise();
	rml_inited = true;
	// with the family named here: the files of one family do not all carry the same family name. LAUNCHER_FONTS: the ones a
	// game's screens add (games/<slug>/runtime/project.h), in its own ui/fonts
	struct Font { const char *file, *family; int weight; };
	const Font fonts[] = {
#ifdef LAUNCHER_FONTS
		LAUNCHER_FONTS,
#endif
		{"SourceSans3-Regular.ttf", "Source Sans 3", 400},
		{"SourceSans3-SemiBold.ttf", "Source Sans 3", 600},
	};
	for (const Font& f : fonts)
	{
		SDL_IOStream* io = SDL_IOFromFile((paths.ui + "/fonts/" + f.file).c_str(), "rb");
		if (!io)
			io = SDL_IOFromFile((paths.repo + "/" AG_SHARED_DIR "launcher/ui/fonts/" + f.file).c_str(), "rb");
		size_t size = 0;
		void* bytes = io ? SDL_LoadFile_IO(io, &size, true) : nullptr;
		if (!bytes)
		{
			std::fprintf(stderr, "launcher: font %s missing\n", f.file);
			log_line("launcher: font %s missing", f.file);
			continue;
		}
		font_data.emplace_back(static_cast<Rml::byte*>(bytes), static_cast<Rml::byte*>(bytes) + size);   // RmlUi keeps using it
		SDL_free(bytes);
		Rml::LoadFontFace({font_data.back().data(), font_data.back().size()}, f.family, Rml::Style::FontStyle::Normal, Rml::Style::FontWeight(f.weight), f.weight == 400);
	}
	int pw = 0, ph = 0;
	SDL_GetWindowSizeInPixels(window, &pw, &ph);
	if (pw <= 0 || ph <= 0)                      // a hidden window may have no pixels yet
		SDL_GetWindowSize(window, &pw, &ph);
	ctx = Rml::CreateContext("main", {std::max(pw, 1), std::max(ph, 1)});
	if (!ctx)
	{
		fail("cannot create the launcher's RmlUi context");
		return false;
	}
	bind_model();
	Rml::ElementDocument* doc = ctx->LoadDocument(paths.ui + "/launcher.rml");
	if (!doc)
	{
		fail("cannot load " + paths.ui + "/launcher.rml");
		return false;
	}
	doc->Show();
	rescale();
	return true;
}

void App::bind_model()
{
	prompts_read();
	Rml::DataModelConstructor c = ctx->CreateDataModel("ag");
	if (auto h = c.RegisterStruct<CheckRow>())
	{
		h.RegisterMember("text", &CheckRow::text);
		h.RegisterMember("right", &CheckRow::right);
		h.RegisterMember("state", &CheckRow::state);
	}
	if (auto h = c.RegisterStruct<StepRow>())
	{
		h.RegisterMember("num", &StepRow::num);
		h.RegisterMember("name", &StepRow::name);
		h.RegisterMember("note", &StepRow::note);
		h.RegisterMember("right", &StepRow::right);
		h.RegisterMember("state", &StepRow::state);
	}
	if (auto h = c.RegisterStruct<ModRow>())
	{
		h.RegisterMember("name", &ModRow::name);
		h.RegisterMember("note", &ModRow::note);
		h.RegisterMember("kind", &ModRow::kind);
		h.RegisterMember("on", &ModRow::on);
	}
	if (auto h = c.RegisterStruct<MenuRow>())
	{
		h.RegisterMember("label", &MenuRow::label);
		h.RegisterMember("tag", &MenuRow::tag);
		h.RegisterMember("action", &MenuRow::action);
		h.RegisterMember("dim", &MenuRow::dim);
	}
	if (auto h = c.RegisterStruct<SettingRow>())
	{
		h.RegisterMember("name", &SettingRow::name);
		h.RegisterMember("note", &SettingRow::note);
		h.RegisterMember("value", &SettingRow::value);
		h.RegisterMember("index", &SettingRow::index);
		h.RegisterMember("bump", &SettingRow::bump);
		h.RegisterMember("off", &SettingRow::off);
	}
	c.RegisterArray<std::vector<CheckRow>>();
	c.RegisterArray<std::vector<StepRow>>();
	c.RegisterArray<std::vector<ModRow>>();
	c.RegisterArray<std::vector<SettingRow>>();
	c.RegisterArray<std::vector<MenuRow>>();
	c.RegisterArray<std::vector<Rml::String>>();
	c.Bind("screen", &screen);
	c.Bind("built", &built);
	c.Bind("menu", &menu);
	c.Bind("version", &version);
	c.Bind("app_name", &app_name);
	c.Bind("stale", &stale);
	c.Bind("status_bad", &status_bad);
	c.Bind("status_line", &status_line);
	c.Bind("footer_info", &footer_info);
	c.Bind("prompts", &prompts);
	// for a game's own title screen (games/<slug>/launcher/ui): what the highlighted bar does, and the facts footer_info says
	c.Bind("menu_focus", &menu_focus);
	c.Bind("mods_on", &mods_on);
	c.Bind("when_built", &when_built);
	c.Bind("update_tag", &update_tag);
	c.Bind("dump", &dump);
	c.Bind("update_file", &update_file);
	c.Bind("keys_file", &keys_file);
	c.Bind("is_package", &is_package);
	c.Bind("is_nup", &is_nup);
	c.Bind("checking", &checking);
	c.Bind("verified", &verified);
	c.Bind("move_dump", &move_dump);
	c.Bind("dump_modified", &dump_modified);
	c.Bind("accept_modified", &accept_modified);
	c.Bind("checks", &checks);
	c.Bind("building", &building);
	c.Bind("converting", &converting);
	c.Bind("progress", &progress);
	c.Bind("percent", &percent);
	c.Bind("phase", &phase);
	c.Bind("build_aside", &build_aside);
	c.Bind("build_line", &build_line);
	c.Bind("show_log", &show_log);
	c.Bind("build_error", &build_error);
	c.Bind("steps", &steps);
	c.Bind("log", &log);
	c.Bind("mods", &mods);
	c.Bind("mods_summary", &mods_summary);
	c.Bind("mods_error", &mods_error);
	c.Bind("mods_rebuild", &mods_rebuild);
	c.Bind("settings", &settings);
	c.Bind("tab", &tab);
	c.Bind("row_count", &row_count);
	c.Bind("leaving", &leaving);
	c.Bind("tex_note", &tex_note);
	c.Bind("tex_action", &tex_action);
	c.Bind("tex_switch", &tex_switch);
	c.Bind("tex_remove", &tex_remove);
	c.Bind("shortcut_note", &shortcut_note);
	c.Bind("vendor_note", &vendor_note);
	c.Bind("vendor_why", &vendor_why);
	c.Bind("get_dlss", &get_dlss);
	c.Bind("get_fsr4", &get_fsr4);
	c.Bind("get_xess", &get_xess);
	c.Bind("vendor_row", &vendor_row);
	// footer hints: by the label on the button, as confirm and back in handle() go
	c.BindFunc("glyph_ok", [this](Rml::Variant& v) { v = Rml::String(prompts == 4 ? "gen:glyph?n=enter" : prompts == 2 ? "gen:glyph?n=cross" : "gen:glyph?n=a"); });
	c.BindFunc("glyph_back", [this](Rml::Variant& v) { v = Rml::String(prompts == 4 ? "gen:glyph?n=esc" : prompts == 2 ? "gen:glyph?n=circle" : "gen:glyph?n=b"); });
	// the settings' sections (Q / E, the shoulder buttons) and a row's value (the arrow keys, the d-pad)
	c.BindFunc("glyph_tab_l", [this](Rml::Variant& v) { v = Rml::String(prompts == 4 ? "gen:glyph?n=key&t=Q" : prompts == 1 ? "gen:glyph?n=bumper&t=L" : prompts == 2 ? "gen:glyph?n=bumper&t=L1" : "gen:glyph?n=bumper&t=LB"); });
	c.BindFunc("glyph_tab_r", [this](Rml::Variant& v) { v = Rml::String(prompts == 4 ? "gen:glyph?n=key&t=E" : prompts == 1 ? "gen:glyph?n=bumper&t=R" : prompts == 2 ? "gen:glyph?n=bumper&t=R1" : "gen:glyph?n=bumper&t=RB"); });
	c.BindFunc("glyph_change", [this](Rml::Variant& v) { v = Rml::String(prompts == 4 ? "gen:glyph?n=arrows" : "gen:glyph?n=dpad"); });
	auto arg_int = [](const Rml::VariantList& a, size_t i) { return i < a.size() ? a[i].Get<int>() : 0; };
	c.BindEventCallback("go", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList& a) {
		if (!a.empty())
			go(a[0].Get<Rml::String>());
	});
	c.BindEventCallback("play", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) { want_play = true; });
	c.BindEventCallback("menu", [this, arg_int](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList& a) {
		const int i = arg_int(a, 0);
		if (i < 0 || i >= int(menu.size()))
			return;
		const std::string act = menu[size_t(i)].action;
		if (act == "play")
			want_play = true;
		else if (act == "update")
		{
			if (!runner.running())
				update::start(paths);
			else
				go(job == Job::verify ? "setup" : "build");   // not over a job that runs: the job, as Play shows it
		}
		else if (act == "quit")
			running = false;
		else
			go(act == "build" && runner.running() && job == Job::verify ? "setup" : act);   // (a dump check shows on the dump screen)
	});
	c.BindEventCallback("update", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) {
		if (!runner.running())
			update::start(paths);
	});
	c.BindEventCallback("quit", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) { running = false; });
	c.BindEventCallback("tab", [this, arg_int](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList& a) { set_tab(arg_int(a, 0)); });
	c.BindEventCallback("convert_textures", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) { convert_textures(); });
	c.BindEventCallback("switch_textures", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) { switch_textures(); });
	c.BindEventCallback("remove_textures", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) { remove_textures(); });
	c.BindEventCallback("get_dlss", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) { get_runtimes("nvidia"); });
	c.BindEventCallback("get_fsr4", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) { get_runtimes("amd"); });
	c.BindEventCallback("get_xess", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) { get_runtimes("intel"); });
	c.BindEventCallback("create_shortcut", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) {
		// the release's own launcher at the top, which an update keeps in place; a checkout without one: this program
		std::string top = paths.repo + "/" PROJECT_LAUNCHER AG_EXE, said;
		const char* desktop = SDL_GetUserFolder(SDL_FOLDER_DESKTOP);
		create_shortcut(desktop ? desktop : "", is_program(top) ? top : paths.self, icon_file.empty() ? paths.ui + "/img/icon.png" : icon_file, &said);
		shortcut_note = said;
		model.DirtyVariable("shortcut_note");
	});
	c.BindEventCallback("browse", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList& a) { browse(a.empty() ? "" : a[0].Get<Rml::String>()); });
	c.BindEventCallback("check_dump", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) { check_dump(); });
	c.BindEventCallback("toggle_move", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) {
		move_dump = !move_dump;
		model.DirtyVariable("move_dump");
	});
	c.BindEventCallback("toggle_accept_modified", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) {
		if (runner.running())
			return;
		accept_modified = !accept_modified;
		model.DirtyVariable("accept_modified");
		check_dump();    // the verdict depends on it
	});
	c.BindEventCallback("start_build", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) { start_build(); });
	c.BindEventCallback("stop_build", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) { runner.stop(); });
	c.BindEventCallback("toggle_log", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) {
		show_log = !show_log;
		model.DirtyVariable("show_log");
	});
	c.BindEventCallback("open_mods", [this](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList&) {
		SetupState st = SetupState::read(paths.build);
		std::string dir = st.mods_dir.empty() ? paths.mods : st.mods_dir;
		make_dir(dir);
		SDL_OpenURL(((dir[0] == '/' ? "file://" : "file:///") + dir).c_str());   // file:///C:/... on Windows
	});
	c.BindEventCallback("toggle_mod", [this, arg_int](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList& a) { toggle_mod(arg_int(a, 0)); });
	c.BindEventCallback("setting", [this, arg_int](Rml::DataModelHandle, Rml::Event&, const Rml::VariantList& a) {
		step_setting(arg_int(a, 0), arg_int(a, 1));
	});
	GameApp::bind(*this, c);
	model = c.GetModelHandle();
	GameApp::refresh(*this);
}

int App::run()
{
	double drawn_at = 0;
	bool animated = false;                       // the game's own part draws again
	bool input = false;                          // since the last frame: drawn at the next refresh, not after the idle wait
	while (running)
	{
		SDL_Event ev;
		// one frame per display refresh: an animation asks RmlUi for the next frame at once, and mailbox does not wait
		const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window));
		const double frame = 1 / double(mode && mode->refresh_rate > 0 ? mode->refresh_rate : 60);
		const int due = std::max(0, int(std::ceil((drawn_at + frame - now_seconds()) * 1000)));
		const int wait = input || animated || ctx->GetNextUpdateDelay() <= 0 ? due : runner.running() ? 30 : 50;
		if (SDL_WaitEventTimeout(&ev, wait))
		{
			input = true;
			handle(ev);
			while (running && SDL_PollEvent(&ev))
				handle(ev);
		}
		tick();
		animated = GameApp::tick(*this);
		std::string tag, message;    // --play waits up to 5 s for the update check: an update keeps the launcher open (play())
		if (want_play && (!play_only || after_switch || SDL_GetTicks() >= 5000 || update::state(tag, message) != update::State::checking))
		{
			want_play = false;
			play();
		}
		if (now_seconds() < drawn_at + frame)
			continue;
		drawn_at = now_seconds();
		input = false;
		draw();
	}
	if (runner.running())
		runner.stop();                       // the build resumes from this step next time
	release_window();
	SDL_DestroyWindow(window);
	window = nullptr;
	close_log();
	SDL_Quit();
	std::string tag, message;
	if (update::state(tag, message) == update::State::done)
		update::restart(paths);
	return 0;
}

// the control an element is in or is (a row around its arrows, a button), or none
static Rml::Element* control_of(Rml::Element* e)
{
	while (e && e->GetComputedValues().tab_index() != Rml::Style::TabIndex::Auto)
		e = e->GetParentNode();
	return e;
}

void App::draw()
{
	ctx->Update();
	const bool placed = want_focus;              // a screen or a tab opened: its own sound, not a move's
	if (want_focus)
	{
		want_focus = false;
		focus_first();
		ctx->Update();
	}
	if (Rml::Element* f = control_of(ctx->GetFocusElement()); f != last_focus)
	{                                            // keys, d-pad and hover all move the focus: one tick for each (issue 141)
		if (f && !placed)
			sound(0);
		last_focus = f;                          // compared only, never used: the element may be gone by then
		if (const int i = f && screen == "title" ? f->GetAttribute<int>("menu-idx", -1) : -1; i >= 0 && i < int(menu.size()) && menu[size_t(i)].action != menu_focus)
		{
			menu_focus = menu[size_t(i)].action;
			model.DirtyVariable("menu_focus");
			ctx->Update();
		}
	}
	auto failed = [this](const char* what) {
		if (!draw_err_logged)
			log_line("launcher: %s failed: %s", what, SDL_GetError());
		draw_err_logged = true;
	};
	SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(gpu);
	if (!cmd)
		return failed("SDL_AcquireGPUCommandBuffer");
	SDL_GPUTexture* target = nullptr;
	Uint32 w = 0, h = 0;
	const bool ok = SDL_WaitAndAcquireGPUSwapchainTexture(cmd, window, &target, &w, &h);
	if (!ok || !target)
	{                                            // no target alone is no error: the window is hidden or minimised
		if (!ok)
			failed("SDL_WaitAndAcquireGPUSwapchainTexture");
		SDL_CancelGPUCommandBuffer(cmd);
		return;
	}
	render_to(cmd, target, w, h);
	SDL_SubmitGPUCommandBuffer(cmd);
}

void App::render_to(SDL_GPUCommandBuffer* cmd, SDL_GPUTexture* target, Uint32 w, Uint32 h)
{
	SDL_GPUColorTargetInfo clear{};
	clear.texture = target;
	clear.clear_color = {238 / 255.f, 237 / 255.f, 242 / 255.f, 1};   // pearl, the screens' ground
	clear.load_op = SDL_GPU_LOADOP_CLEAR;
	clear.store_op = SDL_GPU_STOREOP_STORE;
	if (SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &clear, 1, nullptr))
		SDL_EndGPURenderPass(pass);
	render->BeginFrame(cmd, target, w, h);
	ctx->Render();
	render->EndFrame();
}

// LAUNCHER_SHOT=<file.png>: the screen at its layout size, drawn off screen (a .bmp's bytes with an SDL before 3.4)
void App::save_shot(const char* path)
{
	const Uint32 w = Uint32(LAYOUT_W), h = Uint32(LAYOUT_H);
	ctx->SetDimensions({int(w), int(h)});
	ctx->SetDensityIndependentPixelRatio(1);
	ctx->Update();
	focus_first();
	for (int i = 0; i < 10; i++)                 // past the screen's fade-in (RmlUi takes an animation on by 0.1 s at most)
	{
		SDL_Delay(40);
		ctx->Update();
	}
	const SDL_GPUTextureFormat fmt = SDL_GetGPUSwapchainTextureFormat(gpu, window);
	SDL_GPUTextureCreateInfo ti{};
	ti.type = SDL_GPU_TEXTURETYPE_2D;
	ti.format = fmt;
	ti.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
	ti.width = w;
	ti.height = h;
	ti.layer_count_or_depth = 1;
	ti.num_levels = 1;
	SDL_GPUTransferBufferCreateInfo bi{};
	bi.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
	bi.size = w * h * 4;
	SDL_GPUTexture* tex = SDL_CreateGPUTexture(gpu, &ti);
	SDL_GPUTransferBuffer* buf = SDL_CreateGPUTransferBuffer(gpu, &bi);
	SDL_GPUCommandBuffer* cmd = tex && buf ? SDL_AcquireGPUCommandBuffer(gpu) : nullptr;
	bool ok = false;
	if (cmd)
	{
		render_to(cmd, tex, w, h);
		SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
		SDL_GPUTextureRegion src{};
		src.texture = tex;
		src.w = w;
		src.h = h;
		src.d = 1;
		SDL_GPUTextureTransferInfo dst{};
		dst.transfer_buffer = buf;
		SDL_DownloadFromGPUTexture(copy, &src, &dst);
		SDL_EndGPUCopyPass(copy);
		if (SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd))
		{
			SDL_WaitForGPUFences(gpu, true, &fence, 1);
			SDL_ReleaseGPUFence(gpu, fence);
		}
		if (void* mem = SDL_MapGPUTransferBuffer(gpu, buf, false))
		{
			const bool bgra = fmt == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM || fmt == SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB;
			SDL_Surface* s = SDL_CreateSurfaceFrom(int(w), int(h), bgra ? SDL_PIXELFORMAT_BGRA32 : SDL_PIXELFORMAT_RGBA32, mem, int(w * 4));
#if SDL_VERSION_ATLEAST(3, 4, 0)
			ok = s && SDL_SavePNG(s, path);
#else
			ok = s && SDL_SaveBMP(s, path);
#endif
			SDL_DestroySurface(s);
			SDL_UnmapGPUTransferBuffer(gpu, buf);
		}
	}
	if (!ok)
		std::fprintf(stderr, "launcher: no picture written to %s: %s\n", path, SDL_GetError());
	SDL_ReleaseGPUTransferBuffer(gpu, buf);
	SDL_ReleaseGPUTexture(gpu, tex);
}

void App::rescale()
{
	int pw = 0, ph = 0;
	SDL_GetWindowSizeInPixels(window, &pw, &ph);
	if (pw <= 0 || ph <= 0)
		return;
	ctx->SetDimensions({pw, ph});
	// the screens are laid out for 1280 x 800 dp and grow and shrink with the window, as a game's menus do
	ctx->SetDensityIndependentPixelRatio(std::max(0.25f, std::min(pw / LAYOUT_W, ph / LAYOUT_H)));
}

void App::focus_first()
{
	Rml::ElementDocument* doc = ctx->GetDocument(0);
	if (!doc)
		return;
	Rml::ElementList list;
	doc->GetElementsByClassName(list, "autofocus");                // the other screens' are there too, hidden (data-if)
	for (Rml::Element* e : list)
		if (e->IsVisible(true) && e->Focus(true))
		{
			e->ScrollIntoView(true);                       // a scrolled list (settings) back to its top for the new tab,
			e->GetParentNode()->SetScrollTop(0);           // its padding too
			return;
		}
}

// ---------------------------------------------------------------------------------------------------- input
void App::prompts_read()
{
	const std::string shown = ini_get(paths.config + "/controllers.ini", "general", "button_prompts", "auto");
	const int f = shown == "switch" ? 1 : shown == "playstation" ? 2 : shown == "xbox" ? 3 : shown == "keyboard" ? 4 : 0;
	prompts_fixed = false;
	if (f)
		prompts_use(f);
	else if (!pads.empty())
		prompts_use(pads.back());
	else
		prompts_use(4);
	prompts_fixed = f != 0;
}

void App::prompts_use(int family)
{
	if (prompts_fixed || family == prompts)
		return;
	prompts = family;
	if (model)
	{
		for (const char* g : {"prompts", "glyph_ok", "glyph_back", "glyph_tab_l", "glyph_tab_r", "glyph_change"})
			model.DirtyVariable(g);
	}
}

void App::prompts_use(SDL_Gamepad* pad)
{
	if (!pad)
		return;
	const SDL_GamepadType t = SDL_GetGamepadType(pad);
	const SDL_GamepadButtonLabel south = SDL_GetGamepadButtonLabel(pad, SDL_GAMEPAD_BUTTON_SOUTH);
	prompts_use(t == SDL_GAMEPAD_TYPE_PS3 || t == SDL_GAMEPAD_TYPE_PS4 || t == SDL_GAMEPAD_TYPE_PS5 ? 2
		: t == SDL_GAMEPAD_TYPE_XBOX360 || t == SDL_GAMEPAD_TYPE_XBOXONE ? 3
		: t >= SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO && t <= SDL_GAMEPAD_TYPE_GAMECUBE ? 1
		: south == SDL_GAMEPAD_BUTTON_LABEL_CROSS ? 2 : south == SDL_GAMEPAD_BUTTON_LABEL_A ? 3 : 1);   // a Steam Deck, any other: by its bottom button
}

// Steam (a Steam Deck above all) can send one press twice: from its virtual pad and the real one, or from a pad and as a
// key of the desktop's layout. True for the second: the same key from another source (pad 0: the keyboard) within 60 ms.
bool App::mirrored(Rml::Input::KeyIdentifier k, SDL_JoystickID pad)
{
	const Uint64 now = SDL_GetTicks();
	if (k == nav_key && pad != nav_pad && now - nav_ms < 60)
		return true;
	nav_key = k, nav_pad = pad, nav_ms = now;
	return false;
}

void App::handle(SDL_Event& ev)
{
	switch (ev.type)
	{
	case SDL_EVENT_QUIT: running = false; return;
	case SDL_EVENT_GAMEPAD_ADDED:
		if (SDL_Gamepad* p = SDL_OpenGamepad(ev.gdevice.which))
		{
			pads.push_back(p);
			prompts_use(p);
		}
		refresh_title();
		return;
	case SDL_EVENT_GAMEPAD_REMOVED:
		for (auto it = pads.begin(); it != pads.end();)
			it = SDL_GetGamepadID(*it) == ev.gdevice.which ? (SDL_CloseGamepad(*it), pads.erase(it)) : it + 1;
		if (pads.empty())
			prompts_use(4);
		refresh_title();
		return;
	case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
	{
		SDL_Gamepad* pad = SDL_GetGamepadFromID(ev.gbutton.which);
		prompts_use(pad);
		auto button = SDL_GamepadButton(ev.gbutton.button);
		SDL_GamepadButtonLabel label = pad ? SDL_GetGamepadButtonLabel(pad, button) : SDL_GAMEPAD_BUTTON_LABEL_UNKNOWN;
		using namespace Rml::Input;
		KeyIdentifier k = KI_UNKNOWN;
		// confirm and back by what the button says on it: A / cross, B / circle (A is on the right on a Nintendo pad)
		if (label == SDL_GAMEPAD_BUTTON_LABEL_A || label == SDL_GAMEPAD_BUTTON_LABEL_CROSS)
			k = KI_RETURN;
		else if (label == SDL_GAMEPAD_BUTTON_LABEL_B || label == SDL_GAMEPAD_BUTTON_LABEL_CIRCLE)
			k = KI_ESCAPE;
		else if (button == SDL_GAMEPAD_BUTTON_DPAD_UP)
			k = KI_UP;
		else if (button == SDL_GAMEPAD_BUTTON_DPAD_DOWN)
			k = KI_DOWN;
		else if (button == SDL_GAMEPAD_BUTTON_DPAD_LEFT)
			k = KI_LEFT;
		else if (button == SDL_GAMEPAD_BUTTON_DPAD_RIGHT)
			k = KI_RIGHT;
		else if (button == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER)
			k = KI_Q;
		else if (button == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER)
			k = KI_E;
		if (k == KI_UNKNOWN || mirrored(k, ev.gbutton.which))
			return;
		if (k == KI_ESCAPE)
			back();
		else
			key(k);
		return;
	}
	case SDL_EVENT_GAMEPAD_AXIS_MOTION:
		if (std::abs(int(ev.gaxis.value)) > 16384)            // past half, as the game: a drifting stick is not use
			prompts_use(SDL_GetGamepadFromID(ev.gaxis.which));
		return;
	case SDL_EVENT_MOUSE_BUTTON_DOWN:
		prompts_use(4);
		if (ev.button.button == SDL_BUTTON_LEFT && hint_click(ev.button.x * SDL_GetWindowPixelDensity(window)))
			return;
		break;
	case SDL_EVENT_KEY_DOWN:
	{
		Rml::Input::KeyIdentifier k = RmlSDL::ConvertKey(int(ev.key.key));
		if (mirrored(k, 0))
			return;
		prompts_use(4);
		if (Rml::Element* f = ctx->GetFocusElement(); f && f->GetTagName() == "input")
			typed = true;                        // keys into the dump folder's box: the mouse leaves its focus there (hover_focus)
		if (k == Rml::Input::KI_ESCAPE)
		{
			back();
			return;
		}
		if (key(k))
			return;
		break;
	}
	default: break;
	}
	RmlSDL::InputEventHandler(ctx, window, ev);
	if (ev.type == SDL_EVENT_MOUSE_MOTION)
		hover_focus();
	// a click into the dump folder's box, or an IME's text, is using it too: the mouse leaves its focus there
	if (Rml::Element* f = ctx->GetFocusElement(); (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN || ev.type == SDL_EVENT_TEXT_INPUT) && f && f->GetTagName() == "input")
		typed = true;
	if (ev.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED || ev.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED)
		rescale();
}

// a click on a hint of the bottom row presses its key (issue 197). RmlUi never sees the click: it would move the focus
// to the hint, and the keys act on the focused control. x: the pointer, in the context's pixels.
bool App::hint_click(float x)
{
	Rml::Element* e = ctx->GetHoverElement();
	while (e && !e->HasAttribute("key"))
		e = e->GetParentNode();
	if (!e)
		return false;
	using namespace Rml::Input;
	const Rml::String k = e->GetAttribute<Rml::String>("key", "");
	if (k == "back")
		back();
	else if (k == "change")                      // one glyph for both ways: its left half steps back, the rest (and the word) on
	{
		Rml::Element* g = e->GetFirstChild();
		key(g && x < g->GetAbsoluteOffset(Rml::BoxArea::Border).x + g->GetOffsetWidth() / 2 ? KI_LEFT : KI_RIGHT);
	}
	else
		key(k == "q" ? KI_Q : k == "e" ? KI_E : KI_RETURN);
	return true;
}

// the control under the mouse takes the focus (not shown as the keys' focus), so one row is lit, not the hovered one and
// the one the keys left, and the keys go on from where the mouse is. Not once the dump folder's box is in use (typed).
void App::hover_focus()
{
	Rml::Element* h = control_of(ctx->GetHoverElement());
	Rml::Element* f = control_of(ctx->GetFocusElement());
	if (h && h != f && h->IsVisible(true) && h->GetTagName() != "input" && !(typed && f && f->GetTagName() == "input"))
		h->Focus(false);
}

// keys with a meaning of their own here; true when used. The rest go to RmlUi (arrows move the focus: `nav`).
bool App::key(Rml::Input::KeyIdentifier k)
{
	using namespace Rml::Input;
	Rml::Element* focus = ctx->GetFocusElement();
	// a click focuses what is under the pointer (a row's arrow, a switch's knob): the keys act for the control around it
	Rml::Element* control = focus;
	while (control && control->GetComputedValues().tab_index() != Rml::Style::TabIndex::Auto)
		control = control->GetParentNode();
	// a focused button that data-if hid (Stop when the build ends) leaves the focus on its parent, in no control: the keys
	// that move or press take it back, to the other button of the converted textures' row (its Remove hid itself, or its
	// words were clicked), else to the screen's first control
	if (!control || !control->IsVisible(true))
	{
		if (k == KI_UP || k == KI_DOWN || k == KI_RETURN || k == KI_NUMPADENTER)
		{
			Rml::Element* row = focus;
			while (row && !row->IsClassSet("tex"))
				row = row->GetParentNode();
			Rml::ElementList side;
			if (row)
				row->GetElementsByClassName(side, "side");
			for (Rml::Element* e : side)
				if (e->IsVisible(true) && e->Focus(true))
					return true;
			focus_first();
			return true;
		}
		focus = control = nullptr;
	}
	bool editing = focus && focus->GetTagName() == "input";
	if ((k == KI_RETURN || k == KI_NUMPADENTER) && focus && !editing && focus != ctx->GetDocument(0))
	{
		focus->Click();
		return true;
	}
	if ((k == KI_LEFT || k == KI_RIGHT) && control && control->IsClassSet("side"))     // buttons side by side in a row
	{
		Rml::Element* e = control;
		do
			e = k == KI_LEFT ? e->GetPreviousSibling() : e->GetNextSibling();
		while (e && !(e->IsClassSet("side") && e->IsVisible(true)));
		if (e)
			e->Focus(true);
		return true;
	}
	if ((k == KI_Q || k == KI_E) && screen == "settings" && !editing)
	{
		set_tab(tab + (k == KI_Q ? -1 : 1));
		return true;
	}
	if ((k == KI_LEFT || k == KI_RIGHT) && control && control->IsClassSet("setting"))
	{
		step_setting(std::atoi(control->GetAttribute<Rml::String>("index", "0").c_str()), k == KI_LEFT ? -1 : 1);
		return true;
	}
	ctx->ProcessKeyDown(k, RmlSDL::GetKeyModifierState());
	ctx->ProcessKeyUp(k, RmlSDL::GetKeyModifierState());
	return true;
}

void App::back()
{
	Rml::Element* focus = ctx->GetFocusElement();
	if (focus && focus->GetTagName() == "input")
	{
		focus->Blur();
		return;
	}
	if (screen != "title")
		go("title");
}

// ---------------------------------------------------------------------------------------------------- screens
void App::go(const Rml::String& to)
{
	if (to != screen && !screen.empty() && !std::getenv("LAUNCHER_SCREEN"))
	{                                      // the screen on show leaves first (its animations); tick() opens the next one
		next_screen = to;
		if (!leaving)
			sound(to == "title" ? 2 : 1);
		if (!leaving) { leaving = true; leave_at = system->GetElapsedTime(); model.DirtyVariable("leaving"); }
		return;
	}
	go_now(to);
}
void App::go_now(const Rml::String& to)
{
	leaving = false;
	typed = false;
	model.DirtyVariable("leaving");
	screen = to;
	if (to == "title")
		refresh_title();
	else if (to == "mods")
		refresh_mods();
	else if (to == "settings")
		refresh_settings();
	else if (to == "build")
		refresh_build();
	model.DirtyVariable("screen");
	want_focus = true;
}

void App::refresh_title()
{
	built = file_exists(paths.build + "/" + GAME_EXE) && file_exists(paths.build + "/" + GAME_LIB) &&
		file_exists(paths.repo + "/targets/exefs/main.elf");
	std::string built_version;
	std::getline(std::ifstream(paths.build + "/" BUILT_VERSION), built_version);
	// the game is built on the player's PC, so new launcher files (auto-update or unpacked by hand) leave an old game in build/ [issue 22]
	// CI test builds ("dev-<sha>") are packaged like releases too; only a local source build ("dev build") skips the check [issue 182]
	stale = built && std::strcmp(AG_VERSION, "dev build") != 0 && built_version != AG_VERSION;
	mods_on = 0;
	mod_gone.clear();
	const SetupState st = SetupState::read(paths.build);
	std::string mods_err;
	for (const ModEntry& m : list_mods(paths, st.mods_dir.empty() ? paths.mods : st.mods_dir, mods_err, &mod_gone))
		mods_on += m.on;
	if (!built || stale)
		mod_gone.clear();              // the rebuild takes it out anyway
	stale |= !mod_gone.empty();
	status_bad = false;
	std::string tag, message;
	const update::State us = update::state(tag, message);
	update_tag = us == update::State::available || us == update::State::failed ? tag : "";
	// the message band: one sentence on where things stand
	when_built.clear();
	if (built)
	{
		struct stat st;
		char when[64] = "";
		if (stat((paths.build + "/" + GAME_LIB).c_str(), &st) == 0)
			if (const std::tm* tm = std::localtime(&st.st_mtime))
				std::strftime(when, sizeof when, "%e %b", tm);
		when_built = when[0] == ' ' ? when + 1 : when;
	}
	if (us == update::State::working)
	{
		status_line = message;
	}
	else if (us == update::State::failed)
	{
		status_bad = true;
		status_line = message;
	}
	else if (runner.running() && (job == Job::build || (job == Job::textures && !stale)))
	{
		status_line = job == Job::textures ? "Converting textures. Play stops it and starts the game."
			: built ? "Building. Play shows how far it is." : "Building. Close the window any time; it resumes.";
	}
	else if (stale)
	{
		status_line = mod_gone.empty() ? "Now " AG_VERSION ". Rebuild before you play."
			: "The deleted mod " + mod_gone + " is still built in. Rebuild before you play.";
	}
	else if (returned_code > 0)
	{
		status_bad = true;
		status_line = "The game stopped with exit code " + std::to_string(returned_code) + ". Its log is in " + (paths.data.empty() ? "build/run." : paths.logs + ".");
	}
	else if (built && us == update::State::available)
	{
		status_line = tag + " is out. Update installs it; Play starts this version.";
	}
	else if (built)
	{
		status_line = "Ready to play.";
	}
	else
	{
		status_line = "Set up the build to play.";
	}
	footer_info = std::string(AG_VERSION) + (pads.empty() ? " · Keyboard and mouse" : " · Controller connected");
	if (built)
	{
		footer_info += " · Built " + when_built;
		if (mods_on)
			footer_info += ", " + std::to_string(mods_on) + (mods_on == 1 ? " mod on" : " mods on");
	}
	version = AG_VERSION;
	// the staircase of bars
	menu.clear();
	if (built)
		menu.push_back({"Play", "", "play", false});
	else
		menu.push_back({"Set up", "", "setup", false});
	if (!update_tag.empty() && us != update::State::working)
		menu.push_back({"Update", update_tag, "update", false});
	menu.push_back({"Mods", "", "mods", false});
	menu.push_back({"Settings", "", "settings", false});
	if (built)
	{
		menu.push_back({"Rebuild", "", "build", false});
		menu.push_back({"Change dump", "", "setup", false});
	}
	menu.push_back({"Quit", "", "quit", true});
	model.DirtyVariable("built");
	model.DirtyVariable("stale");
	model.DirtyVariable("status_bad");
	model.DirtyVariable("status_line");
	model.DirtyVariable("footer_info");
	model.DirtyVariable("mods_on");
	model.DirtyVariable("when_built");
	model.DirtyVariable("update_tag");
	model.DirtyVariable("menu");
	model.DirtyVariable("version");
}

void App::refresh_build()
{
	if (job == Job::textures && runner.running())
	{
		building = true;
		converting = true;
		progress = runner.to_compile > 0 ? float(runner.compiled) / float(runner.to_compile) : 0;
		percent = int(progress * 100 + .5f);
		phase = "converting textures";
		build_aside = "file " + std::to_string(runner.compiled) + " of " + std::to_string(runner.to_compile) + " · " + minutes(now_seconds() - runner.started_at) + " so far";
		build_line = stale ? "Converting textures. Stop it to rebuild; Settings starts it again later."
			: "Converting textures. Play stops it; Settings starts it again later.";
		log.clear();
		for (size_t i = runner.lines.size() > 6 ? runner.lines.size() - 6 : 0; i < runner.lines.size(); i++)
			log.push_back(runner.lines[i]);
		for (const char* v : {"progress", "percent", "building", "converting", "phase", "build_aside", "build_line", "log", "build_error"})
			model.DirtyVariable(v);
		return;
	}
	const SetupState st = SetupState::read(paths.build);
	const auto& all = BuildRunner::steps();
	const bool run = job == Job::build && runner.running();
	const int cur = run ? step_index(runner.current) : -1;
	auto is_done = [&](const std::string& s) {
		const bool ran = std::find(runner.done.begin(), runner.done.end(), s) != runner.done.end();
		if (run)
			return cur >= 0 ? step_index(s) < cur : ran;
		return st.has(s) || ran;
	};
	progress = 0;
	for (const std::string& s : all)
		if (is_done(s))
			progress += weight(s);
	if (run && runner.to_compile > 0)            // compile, and convert from a package
		progress += weight(runner.current) * runner.compiled / runner.to_compile;
	const bool complete = !run && std::all_of(all.begin(), all.end(), is_done);
	if (complete)
		progress = 1;
	progress = std::clamp(progress, 0.f, 1.f);
	percent = int(progress * 100 + .5f);

	steps.clear();
	for (const Group& g : groups())
	{
		StepRow r{g.num, g.name, g.note, "", "wait"};
		bool all_done = std::all_of(g.steps.begin(), g.steps.end(), is_done);
		bool here = run && std::find(g.steps.begin(), g.steps.end(), runner.current) != g.steps.end();
		bool failed = !run && std::find(g.steps.begin(), g.steps.end(), runner.failed) != g.steps.end();
		if (failed)
		{
			r.state = "fail";
			r.right = "Stopped";
		}
		else if (here)
		{
			r.state = "run";
			if (runner.to_compile > 0)
				r.note = std::to_string(runner.compiled) + " of " + std::to_string(runner.to_compile) + " files";
			r.right = phase_of(runner.current);
		}
		else if (all_done)
		{
			r.state = "done";
			std::string t;
			for (const std::string& s : g.steps)
				if (runner.took.count(s))
					t = runner.took.at(s);
			r.right = g.steps.size() == 1 && !t.empty() ? t : "Done";
		}
		else
			r.right = run ? "Next" : "";
		steps.push_back(r);
	}
	if (const char* d = std::getenv("LAUNCHER_BUILD_DEMO"))     // test aid: the first n stages done, the next running
	{
		const int n = std::atoi(d);
		for (int i = 0; i < int(steps.size()); i++)
			steps[i].state = i < n ? "done" : i == n ? "run" : "wait";
		progress = std::clamp(float(n) / float(steps.size()) + 0.1f, 0.f, 1.f);
		percent = int(progress * 100 + .5f);
	}
	building = run;
	converting = false;
	phase = run ? phase_of(runner.current) : complete ? "ready" : !runner.failed.empty() ? "stopped" : progress > 0 ? "paused" : "not started";
	build_aside = run ? "step " + std::to_string(std::max(cur, 0) + 1) + " of " + std::to_string(BuildRunner::steps().size()) + " · " + minutes(now_seconds() - runner.started_at) + " so far" : phase;
	if (run)
	{
		std::string doing = phase_of(runner.current);
		doing[0] = char(std::toupper(static_cast<unsigned char>(doing[0])));
		if (runner.to_compile > 0)
			doing += " " + std::to_string(runner.compiled) + " of " + std::to_string(runner.to_compile) + " files";
		build_line = doing + ". Close the window any time; it resumes.";
	}
	else
		build_line = complete ? (!mod_gone.empty() ? "Built with a mod you deleted. Rebuild to play." : stale ? "Built by an older version. Rebuild to play." : "Built from your dump. Ready to play.")
			: !runner.failed.empty() ? "The build stopped. Show the log to see why, then build again." :
			progress > 0 ? "Paused part way. Build to go on from where it stopped." : "Not built yet.";
	log.clear();
	if (job == Job::build || !runner.lines.empty())
		for (size_t i = runner.lines.size() > 6 ? runner.lines.size() - 6 : 0; i < runner.lines.size(); i++)
			log.push_back(runner.lines[i]);
	for (const char* v : {"progress", "percent", "steps", "building", "converting", "phase", "build_aside", "build_line", "log", "build_error"})
		model.DirtyVariable(v);
}

void App::refresh_mods()
{
	SetupState st = SetupState::read(paths.build);
	std::string error;
	mod_entries = list_mods(paths, st.mods_dir.empty() ? paths.mods : st.mods_dir, error);
	mods.clear();
	int on = 0, code_on = 0;
	for (const ModEntry& m : mod_entries)
	{
		mods.push_back({m.label, m.note.empty() ? (m.code ? (m.live ? (m.data ? "Code patches and data files, switched in the game too" : "Code patches, switched in the game too")
			: (m.data ? "Code patches and data files" : "Code patches")) : "Data files, read at start") : m.note,
			m.builtin ? "BUILT-IN" : m.code ? (m.data ? "CODE + DATA" : "CODE") : "DATA", m.on});
		on += m.on;
		code_on += m.on && m.code;
	}
	mods_error = error;
	mods_summary = mods.empty() ? "No mods found." : std::to_string(on) + (on == 1 ? " mod on, " : " mods on, ") + std::to_string(code_on) +
		" of them in code. A code mod built in once also switches in the game (PC Settings, Mods); others rebuild part of the game." GAME_MODS_NOTE;
	for (const char* v : {"mods", "mods_error", "mods_summary", "mods_rebuild"})
		model.DirtyVariable(v);
}

void App::toggle_mod(int index)
{
	if (index < 0 || index >= int(mod_entries.size()))
		return;
	ModEntry& m = mod_entries[size_t(index)];
	m.on = !m.on;
	ini_set(paths.config + "/mods.ini", "mods", m.key, m.on ? "on" : "off");
	if (m.code && !m.live)
		mods_rebuild = true;
	refresh_mods();
	sound(0);
}

// bumped: the row just changed, the only one whose value nudges. RmlUi starts an element's animations again whenever a
// data view that names them is run (its "same value?" test never passes for 'animation'), so only what changed is
// marked dirty here: the rows' way in names tab and row_count, and those are left alone when a value changes.
void App::refresh_settings(int bumped)
{
	for (int n = 0; n < 64; n++)
		if (n != bumped)
			bump_count[n] = 0;
	settings.clear();
	const auto& defs = setting_defs();
	for (size_t n = 0; n < defs.size(); n++)
	{
		const SettingDef& d = defs[n];
		if (d.tab != tab || !game_row(d.key) || (!PROJECT_REPO[0] && !std::strcmp(d.key, "check_updates")))   // no repository to update from: nothing to switch
			continue;
		std::string v = read_setting(paths.config, d);
		int i = option_index(d, v);
		std::string shown = i >= 0 ? d.options[size_t(i)].second : v;
		if (i < 0 && !std::strcmp(d.key, "frame_rate"))
		{
			char* e = nullptr;
			long fps = std::strtol(v.c_str(), &e, 10);
			if (e != v.c_str() && !*e)
				shown = std::to_string(fps <= 0 ? 60 : std::clamp(int(fps), 30, 960)) + " fps";
		}
		if (const int h = same_value(ini_get(paths.config + "/graphics.ini", "", "console_mode", "docked"), "handheld") ? GAME_NATIVE_H_HANDHELD : GAME_NATIVE_H_DOCKED;
			h && i >= 0 && !std::strcmp(d.key, "resolution_scale"))
			shown += " (" + std::to_string(std::lround(std::atof(v.c_str()) * h)) + "p)";
		const int b = n < 64 ? bump_count[n] : 0;   // the value nudges the way it went; two names a direction, so a second change the same way starts it again
		settings.push_back({game_row_text(d.key, 0, d.name), game_row_text(d.key, 1, d.note), shown, int(n),
			b == 0 ? Rml::String("none") : Rml::String("0.25s cubic-out bump-") + (b < 0 ? "l" : "r") + (std::abs(b) % 2 ? "-a" : "-b"), setting_off(paths.config, d)});
	}
	model.DirtyVariable("settings");
	if (row_count != int(settings.size()))
	{
		row_count = int(settings.size());
		model.DirtyVariable("row_count");
	}

	GameApp::refresh(*this);

	// #54: what the converted textures would cost, before they cost it
	namespace fs = std::filesystem;
	const std::string dir = paths.build + "/cache/bc7";
	std::error_code ec;
	const double used = folder_bytes(dir), need = TEX_NEED;
	const double room = double(fs::space(paths.build, ec).available);
	const bool complete = file_exists(dir + "/complete");
	// #136: off keeps the folder (on a hard disk its reads starve the game's own loading); the game reads the key at its start
	const bool on = ini_get(paths.config + "/graphics.ini", "", "bc7_textures", "on") == "on";
	char note[320];
	if (complete && !on)
		std::snprintf(note, sizeof note, "Turned off: %.1f GB kept in build/cache/bc7, and the game decodes textures as it comes to them. Turn them on for less CPU work and shorter stutters where an area starts.", used / 1e9);
	else if (complete)
		std::snprintf(note, sizeof note, "In use: %.1f GB in build/cache/bc7. On a hard disk they can freeze cutscenes: turn them off there. Remove them to get the space back.", used / 1e9);
	else if (room + used < need)
		std::snprintf(note, sizeof note, "Needs about %.0f GB free on this drive, and it has %.1f GB.", need / 1e9, room / 1e9);
	else if (used > 0)
		std::snprintf(note, sizeof note, "Stopped part way, %.1f GB so far of about %.1f GB. Convert starts again, or remove them.", used / 1e9, double(GAME_TEXTURES_GB));
	else
		std::snprintf(note, sizeof note, "Normally made after a build. Takes about %.1f GB of disk (%.0f GB free). Less CPU work while playing, shorter stutters where an area starts.", double(GAME_TEXTURES_GB), room / 1e9);
	tex_note = TEXTURES ? note : "";
	tex_action = !TEXTURES || !built || complete || room + used < need ? "" : "Convert";
	tex_remove = TEXTURES && used > 0;
	tex_switch = !TEXTURES || !complete ? "" : on ? "Turn off" : "Turn on";
	for (const char* v : {"tex_note", "tex_action", "tex_remove", "tex_switch"})
		model.DirtyVariable(v);

	// DLSS on Windows and Linux, FSR 4 and XeSS on Windows (agbuild runtimes has their files)
	VendorFetch& vf = vendor_fetch();
	int gen;    // taken before the files are looked at: a download ending after that is shown at the next tick
	{
		std::lock_guard<std::mutex> l(vf.m);
		gen = vf.gen;
	}
#if defined(_WIN32) || (defined(__linux__) && defined(__x86_64__))
	vendor_row = true;
	const bool dlss = has_dlss(paths.repo);
#else
	const bool dlss = true;
#endif
#ifdef _WIN32
	// (frame generation's amd_fidelityfx_framegeneration_vk.dll is optional, as nvngx_dlssg.dll is for DLSS)
	const bool fsr4 = file_exists(paths.repo + "/amd_fidelityfx_loader_vk.dll") && file_exists(paths.repo + "/amd_fidelityfx_upscaler_vk.dll");
	const bool xess = file_exists(paths.repo + "/libxess.dll");
	std::string ready_s;
	for (const auto& h : {std::make_pair(dlss, "DLSS"), std::make_pair(fsr4, "FSR 4"), std::make_pair(xess, "XeSS")})
		if (h.first)
			ready_s += (ready_s.empty() ? "" : ", ") + std::string(h.second);
	ready_s = ready_s.empty() ? "Not downloaded" : ready_s + (dlss && fsr4 && xess ? ": all ready" : " ready, the rest not downloaded");
	const char* ready = ready_s.c_str();
#else
	const bool fsr4 = true, xess = true;
	const char* ready = dlss ? "DLSS is ready" : "Not downloaded";
#endif
	std::lock_guard<std::mutex> l(vf.m);
	vendor_seen = gen;
	get_dlss = !vf.busy && !dlss;
	get_fsr4 = !vf.busy && !fsr4;
	get_xess = !vf.busy && !xess;
	const bool failed = !vf.busy && !vf.said.empty() && (!dlss || !fsr4 || !xess);
	vendor_why = failed ? vf.said : "";        // the whole reason, in the lead block that wraps; the row's note is one line
	vendor_note = vf.busy ? "Downloading…" : failed ? "Not downloaded: the reason is on the left" : ready;
	for (const char* v : {"vendor_note", "vendor_why", "get_dlss", "get_fsr4", "get_xess", "vendor_row"})
		model.DirtyVariable(v);
}

// Get DLSS / Get FSR 4 / Get XeSS: the player accepted that vendor's licence (the Upscaling tab names it beside the button)
void App::get_runtimes(const char* vendor)
{
	std::vector<std::string> argv = build_command(paths.repo, "runtimes");
	VendorFetch& vf = vendor_fetch();
	{
		std::lock_guard<std::mutex> l(vf.m);
		if (vf.busy)
			return;
		vf.gen++;
		vf.said = argv.empty() ? NO_BUILD_TOOL : "";
		vf.busy = !argv.empty();
	}
	if (argv.empty())
	{
		refresh_settings();    // (after the lock: it takes it too)
		return;
	}
	argv.insert(argv.end(), {"--accept-licenses", vendor});
	std::thread([argv, repo = paths.repo] {
		int code = -1;
		std::string out = run_capture(argv, repo, &code);
		out.erase(out.find_last_not_of("\r\n") + 1);
		std::string last = out.substr(out.find_last_of('\n') + 1);    // npos + 1 = 0: the whole of a one-line answer
		if (last.rfind("runtimes: ", 0) == 0)
			last = last.substr(10);
		VendorFetch& f = vendor_fetch();
		std::lock_guard<std::mutex> l(f.m);
		f.busy = false;
		// (exit 0 with "left as it is": the player's own copy of another set stays, and the row says why nothing came)
		f.said = code ? (last.empty() ? "The download did not start" : last) : last.find("left as it is") != std::string::npos ? last : "";
		f.gen++;
	}).detach();
	refresh_settings();
	sound(0);
}

void App::set_tab(int t)
{
	tab = (t + 5) % 5;
	model.DirtyVariable("tab");
	refresh_settings();
	want_focus = true;
	sound(0);
}

void App::step_setting(int index, int dir)
{
	const auto& defs = setting_defs();
	if (index < 0 || index >= int(defs.size()))
		return;
	const SettingDef& d = defs[size_t(index)];
	if (setting_off(paths.config, d))
		return;
	write_setting(paths.config, d, d.options[size_t(next_option(d, read_setting(paths.config, d), dir))].first);
	if (index < 64)                        // the value nudges the way it went (the row's animation name changes with each count)
		bump_count[index] = (std::abs(bump_count[index]) + 1) * (dir < 0 ? -1 : 1);
	refresh_settings(index);
	prompts_read();
	if (!std::strcmp(d.key, "check_updates"))      // at once, not at the next start
	{
		if (update::enabled(paths))
			update::check(paths);
		else
			update::cancel();
	}
	sound(0);                              // (after the write: switching the sounds on ticks, off does not)
}

// ---------------------------------------------------------------------------------------------------- sounds
// Navigation sounds (issue 141), made here: nothing of the game's, no file. One or two sine notes that die away,
// f2 (0: none) 60 ms after f1; 48 kHz mono.
static std::vector<float> blip(float f1, float f2)
{
	const int rate = 48000, n = rate * (f2 > 0 ? 220 : 90) / 1000;
	std::vector<float> s(static_cast<size_t>(n));
	auto note = [](float f, float t) {           // 2 ms in (no click), then the decay
		return t <= 0 ? 0 : 0.14f * std::sin(6.2831853f * f * t) * std::exp(-t * 45) * std::min(1.f, t * 500);
	};
	for (int i = 0; i < n; i++)
		s[static_cast<size_t>(i)] = note(f1, float(i) / rate) + (f2 > 0 ? note(f2, float(i) / rate - 0.06f) : 0);
	return s;
}
// which: 0 a move or a change, 1 a screen opens, 2 back to the title
void App::sound(int which)
{
	if (ini_get(paths.config + "/launcher.ini", "", "sounds", "on") != "on" || sound_failed)
		return;
	if (!sound_stream)
	{                                            // opened at the first sound: a launcher that only starts the game opens none
		const SDL_AudioSpec spec = {SDL_AUDIO_F32, 1, 48000};
		bool up = false;
#ifdef __linux__
		SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "pulseaudio");   // as the game does (runtime/plat_audio_sdl.c plat_audio_init)
		if (!(up = SDL_InitSubSystem(SDL_INIT_AUDIO)))
			SDL_ResetHint(SDL_HINT_AUDIO_DRIVER);            // no PulseAudio server: SDL's own order
#endif
		if (!(up || SDL_InitSubSystem(SDL_INIT_AUDIO)) || !(sound_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr)))
		{
			sound_failed = true;                 // no audio device: silent, and not tried at every move
			return;
		}
		SDL_ResumeAudioStreamDevice(sound_stream);
	}
	static const std::vector<float> sounds[3] = {blip(1320, 0), blip(880, 1320), blip(1320, 880)};
	const std::vector<float>& s = sounds[which];
	SDL_ClearAudioStream(sound_stream);          // the newest replaces the last: a sweep over the menu does not pile up
	SDL_PutAudioStreamData(sound_stream, s.data(), int(s.size() * sizeof(float)));
	SDL_FlushAudioStream(sound_stream);
}
// before the game: its audio starts from the state it always did (Linux: this process; Windows: no device held behind it)
void App::close_sound()
{
	if (!sound_stream)
		return;
	SDL_DestroyAudioStream(sound_stream);
	sound_stream = nullptr;
	SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

void App::convert_textures()
{
	if (runner.running() || !built)
		return;
	ini_set(paths.config + "/graphics.ini", "", "bc7_textures", "on");
	build_error.clear();
	if (runner.start(paths.repo, {}, "textures"))
		job = Job::textures;
	else
		build_error = start_error(paths.repo);
	go("build");
}

void App::switch_textures()
{
	const std::string ini = paths.config + "/graphics.ini";
	ini_set(ini, "", "bc7_textures", ini_get(ini, "", "bc7_textures", "on") == "on" ? "off" : "on");
	refresh_settings();
}

void App::remove_textures()
{
	if (runner.running())
		return;
	ini_set(paths.config + "/graphics.ini", "", "bc7_textures", "off");
	std::error_code ec;
	std::filesystem::remove_all(paths.build + "/cache/bc7", ec);
	refresh_settings();
}

// ---------------------------------------------------------------------------------------------------- work
static std::string extension(const std::string& path)
{
	const size_t dot = path.find_last_of("./\\");
	std::string ext = dot == std::string::npos || path[dot] != '.' ? "" : path.substr(dot);
	for (char& c : ext)
		c = char(std::tolower(static_cast<unsigned char>(c)));
	return ext;
}

// what: "folder" the dump folder, "game" a package in its place, "update" and "keys" the package's two other files
void App::browse(const std::string& what)
{
	static const SDL_DialogFileFilter game[] = {{"Switch game (.nup, .xci, .nsp)", "nup;xci;nsp"}, {"All files", "*"}};
	static const SDL_DialogFileFilter update[] = {{"Update (.nup, .nsp, .xci)", "nup;nsp;xci"}, {"All files", "*"}};
	static const SDL_DialogFileFilter keys[] = {{"Console keys (prod.keys)", "keys"}, {"All files", "*"}};
	struct Ask { App* app; std::string what; };
	const SDL_DialogFileCallback got = [](void* user, const char* const* list, int) {
		std::unique_ptr<Ask> ask(static_cast<Ask*>(user));
		if (list && list[0])
		{
			std::lock_guard<std::mutex> lock(ask->app->picked_mutex);
			ask->app->picked_path = list[0];
			ask->app->picked_what = ask->what;
			ask->app->picked = true;
		}
	};
	const std::string& now = what == "update" ? update_file : what == "keys" ? keys_file : dump;
	const char* at = !now.empty() ? now.c_str() : dump.empty() ? nullptr : dump.c_str();   // an empty box opens beside the game
	Ask* ask = new Ask{this, what};
	if (const SDL_DialogFileFilter* own = GameApp::filters(what))
		SDL_ShowOpenFileDialog(got, ask, window, own, 2, nullptr, false);
	else if (what == "game" || what == "update" || what == "keys")
		SDL_ShowOpenFileDialog(got, ask, window, what == "game" ? game : what == "update" ? update : keys, 2, at, false);
	else
		SDL_ShowOpenFolderDialog(got, ask, window, at, false);
}

// the dump, its update or its keys were picked or typed (or read from the last build's): they are checked anew, the
// package's rows come and go with it, and an empty keys box gets the prod.keys agbuild finds beside it or in an emulator's folder
void App::dump_changed()
{
	const std::string ext = extension(dump);
	is_nup = ext == ".nup";
	is_package = is_nup || ext == ".xci" || ext == ".nsp";
	const std::vector<std::string> tool = build_command(paths.repo, "find-keys");
	const bool new_dump = dump_seen.rfind(dump + "\n", 0) != 0;    // (an emptied keys box stays empty)
	if (new_dump && is_package && !is_nup && keys_file.empty() && !tool.empty() && file_exists(dump))
	{
		std::vector<std::string> args = tool;
		args.insert(args.end(), {"--dump", dump});
		int code = -1;
		std::string found = run_capture(args, paths.repo, &code);
		found.erase(found.find_last_not_of("\r\n") + 1);
		found.erase(0, found.find_last_of('\n') + 1);    // ld.so may complain about Steam's overlay first, so the path is the last line
		if (code == 0 && file_exists(found))
			keys_file = found;
	}
	verified = false;
	dump_modified = accept_modified = false;    // a new dump is checked as it is
	dump_seen = dump + "\n" + update_file + "\n" + keys_file;
	for (const char* v : {"dump", "update_file", "keys_file", "is_package", "is_nup", "verified", "dump_modified", "accept_modified"})
		model.DirtyVariable(v);
}

// the dump for agbuild setup: the folder, or the package with its update and keys
std::vector<std::string> App::dump_args() const
{
	std::vector<std::string> args = {"--dump", dump};
	if (is_package)                            // an emptied box is said too: left out, agbuild takes the last build's update
		args.push_back("--update=" + update_file);
	if (is_package && !is_nup && !keys_file.empty())
		args.insert(args.end(), {"--keys", keys_file});
	return args;
}

void App::check_dump()
{
	if (runner.running() || dump.empty())
	{
		if (dump.empty())
		{
			checks = {{"Choose your dump folder or game file first", "", "fail"}};
			model.DirtyVariable("checks");
		}
		return;
	}
	if (is_package && !is_nup && keys_file.empty())
	{
		checks = {{"Choose your prod.keys first: this game file is read with your console's keys", "", "fail"}};
		model.DirtyVariable("checks");
		return;
	}
	verified = false;
	checks = {{"Starting the checks", "", "run"}};
	std::vector<std::string> args = dump_args();
	args.insert(args.end(), {"--only", "verify"});
	if (accept_modified)
		args.push_back("--accept-modified");
	if (runner.start(paths.repo, args))
	{
		job = Job::verify;
		checking = true;
	}
	else
		checks = {{start_error(paths.repo), "", "fail"}};
	for (const char* v : {"checks", "checking", "verified"})
		model.DirtyVariable(v);
}

void App::start_build()
{
	if (runner.running())
		return;
	std::vector<std::string> args;
	if (!dump.empty())
		args = dump_args();
	if (move_dump && !is_package)              // (a package is read where it is)
		args.push_back("--move-dump");
	if (accept_modified)
		args.push_back("--accept-modified");
	build_error.clear();
	mods_rebuild = false;
	if (runner.start(paths.repo, args))
		job = Job::build;
	else
		build_error = start_error(paths.repo);
	go("build");
}

void App::tick()
{
	if (screen == "settings")
	{
		int gen;
		{
			std::lock_guard<std::mutex> l(vendor_fetch().m);
			gen = vendor_fetch().gen;
		}
		if (gen != vendor_seen)
			refresh_settings();
	}
	if (leaving && system->GetElapsedTime() - leave_at >= 0.22)
		go_now(next_screen);
	{
		std::lock_guard<std::mutex> lock(picked_mutex);
		if (picked)
		{
			picked = false;
			if (!GameApp::picked(*this, picked_what, picked_path))
				(picked_what == "update" ? update_file : picked_what == "keys" ? keys_file : dump) = picked_path;
		}
	}
	if (dump_seen != dump + "\n" + update_file + "\n" + keys_file)
		dump_changed();
	{
		std::string tag, message;
		const update::State us = update::state(tag, message);
		const int seen = int(us == update::State::checking ? update::State::none : us);   // a check that finds nothing keeps the band (play()'s reason)
		if (us == update::State::done)
			running = false;               // run() then starts the new launcher
		else if (seen != update_seen || message != update_message)
		{
			update_seen = seen;
			update_message = message;
			refresh_title();
		}
	}
	if (!runner.poll() && !((job == Job::build || job == Job::textures) && runner.running()))
		return;
	if (job == Job::verify)
	{
		checks.clear();
		bool modified = false;
		for (const std::string& l : runner.lines)
		{
			std::string t = l.substr(std::min(l.size(), l.find_first_not_of(' ')));
			modified |= t.find("--accept-modified") != std::string::npos || t.rfind("warning:", 0) == 0;
			if (t.find("--accept-modified") != std::string::npos)    // the command-line advice; the switch above is the launcher's way
				t = "The dump differs from the supported version. Turn on \"Use a modified dump\" to build it anyway.";
			if (!t.empty() && t.rfind("setup:", 0) != 0 && t.rfind("Start the game:", 0) != 0)    // agbuild's closing lines are not checks
				checks.push_back({t, "", "done"});
		}
		if (modified && !dump_modified)
		{
			dump_modified = true;
			model.DirtyVariable("dump_modified");
		}
		// the screen shows one line: what runs now, "Version verified", or why it failed (the log keeps the rest)
		if (runner.running())
			checks = {{phase_of(runner.current.empty() ? "deps" : runner.current), "", "run"}};
		else
		{
			checking = false;
			verified = std::find(runner.done.begin(), runner.done.end(), "verify") != runner.done.end();
			CheckRow why = checks.empty() ? CheckRow{"The dump did not pass the checks", "", "fail"} : checks.back();
			why.state = "fail";
			checks = verified ? std::vector<CheckRow>{{"Version verified", "", "done"}} : std::vector<CheckRow>{why};
			job = Job::none;
		}
		for (const char* v : {"checks", "checking", "verified"})
			model.DirtyVariable(v);
		return;
	}
	if ((job == Job::build || job == Job::textures) && !runner.running())
	{
		const bool built_game = job == Job::build;
		job = Job::none;
		if (runner.exit_code && !play_after_stop)    // (Play's own stop of the textures is no error)
		{
			build_error = runner.reason;                    // what the build printed after FAILED
			for (const std::string& l : runner.lines)       // else agbuild's own reason (its die(): "agbuild: ..."), as the textures fail
				if (const size_t at = l.find("agbuild: "); build_error.empty() && at != std::string::npos)
					build_error = l.substr(at + 9);
			if (build_error.empty())
				build_error = !built_game ? "The texture conversion was stopped. Settings starts it again."
					: runner.failed.empty() ? "The build was stopped." : "The " + runner.failed + " step failed; see build/logs.";
		}
		else if (built_game)
			std::ofstream(paths.build + "/" BUILT_VERSION, std::ios::binary) << AG_VERSION;
		else                                         // #158: made, but without the files that do not decode: agbuild's warning
			for (const std::string& l : runner.lines)
				if (const size_t at = l.find("warning: "); at != std::string::npos)
					build_error = l.substr(at + 9);
		refresh_title();
		if (screen == "build")
			want_focus = true;                   // Stop is gone: the focus to Play, or Build
		if (play_after_stop)
		{
			play_after_stop = false;
			want_play = true;
		}
#ifdef __APPLE__
		const bool gpu_has_astc = true;          // Apple's GPUs read the game's ASTC textures as they are: nothing to convert
#else
		const bool gpu_has_astc = false;         // not known here: the pack is made, and the game uses it where the GPU lacks ASTC
#endif
		if (TEXTURES && !gpu_has_astc && built_game && !runner.exit_code && built && ini_get(paths.config + "/graphics.ini", "", "bc7_textures", "on") == "on" && !file_exists(paths.build + "/cache/bc7/complete"))
		{
			std::error_code ec;
			if (double(std::filesystem::space(paths.build, ec).available) + folder_bytes(paths.build + "/cache/bc7") >= TEX_NEED)
				convert_textures();
			else
				build_error = "The game is built. Converted textures need about " + std::to_string(std::lround(TEX_NEED / 1e9)) + " GB free on this drive, so it will decode textures as it plays. Free the space, then use Settings.";
		}
	}
	refresh_build();
}

// also after a start that stopped part way (fail, ~App): each piece only if init got that far
void App::release_window()
{
	if (window)
		SDL_StopTextInput(window);
	ctx = nullptr;
	if (rml_inited)
		Rml::Shutdown();
	rml_inited = false;
	if (render)
		render->Shutdown();
	render.reset();
	if (system)
		Rml::SetSystemInterface(nullptr);
	system.reset();
	if (gpu_claimed)
		SDL_ReleaseWindowFromGPUDevice(gpu, window);
	gpu_claimed = false;
	if (gpu)
		SDL_DestroyGPUDevice(gpu);
	gpu = nullptr;
	for (SDL_Gamepad* p : pads)
		SDL_CloseGamepad(p);
	pads.clear();
}

void App::play()
{
	if (runner.running() && job != Job::textures)
	{
		go(job == Job::verify ? "setup" : "build");   // a build or a dump check: where it shows, with its Stop
		return;
	}
	if (runner.running() && !stale)
	{                                            // the textures: optional, and Settings starts them again; stopped, then tick() plays
		play_after_stop = true;
		runner.stop();
		return;
	}
	std::string tag, message;
	if (play_only && !after_switch && !update_offered && update::state(tag, message) == update::State::available)
	{
		update_offered = true;                   // --play with a newer release out: the title offers it (issue 143)
		return;
	}
	if (!stale)
		refresh_title();                         // a mod deleted while the launcher was open
	if (stale)
	{
		play_only = false;                       // the launcher stays until the game matches it
		go("build");
		build_error = (mod_gone.empty() ? std::string("This game was built by an older version.") : "The mod " + mod_gone + " was deleted but is still built into the game.") +
			(runner.running() ? " Stop the texture conversion, then press Rebuild." : mod_gone.empty() ? " Press Rebuild to update it." : " Press Rebuild to take it out.");
		model.DirtyVariable("build_error");
		return;
	}
	GameStart g = prepare_game(paths, program, after_switch);
	if (!g.error.empty() && program)
	{                                            // the other program is missing: the next Play is the game again
		program_switch_drop(paths);
		program = 0;
	}
	if (!g.error.empty())
	{
		play_only = false;                       // nothing to play: the launcher stays, and says why
		go_now("title");                         // (go() would open the title after this, and its refresh_title wipe the reason)
		status_bad = true;
		status_line = g.error;
		for (const char* v : {"status_bad", "status_line"})
			model.DirtyVariable(v);
		return;
	}
	close_sound();
	if (g.in_process)
	{
		release_window();
		close_log();
		run_in_process(g, paths, window, !play_only);    // does not come back
	}
	for (SDL_Gamepad* p : pads)                  // the game has the pads to itself: two programs on one pad's HID interface lose its motion
		SDL_CloseGamepad(p);
	pads.clear();
	SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
	returned_code = run_child(paths, window, program);
	SDL_InitSubSystem(SDL_INIT_GAMEPAD);         // the pads come back as added events
	program = 0, after_switch = false;
	if (returned_code == PROGRAM_SWITCH_EXIT && (program = program_switch_target(paths)) >= 0)
	{                                            // ExecuteProgram: the program it asked for, at once (tick() plays it)
		after_switch = want_play = true;
		return;
	}
	program = 0;
	if (play_only)
		running = false;
	refresh_title();
}

// ---------------------------------------------------------------------------------------------------- --prepare
namespace {
volatile std::sig_atomic_t g_prepare_stop = 0;   // RecompLauncher's Cancel: the build stops, and resumes at the next run
}

// RecompLauncher's setup step (recomplauncher.json, prepare): the Build screen's build with no window. The arguments after
// --prepare go to agbuild setup as they are; its steps come out as "progress <0..1> <what>" lines, by the screen's weights.
// A finished build is marked as this release's and its textures converted, as start_build() and tick() do
int prepare_main(int argc, char** argv)
{
	const Paths paths = Paths::find(argc, argv);
#ifndef _WIN32
	std::signal(SIGTERM, [](int) { g_prepare_stop = 1; });
	std::signal(SIGINT, [](int) { g_prepare_stop = 1; });
#endif
	BuildRunner runner;
	std::string said;
	double said_at = -1e9;
	// at most a line a second, and one a minute at least: a step silent for an hour counts as stuck
	auto say = [&](float f, std::string what, bool now = false) {
		char l[512];
		std::snprintf(l, sizeof l, "progress %.3f %s", std::clamp(f, 0.f, 1.f), what.c_str());
		const double t = now_seconds();
		if (now || (l != said && t - said_at >= 1) || t - said_at >= 60)
		{
			std::printf("%s\n", l);
			std::fflush(stdout);
			said = l, said_at = t;
		}
	};
	auto follow = [&](const std::function<void()>& show) {
		while (runner.running())
		{
			if (g_prepare_stop)
				runner.stop();
			if (!runner.poll())
				SDL_Delay(200);
			show();
		}
	};
	auto output = [&] {
		for (const std::string& l : runner.lines)
			std::printf("%s\n", l.c_str());
		std::fflush(stdout);
	};
	std::vector<std::string> setup_args;           // all but --data (Paths::find's), which agbuild does not take
	for (int i = 2; i < argc; i++)
		if (!std::strcmp(argv[i], "--data"))
			i++;
		else if (std::strncmp(argv[i], "--data=", 7))
			setup_args.push_back(argv[i]);
	if (!runner.start(paths.repo, setup_args))
	{
		std::printf("%s\n", start_error(paths.repo));
		return 1;
	}
	say(0, "Starting the build", true);
	follow([&] {
		const int cur = step_index(runner.current);
		if (cur < 0)
			return;
		float f = 0;
		for (const std::string& s : BuildRunner::steps())
			if (step_index(s) < cur)
				f += weight(s);
		std::string what = phase_of(runner.current);
		what[0] = char(std::toupper(static_cast<unsigned char>(what[0])));
		if ((runner.current == "compile" || runner.current == "convert") && runner.to_compile > 0)
		{
			f += weight(runner.current) * float(runner.compiled) / float(runner.to_compile);
			what += " " + std::to_string(runner.compiled) + " of " + std::to_string(runner.to_compile) + " files";
		}
		say(f * .85f, what);
	});
	if (runner.exit_code || g_prepare_stop)
	{
		output();                                // agbuild's reason, after its FAILED line
		return runner.exit_code ? runner.exit_code : 1;
	}
	for (const std::string& l : runner.runtimes)     // the licence ticks' downloads: a failed one is only a warning, so say it here
		std::printf("%s\n", l.c_str());
	std::fflush(stdout);
	// read now: the textures' run below clears it (agbuild's own words, tools/agbuild/src/setup.rs)
	const bool runtimes_failed = std::any_of(runner.runtimes.begin(), runner.runtimes.end(),
		[](const std::string& l) { return l.rfind("runtimes: not downloaded", 0) == 0; });
	std::ofstream(paths.build + "/" BUILT_VERSION, std::ios::binary) << AG_VERSION;
#ifndef __APPLE__                                // Apple's GPUs read the game's ASTC textures as they are
	std::error_code ec;
	if (TEXTURES && ini_get(paths.config + "/graphics.ini", "", "bc7_textures", "on") == "on" && !file_exists(paths.build + "/cache/bc7/complete") &&
		double(std::filesystem::space(paths.build, ec).available) + folder_bytes(paths.build + "/cache/bc7") >= TEX_NEED &&
		runner.start(paths.repo, {}, "textures"))
	{
		say(.85f, "Converting textures", true);
		follow([&] {
			const float f = runner.to_compile > 0 ? float(runner.compiled) / float(runner.to_compile) : 0;
			say(.85f + .15f * f, "Converting textures, archive " + std::to_string(runner.compiled) + " of " + std::to_string(runner.to_compile));
		});
		if (g_prepare_stop)
			return 1;
		if (runner.exit_code)                    // optional: the game decodes the rest as it plays, and Settings goes on with them
			output();
	}
#endif
	say(1, runtimes_failed ? "Ready to play, but the DLSS / FSR 4 / XeSS files did not download (the game runs FSR 3.1). Prepare again to retry." : "Ready to play", true);
	return 0;
}
