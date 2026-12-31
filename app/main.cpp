// main.cpp -- start up, the SDL event loop, and the two windows.
//
// The main window and the overlay each own an SDL renderer and an ImGui
// context; every event is offered to both and the ImGui SDL backend drops
// the ones for the other window. The loop sleeps in SDL_WaitEventTimeout:
// during a fight it wakes at the meter's frame rate (cfg.meter_fps), and
// otherwise ten times a second, so the app idles near zero CPU beside the game.
//
// X11 (XWayland on KDE) is asked for first: Wayland lets neither a window
// keep itself on top nor place itself, and the overlay needs both.
//
// eq-linux-parse [--log FILE] [--player NAME] [--shot DIR] [--fight N] [--tab N] [--person NAME]
//   --shot renders a few frames off screen (no windows), saves main.png, overlay.png and
//   alerts.png in DIR, quits.
//   --triggers opens the trigger editor (for screenshots).
//   --replay N runs the log's last N lines through the triggers at start.
//   --import FILE adds a trigger pack in the editor (unsaved), as Import... does.
//   --fights 3,7,9 picks those fights combined (for screenshots); --day 2026-11-28 shows a history day.
//   --zone "Sanctus Seru" sets the fight list's zone picker.

#include "app.h"
#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"
#include "speech.h"
#include "spells.h"
#include "trigger.h"

#include <algorithm>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <mutex>
#include <unistd.h>

namespace
{
// the system's fonts (Arch, Debian/Ubuntu, Fedora); the AppImage brings its
// own Noto Sans in share/eq-linux-parse next to bin/, tried first
const char *const font_paths[] = {
	"/usr/share/fonts/noto/NotoSans-Regular.ttf",
	"/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
	"/usr/share/fonts/google-noto/NotoSans-Regular.ttf",
	"/usr/share/fonts/TTF/DejaVuSans.ttf",
	"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
	"/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
};

}

// the program's icon: installed beside the program (share/eq-linux-parse/icon.png),
// or in the source tree for a build that isn't installed; null when not found
SDL_Surface *App_Icon ()
{
	static SDL_Surface *icon;
	static bool looked;
	if (!looked)
	{
		looked = true;
		const char *base = SDL_GetBasePath();
		std::vector<std::string> paths;
		if (base)
			paths.push_back(std::string(base) + "../share/eq-linux-parse/icon.png");
#ifdef EQLP_SOURCE_DIR
		paths.push_back(std::string(EQLP_SOURCE_DIR) + "/packaging/icons/eq-linux-parse-256.png");
#endif
		// eqlp: the first that loads
		for (size_t i = 0; !icon && i < paths.size(); i++)
			icon = SDL_LoadPNG(paths[i].c_str());
	}
	return icon;
}

namespace
{
void SetIcon (SDL_Window *window)
{
	if (App_Icon() && window)
		SDL_SetWindowIcon(window, App_Icon());
}

// the font shipped beside the program (AppImage: usr/bin/../share/eq-linux-parse/)
std::string BundledFont ()
{
	const char *base = SDL_GetBasePath();
	return base ? std::string(base) + "../share/eq-linux-parse/NotoSans-Regular.ttf" : std::string();
}

std::mutex picked_lock;
std::string picked_files[NUM_PICKS];  // one slot per dialog purpose
std::string imgui_ini_path;
int alerts_hit_test;  // eqlp: its address, as hit-test data, marks an alerts window

// overlay hit test: while unlocked the top strip drags, the corner resizes
// cppcheck-suppress constParameterCallback ; SDL_HitTest fixes the signature
SDL_HitTestResult SDLCALL OverlayHitTest (SDL_Window *window, const SDL_Point *area, void *data)
{
	if (cfg.overlay_locked)
		return SDL_HITTEST_NORMAL;

	int w, h;
	SDL_GetWindowSize(window, &w, &h);
	if (area->x >= w - 16 && area->y >= h - 16)
		return SDL_HITTEST_RESIZE_BOTTOMRIGHT;
	// the meter keeps its mode button at the left of the strip clickable;
	// the alerts window drags from anywhere
	bool alerts = data == &alerts_hit_test;
	if (alerts || (area->y < 22 && area->x > 48))
		return SDL_HITTEST_DRAGGABLE;
	return SDL_HITTEST_NORMAL;
}

// cppcheck-suppress constParameterCallback ; SDL_DialogFileCallback fixes the signature
void SDLCALL OpenDialogDone (void *purpose, const char *const *files, int)
{
	if (!files || !files[0])
		return;
	std::lock_guard<std::mutex> hold(picked_lock);
	picked_files[reinterpret_cast<intptr_t>(purpose)] = files[0];
}

void Style ()
{
	ImGui::StyleColorsDark();
	ImGuiStyle &style = ImGui::GetStyle();
	style.WindowRounding = 0;
	style.FrameRounding = 3;
	style.TabRounding = 3;
	style.ScrollbarRounding = 3;
	style.CellPadding = ImVec2(5, 2);
	style.Colors[ImGuiCol_WindowBg] = ImVec4(0.09f, 0.10f, 0.12f, 1.0f);
	style.Colors[ImGuiCol_TableRowBgAlt] = ImVec4(1, 1, 1, 0.03f);
	// lighter boxes so empty checkboxes and fields show on the dark background
	style.Colors[ImGuiCol_FrameBg] = ImVec4(0.20f, 0.23f, 0.29f, 1.0f);
	style.Colors[ImGuiCol_FrameBgHovered] = ImVec4(0.26f, 0.31f, 0.40f, 1.0f);
	style.Colors[ImGuiCol_FrameBgActive] = ImVec4(0.30f, 0.37f, 0.48f, 1.0f);
}

bool OpenWindow (ui_window_t *win, const char *title, int x, int y, int width, int height, SDL_WindowFlags flags, bool transparent)
{
	win->window = SDL_CreateWindow(title, width, height, flags);
	SetIcon(win->window);
	if (!win->window)
	{
		fprintf(stderr, "window: %s\n", SDL_GetError());
		return false;
	}
	SDL_SetWindowPosition(win->window, x, y);
	win->renderer = SDL_CreateRenderer(win->window, nullptr);
	// only the main window waits for the screen: three windows each waiting
	// a refresh would slow the loop to a third of the refresh rate
	SDL_SetRenderVSync(win->renderer, transparent ? 0 : 1);
	win->transparent = transparent;
	win->kind = transparent ? WINDOW_METER : WINDOW_MAIN;

	win->imgui = ImGui::CreateContext();
	ImGui::SetCurrentContext(win->imgui);
	ImGuiIO &io = ImGui::GetIO();
	io.IniFilename = transparent ? nullptr : imgui_ini_path.c_str();
	std::vector<std::string> fonts = { BundledFont() };
	fonts.insert(fonts.end(), std::begin(font_paths), std::end(font_paths));
	auto font = std::find_if(fonts.begin(), fonts.end(),
		[] (const std::string &path)
		{ return !path.empty() && SDL_GetPathInfo(path.c_str(), nullptr); });
	if (font != fonts.end())
		io.Fonts->AddFontFromFileTTF(font->c_str(), transparent ? cfg.font_size - 1 : cfg.font_size);
	Style();
	ImGui_ImplSDL3_InitForSDLRenderer(win->window, win->renderer);
	ImGui_ImplSDLRenderer3_Init(win->renderer);
	return true;
}

// open and not hidden (Hide all overlays): worth drawing
bool Shown (const ui_window_t *win)
{
	return win->window && !(SDL_GetWindowFlags(win->window) & SDL_WINDOW_HIDDEN);
}

void CloseWindow (ui_window_t *win)
{
	if (!win->window)
		return;
	ImGui::SetCurrentContext(win->imgui);
	ImGui_ImplSDLRenderer3_Shutdown();
	ImGui_ImplSDL3_Shutdown();
	ImGui::DestroyContext(win->imgui);
	ClassIcons_ForgetRenderer(win->renderer);
	SDL_DestroyRenderer(win->renderer);
	SDL_DestroyWindow(win->window);
	*win = ui_window_t();
}

bool OpenOverlay (ui_window_t *win)
{
	SDL_WindowFlags flags = SDL_WINDOW_BORDERLESS | SDL_WINDOW_ALWAYS_ON_TOP | SDL_WINDOW_TRANSPARENT | SDL_WINDOW_UTILITY | SDL_WINDOW_RESIZABLE;
	if (!OpenWindow(win, "EQ overlay", cfg.overlay_x, cfg.overlay_y, cfg.overlay_w, cfg.overlay_h, flags, true))
		return false;
	SDL_SetWindowHitTest(win->window, OverlayHitTest, nullptr);
	return true;
}

// the extra alert windows: open the ones in the settings, close removed ones,
// and keep their places in the settings
void SyncExtraAlerts (std::vector<ui_window_t> &extras, bool shown)
{
	std::vector<alert_window_t> wanted = shown ? AlertWindows_Get() : std::vector<alert_window_t>();
	for (size_t index = 0; index < extras.size();)
	{
		bool keep = std::any_of(wanted.begin(), wanted.end(),
			[&] (const alert_window_t &window)
			{ return window.name == extras[index].name; });
		if (!keep)
		{
			CloseWindow(&extras[index]);
			extras.erase(extras.begin() + index);
			continue;
		}
		index++;
	}
	for (const alert_window_t &window : wanted)
	{
		bool open = std::any_of(extras.begin(), extras.end(), [&] (const ui_window_t &win)
			{ return win.name == window.name; });
		if (open)
			continue;
		ui_window_t win = {};
		SDL_WindowFlags flags = SDL_WINDOW_BORDERLESS | SDL_WINDOW_ALWAYS_ON_TOP | SDL_WINDOW_TRANSPARENT | SDL_WINDOW_UTILITY | SDL_WINDOW_RESIZABLE;
		if (!OpenWindow(&win, ("EQ alerts: " + window.name).c_str(), window.x, window.y, window.w, window.h, flags, true))
			continue;
		win.kind = WINDOW_ALERTS;
		win.name = window.name;
		SDL_SetWindowHitTest(win.window, OverlayHitTest, &alerts_hit_test);
		extras.push_back(win);
	}
}

// writes where the extra alert windows are now into the settings
void SaveExtraPlaces (const std::vector<ui_window_t> &extras)
{
	std::vector<alert_window_t> windows = AlertWindows_Get();
	for (alert_window_t &window : windows)
	{
		for (const ui_window_t &win : extras)
		{
			if (win.name == window.name && win.window)
			{
				SDL_GetWindowPosition(win.window, &window.x, &window.y);
				SDL_GetWindowSize(win.window, &window.w, &window.h);
			}
		}
	}
	AlertWindows_Set(windows);
}

bool OpenFct (ui_window_t *win)
{
	SDL_WindowFlags flags = SDL_WINDOW_BORDERLESS | SDL_WINDOW_ALWAYS_ON_TOP | SDL_WINDOW_TRANSPARENT | SDL_WINDOW_UTILITY | SDL_WINDOW_RESIZABLE;
	if (!OpenWindow(win, "EQ combat text", cfg.fct_x, cfg.fct_y, cfg.fct_w, cfg.fct_h, flags, true))
		return false;
	win->kind = WINDOW_FCT;
	SDL_SetWindowHitTest(win->window, OverlayHitTest, &alerts_hit_test);
	return true;
}

bool OpenVoice (ui_window_t *win)
{
	SDL_WindowFlags flags = SDL_WINDOW_BORDERLESS | SDL_WINDOW_ALWAYS_ON_TOP | SDL_WINDOW_TRANSPARENT | SDL_WINDOW_UTILITY | SDL_WINDOW_RESIZABLE;
	if (!OpenWindow(win, "EQ Discord voice", cfg.voice_x, cfg.voice_y, cfg.voice_w, cfg.voice_h, flags, true))
		return false;
	win->kind = WINDOW_VOICE;
	SDL_SetWindowHitTest(win->window, OverlayHitTest, &alerts_hit_test);
	return true;
}

void CloseVoice (ui_window_t *win)
{
	if (!win->window)
		return;
	ImGui::SetCurrentContext(win->imgui);
	UI_VoiceClose();
	CloseWindow(win);
}

bool OpenAlerts (ui_window_t *win)
{
	SDL_WindowFlags flags = SDL_WINDOW_BORDERLESS | SDL_WINDOW_ALWAYS_ON_TOP | SDL_WINDOW_TRANSPARENT | SDL_WINDOW_UTILITY | SDL_WINDOW_RESIZABLE;
	if (!OpenWindow(win, "EQ alerts", cfg.alerts_x, cfg.alerts_y, cfg.alerts_w, cfg.alerts_h, flags, true))
		return false;
	win->kind = WINDOW_ALERTS;
	SDL_SetWindowHitTest(win->window, OverlayHitTest, &alerts_hit_test);
	return true;
}

// Copy image: the rectangle asked for, grabbed after the main window draws
SDL_Rect image_request;
bool image_requested;
std::vector<uint8_t> clipboard_png;  // what the clipboard hands out

const void *SDLCALL ClipboardPng (void *, const char *mime_type, size_t *size)
{
	if (strcmp(mime_type, "image/png") != 0 || clipboard_png.empty())
	{
		*size = 0;
		return nullptr;
	}
	*size = clipboard_png.size();
	return clipboard_png.data();
}

void CopyImage (ui_window_t *win)
{
	image_requested = false;
	// the rectangle is in window units; the renderer reads pixels (HiDPI: 2x)
	float density = SDL_GetWindowPixelDensity(win->window);
	SDL_Rect pixels = { (int)(image_request.x * density), (int)(image_request.y * density),
		(int)(image_request.w * density), (int)(image_request.h * density) };
	SDL_Surface *picture = SDL_RenderReadPixels(win->renderer, &pixels);
	if (!picture)
		return;
	SDL_IOStream *memory = SDL_IOFromDynamicMem();
	if (memory && SDL_SavePNG_IO(picture, memory, false))
	{
		Sint64 size = SDL_GetIOSize(memory);
		clipboard_png.resize((size_t)std::max<Sint64>(0, size));
		SDL_SeekIO(memory, 0, SDL_IO_SEEK_SET);
		SDL_ReadIO(memory, clipboard_png.data(), clipboard_png.size());
		static const char *const mime_types[] = { "image/png" };
		SDL_SetClipboardData(ClipboardPng, nullptr, nullptr, mime_types, 1);
	}
	if (memory)
		SDL_CloseIO(memory);
	SDL_DestroySurface(picture);
}

// Post to Discord: the whole meter table drawn in a hidden window, onto a
// texture tall enough for every row, cut at the table's bottom and saved
// as a PNG. The main window's table scrolls, so it can't be grabbed whole.
struct parse_post_t
{
	view_t *view = nullptr;
	meter_mode_t mode = {};
	std::string text;
};
parse_post_t parse_post;
bool parse_post_wanted;

// the picture as a PNG at png_path; false when it can't be drawn
bool DrawParsePicture (view_t *view, meter_mode_t mode, int width, const std::string &png_path)
{
	std::vector<meter_row_t> rows;
	Meter_Rows(view->fight, mode, &rows);
	// eqlp: a guess on the tall side; the picture is cut at the table's real bottom
	int height = std::min(16000, (int)((rows.size() + 3) * (cfg.font_size + 8.0f)) + 60);
	ui_window_t hidden = {};
	if (!OpenWindow(&hidden, "EQ parse picture", 0, 0, width, height, SDL_WINDOW_HIDDEN, false))
		return false;
	ImGui::GetIO().IniFilename = nullptr;  // never touch the main window's layout file
	SDL_Texture *target = SDL_CreateTexture(hidden.renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, width, height);
	bool saved = false;
	if (target)
	{
		SDL_SetRenderTarget(hidden.renderer, target);
		float bottom = 0;
		for (int pass = 0; pass < 2; pass++)  // tables size their columns on the first frame
		{
			ImGui_ImplSDLRenderer3_NewFrame();
			ImGui_ImplSDL3_NewFrame();
			ImGui::GetIO().DisplaySize = ImVec2((float)width, (float)height);
			ImGui::GetIO().DisplayFramebufferScale = ImVec2(1, 1);
			ImGui::NewFrame();
			ClassIcons_UseRenderer(hidden.renderer);
			bottom = UI_MeterPicture(view, mode);
			ImGui::Render();
			SDL_SetRenderDrawColor(hidden.renderer, 23, 25, 30, 255);
			SDL_RenderClear(hidden.renderer);
			ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), hidden.renderer);
		}
		SDL_Rect cut = { 0, 0, width, std::clamp((int)bottom + 6, 1, height) };
		SDL_Surface *picture = SDL_RenderReadPixels(hidden.renderer, &cut);
		if (picture)
		{
			saved = SDL_SavePNG(picture, png_path.c_str());
			SDL_DestroySurface(picture);
		}
		SDL_SetRenderTarget(hidden.renderer, nullptr);
		SDL_DestroyTexture(target);
	}
	CloseWindow(&hidden);
	return saved;
}

void PostParse (ui_window_t *main_window, const std::string &shot_dir)
{
	parse_post_wanted = false;
	int width, height;
	SDL_GetWindowSize(main_window->window, &width, &height);
	width = std::clamp(width, 700, 1400);
	if (!shot_dir.empty())
	{
		DrawParsePicture(parse_post.view, parse_post.mode, width, shot_dir + "/parse.png");  // screenshots: never posted
		return;
	}
	const char *xdg = getenv("XDG_CACHE_HOME");
	const char *home = getenv("HOME");
	std::string dir = (xdg && *xdg ? std::string(xdg) : std::string(home ? home : ".") + "/.cache") + "/eq-linux-parse";
	std::error_code ec;
	std::filesystem::create_directories(dir, ec);
	std::string path = dir + "/parse-" + std::to_string(SDL_GetTicks()) + ".png";
	if (DrawParsePicture(parse_post.view, parse_post.mode, width, path))
		Webhook_PostImage(cfg.parse_webhook, parse_post.text, path);
}

// saves what the window shows right now, before it's presented
void SaveShot (ui_window_t *win, const std::string &path)
{
	SDL_Surface *shot = SDL_RenderReadPixels(win->renderer, nullptr);
	if (!shot)
		return;
	if (!SDL_SavePNG(shot, path.c_str()))
		fprintf(stderr, "%s: %s\n", path.c_str(), SDL_GetError());
	SDL_DestroySurface(shot);
}

void DrawWindow (ui_window_t *win, session_t *session, view_t *view, bool *quit, const std::string &shot_path)
{
	ImGui::SetCurrentContext(win->imgui);
	ImGui_ImplSDLRenderer3_NewFrame();
	ImGui_ImplSDL3_NewFrame();
	ImGui::NewFrame();
	ClassIcons_UseRenderer(win->renderer);
	if (win->kind == WINDOW_ALERTS)
		UI_Alerts(win->name);
	else if (win->kind == WINDOW_FCT)
		UI_Fct();
	else if (win->kind == WINDOW_VOICE)
		UI_Voice(win->renderer);
	else if (win->kind == WINDOW_METER)
		UI_Overlay(session, view);
	else
		UI_Main(session, view, quit);
	ImGui::Render();

	if (win->transparent)
		SDL_SetRenderDrawColor(win->renderer, 0, 0, 0, 0);
	else
		SDL_SetRenderDrawColor(win->renderer, 23, 25, 30, 255);
	SDL_RenderClear(win->renderer);
	ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), win->renderer);
	if (!shot_path.empty())
		SaveShot(win, shot_path);
	if (image_requested && win->kind == WINDOW_MAIN)
		CopyImage(win);
	SDL_RenderPresent(win->renderer);
	win->drawn_ms = SDL_GetTicks();
	win->drawn_version = session->version;
	win->drawn_lines = session->lines;
}

// eqlp: a window is drawn again only when something changed, so a quiet app costs next to nothing beside the
// game: input on it (then every wake for a second, for hover, tooltips and popups), new log lines (4 times a
// second), something moving (fading alerts, floating numbers, the meter in a fight), else once a second
bool WantsDraw (const ui_window_t *win, const session_t *session, bool fighting)
{
	uint64_t now = SDL_GetTicks();
	if (now < win->active_until_ms)
		return true;
	bool new_lines = session->version != win->drawn_version || session->lines != win->drawn_lines;
	uint64_t every_ms = 1000;
	switch (win->kind)
	{
	case WINDOW_METER:
		if (fighting)
			return true;  // the meter's own frame rate
		every_ms = new_lines ? 250 : 1000;
		break;
	case WINDOW_FCT:
		if (Fct_Busy())
			return true;
		break;
	case WINDOW_ALERTS:
		if (Alerts_Busy())
			return true;
		every_ms = 500;  // countdown bars
		break;
	case WINDOW_VOICE:
		every_ms = 250;  // who's talking
		break;
	default:
		if (image_requested)
			return true;
		ImGui::SetCurrentContext(win->imgui);
		every_ms = new_lines || ImGui::GetIO().WantTextInput ? 250 : 1000;  // the text caret blinks
		break;
	}
	return now - win->drawn_ms >= every_ms;
}
}

void App_ShowOpenDialog (SDL_Window *parent, pick_t purpose)
{
	static const SDL_DialogFileFilter log_filters[] = { { "EverQuest logs", "txt" }, { "All files", "*" } };
	static const SDL_DialogFileFilter pack_filters[] = { { "Trigger packs", "tgf;gz;gtp;nag;zip;json" }, { "All files", "*" } };
	static const SDL_DialogFileFilter sound_filters[] = { { "Sounds", "wav;ogg;mp3;flac" }, { "All files", "*" } };
	static const SDL_DialogFileFilter backup_filters[] = { { "Backups", "zip" }, { "All files", "*" } };
	const SDL_DialogFileFilter *filters = purpose == PICK_LOG ? log_filters : purpose == PICK_SOUND     ? sound_filters
																		  : purpose == PICK_BACKUP_OPEN ? backup_filters
																										: pack_filters;
	std::string start = purpose == PICK_LOG ? cfg.log_path : "";
	SDL_ShowOpenFileDialog(OpenDialogDone, reinterpret_cast<void *>(static_cast<intptr_t>(purpose)), parent, filters, 2,
		start.empty() ? nullptr : start.c_str(), false);
}

// where to save something, e.g. a backup; the answer comes back like a pick
void App_ShowSaveDialog (SDL_Window *parent, pick_t purpose, const std::string &suggested_name)
{
	static const SDL_DialogFileFilter backup_filters[] = { { "Backups", "zip" }, { "All files", "*" } };
	static const SDL_DialogFileFilter pack_filters[] = { { "Trigger packs", "gz" }, { "All files", "*" } };
	static const SDL_DialogFileFilter page_filters[] = { { "Web pages", "html" }, { "All files", "*" } };
	const char *home = getenv("HOME");
	std::string start = (home ? std::string(home) : std::string(".")) + "/" + suggested_name;
	SDL_ShowSaveFileDialog(OpenDialogDone, reinterpret_cast<void *>(static_cast<intptr_t>(purpose)), parent,
		purpose == PICK_TRIGGER_EXPORT ? pack_filters : (purpose == PICK_REPLAY_EXPORT || purpose == PICK_FIGHT_REPORT) ? page_filters
																														: backup_filters,
		2, start.c_str());
}

bool quit_requested;  // App_RequestQuit: the loop ends after this frame

void App_RequestQuit ()
{
	quit_requested = true;
}

bool reread_requested;  // App_RequestReread: once the frame is drawn, nothing points into the fights

void App_RequestReread ()
{
	reread_requested = true;
}

session_t app_session;  // the log being followed

bool App_OpenLog (const std::string &path, bool remember)
{
	if (path.empty() || access(path.c_str(), R_OK) != 0)
		return false;
	bool other_log = path != app_session.path;
	Chat_Clear();
	Exp_Clear();
	Coin_Clear();
	Groups_Clear();
	Zone_Clear();
	Recast_Clear();
	BuffCheck_Clear();
	Loot_Clear();
	Buffs_Init(path);  // spell data first: the backlog read feeds buffs
	ClassIcons_SetEqDir(Spells_EqDirFromLog(path));
	if (other_log)
		Fight_ResetNames();
	std::string pets_path = Cfg_Dir() + "/pets.txt";
	if (!Session_Start(&app_session, path.c_str(), pets_path.c_str()))  // the backlog loads while the window shows
		return false;
	current_log = path;
	Alerts_SetPlayer(Log_Player());
	Multi_Sync();  // the open log is never watched twice
	if (remember)
		cfg.log_path = path;
	return true;
}

void App_RequestParsePost (view_t *view, meter_mode_t mode, const std::string &text)
{
	parse_post = { view, mode, text };
	parse_post_wanted = true;
}

void App_RequestImageCopy (int x, int y, int w, int h)
{
	if (w <= 0 || h <= 0)
		return;
	image_request = { x, y, w, h };
	image_requested = true;
}

std::string App_TakePicked (pick_t purpose)
{
	std::lock_guard<std::mutex> hold(picked_lock);
	std::string path;
	path.swap(picked_files[purpose]);
	return path;
}

int main (int argc, char **argv)
{
	std::string log_arg, shot_dir, person_arg, player_arg, import_arg, fights_arg, day_arg, fight_report_arg;
	int fight_arg = -1, tab_arg = 0, replay_lines = 0;
	bool print_report = false;  // --report-text: no windows, print and leave
	bool groups_arg = false;  // --raid-groups: the group view, group 1 opened
	bool show_last_death = false;
	// options: "--triggers" stands alone, every other one takes a value
	for (int i = 1; i < argc; i++)
	{
		const char *option = argv[i];
		if (!strcmp(option, "--triggers"))
		{
			trigger_editor_open = true;
			continue;
		}
		if (!strcmp(option, "--mob-casts"))
		{
			UI_CastsShowMobs();
			continue;
		}
		if (!strcmp(option, "--log-window"))
		{
			log_window_open = true;
			continue;
		}
		if (!strcmp(option, "--raid-groups"))
		{
			cfg.raid_groups = true;
			groups_arg = true;
			continue;
		}
		if (!strcmp(option, "--coin"))
		{
			UI_LogWindowTab("Coin");
			UI_CoinShowWholeLog();
			continue;
		}
		if (!strcmp(option, "--spawns"))
		{
			spawns_window_open = true;
			continue;
		}
		if (!strcmp(option, "--exp"))
		{
			exp_window_open = true;
			continue;
		}
		if (!strcmp(option, "--report"))
		{
			report_window_open = true;
			continue;
		}
		if (!strcmp(option, "--report-text"))
		{
			print_report = true;
			continue;
		}
		if (!strcmp(option, "--fetch-voice"))
		{
			Cfg_Load();
			return Setup_FetchVoiceNow() ? 0 : 1;
		}
		if (!strcmp(option, "--loot-helper"))
		{
			loot_helper_open = true;
			continue;
		}
		if (!strcmp(option, "--buff-check"))
		{
			buff_check_open = true;
			continue;
		}
		if (!strcmp(option, "--setup"))
		{
			setup_window_open = true;
			continue;
		}
		if (!strcmp(option, "--settings"))
		{
			settings_window_open = true;
			continue;
		}
		if (!strcmp(option, "--bests"))
		{
			bests_window_open = true;
			continue;
		}
		if (!strcmp(option, "--records"))
		{
			records_window_open = true;
			continue;
		}
		if (!strcmp(option, "--last-death"))
		{
			show_last_death = true;
			continue;
		}
		if (i + 1 >= argc)
		{
			fprintf(stderr, "%s needs a value\n", option);
			break;
		}
		const char *value = argv[++i];
		if (!strcmp(option, "--log"))
			log_arg = value;
		else if (!strcmp(option, "--shot"))
			shot_dir = value;
		else if (!strcmp(option, "--fight"))
			fight_arg = atoi(value);
		else if (!strcmp(option, "--fight-report"))
			fight_report_arg = value;
		else if (!strcmp(option, "--tab"))
			tab_arg = atoi(value);
		else if (!strcmp(option, "--replay-mode"))
			UI_ReplaySetMode(atoi(value));
		else if (!strcmp(option, "--person"))
			person_arg = value;
		else if (!strcmp(option, "--player"))
			player_arg = value;
		else if (!strcmp(option, "--fights"))
			fights_arg = value;
		else if (!strcmp(option, "--day"))
			day_arg = value;
		else if (!strcmp(option, "--zone"))
			UI_SetFightZone(value);
		else if (!strcmp(option, "--import"))
			import_arg = value;
		else if (!strcmp(option, "--replay"))
			replay_lines = atoi(value);
		else
			fprintf(stderr, "unknown option %s\n", option);
	}

	// a speech process that dies must not take the app with it: writes to
	// its closed pipe fail with EPIPE instead of killing us
	signal(SIGPIPE, SIG_IGN);

	// one copy at a time: a second start shows the first copy's window and leaves
	if (shot_dir.empty() && !print_report && !Single_Claim())
	{
		printf("EQ-Linux-Parse is already running: showing its window.\n");
		return 0;
	}

	Cfg_Load();
	imgui_ini_path = Cfg_Dir() + "/imgui.ini";

	// screenshot runs render off screen: no windows pop up on the desktop
	if (!getenv("SDL_VIDEO_DRIVER"))
		SDL_SetHint(SDL_HINT_VIDEO_DRIVER, shot_dir.empty() && !print_report ? "x11,wayland" : "offscreen");
	// the app id matches the menu entry (eq-linux-parse.desktop), so the
	// taskbar shows its icon and groups its windows
	SDL_SetAppMetadata("EQ-Linux-Parse", EQLP_VERSION, "eq-linux-parse");
	SDL_SetHint(SDL_HINT_APP_ID, "eq-linux-parse");
	if (!SDL_Init(SDL_INIT_VIDEO))
	{
		fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
		return 1;
	}

	// open the log: command line, then saved path, then newest live log.
	// The line hook goes in first so the backlog reaches spawns, buffs and the rest.
	session_t &session = app_session;
	std::string path = !log_arg.empty() ? log_arg : !cfg.log_path.empty() ? cfg.log_path
																		  : Session_FindLiveLog();
	std::string pets_path = Cfg_Dir() + "/pets.txt";
	const bool save = shot_dir.empty() && !print_report;
	Spawns_Init(save);  // before the backlog, which teaches it respawns
	if (save)
		Setup_FirstRun();
	Bests_Init(save);
	Records_Init(save);
	LootLog_Init(save);
	Class_Load();
	NameFixes_Load();  // before the log is read
	// eqlp: failed feigns count for monks only, by their class when it happened (personas change it; /who keeps it current)
	Fight_SetFeignFilter([] (const char *name)
		{ return Class_Of(name) == CLASS_MNK; });
	session.on_new_line = Alerts_OnLine;
	if (!path.empty() && !App_OpenLog(path, false))
		fprintf(stderr, "can't open %s\n", path.c_str());
	if (!shot_dir.empty() || print_report)
		Session_ReadBacklog(&session, -1);  // screenshots: the whole log before the first frame
	if (print_report)
	{
		Report_Print(&session);
		return 0;
	}
	session.pets_path = pets_path;
	if (!player_arg.empty())
		Log_SetPlayer(player_arg.c_str());
	if (!shot_dir.empty())
		cfg.tts_engine = TTS_OFF;  // screenshots stay quiet
	Alerts_Init();
	Multi_Sync();
	Multi_Recompile();  // watches opened with the log, before the triggers were loaded
	if (!import_arg.empty())
		Triggers_Import(import_arg.c_str());
	if (show_last_death)
		DeathRecap_ShowLast(&session);
	if (replay_lines > 0 && !session.path.empty())
		Alerts_Replay(session.path.c_str(), replay_lines);

	ui_window_t main_window = {}, overlay = {}, alerts = {}, fct = {}, voice = {};
	std::vector<ui_window_t> extra_alerts;  // named alert windows
	if (!OpenWindow(&main_window, "EQ-Linux-Parse", cfg.main_x, cfg.main_y, cfg.main_w, cfg.main_h, SDL_WINDOW_RESIZABLE, false))
		return 1;
	if (cfg.overlay_on || !shot_dir.empty())
		OpenOverlay(&overlay);
	if (cfg.alerts_on || !shot_dir.empty())
		OpenAlerts(&alerts);
	if (cfg.fct_on || !shot_dir.empty())
		OpenFct(&fct);
	if (!shot_dir.empty())
		Voice_Demo();  // eqlp: screenshots show made-up talkers, never a real channel
	if (cfg.voice_on || !shot_dir.empty())
		OpenVoice(&voice);

	static view_t main_view, overlay_view;
	main_view.pick = fight_arg;
	main_view.tab = tab_arg;
	if (groups_arg)
		main_view.open_groups.insert("Group 1");
	main_view.force_tab = true;
	main_view.person = person_arg;
	main_view.day = day_arg;
	for (const char *p = fights_arg.c_str(); *p;)
	{
		char *end;
		long n = strtol(p, &end, 10);
		if (end == p)
			break;
		main_view.picks.push_back((int)n);
		p = *end == ',' ? end + 1 : end;
	}
	if (shot_dir.empty())
		Tray_Init();  // no AppIndicator library: no tray, nothing else changes
	// eqlp: "Start hidden": in the tray when there is one, else minimized
	// (the overlays and alerts still open as usual)
	if (shot_dir.empty() && cfg.start_hidden && cfg.setup_done)
	{
		if (Tray_Active())
			SDL_HideWindow(main_window.window);
		else
			SDL_MinimizeWindow(main_window.window);
	}
	overlay_view.pick = !shot_dir.empty() ? fight_arg : -1;

	bool quit = false;
	int frame = 0;
	while (!quit)
	{
		// a fight going on: wake at the meter's frame rate; quiet: ten
		// times a second, so the app idles near zero CPU beside the game
		bool fighting = !session.log.open.empty();
		int wait_ms = session.reading_backlog ? 0 : fighting ? 1000 / std::max(1, cfg.meter_fps)
															 : 100;  // a log loading: no waiting between slices
		SDL_Event ev;
		bool have = SDL_WaitEventTimeout(&ev, wait_ms);
		while (have)
		{
			if (ev.type == SDL_EVENT_QUIT)
				quit = true;
			else if (ev.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
			{
				if (overlay.window && ev.window.windowID == SDL_GetWindowID(overlay.window))
					cfg.overlay_on = false;
				else if (alerts.window && ev.window.windowID == SDL_GetWindowID(alerts.window))
					cfg.alerts_on = false;
				else if (fct.window && ev.window.windowID == SDL_GetWindowID(fct.window))
					cfg.fct_on = false;
				else if (voice.window && ev.window.windowID == SDL_GetWindowID(voice.window))
					cfg.voice_on = false;
				else if (std::any_of(extra_alerts.begin(), extra_alerts.end(),
							 [&] (const ui_window_t &win)
							 { return ev.window.windowID == SDL_GetWindowID(win.window); }))
				{
					// extra alert windows go away from Triggers > Alert windows, not Alt+F4
				}
				else if (Tray_Active() && cfg.close_to_tray)
					SDL_HideWindow(main_window.window);  // still running, in the tray
				else
					quit = true;
			}
			const SDL_Window *event_window = SDL_GetWindowFromEvent(&ev);  // null: an app-wide event
			uint64_t active_until = SDL_GetTicks() + 1000;
			for (ui_window_t *win : { &main_window, &overlay, &alerts, &fct, &voice })
			{
				if (!win->window)
					continue;
				ImGui::SetCurrentContext(win->imgui);
				ImGui_ImplSDL3_ProcessEvent(&ev);
				if (!event_window || event_window == win->window)
					win->active_until_ms = active_until;
			}
			for (ui_window_t &win : extra_alerts)
			{
				ImGui::SetCurrentContext(win.imgui);
				ImGui_ImplSDL3_ProcessEvent(&ev);
				if (!event_window || event_window == win.window)
					win.active_until_ms = active_until;
			}
			have = SDL_PollEvent(&ev);
		}

		// a log picked in the file dialog
		std::string picked = App_TakePicked(PICK_LOG);
		if (!picked.empty() && !App_OpenLog(picked, true))
			fprintf(stderr, "can't open %s\n", picked.c_str());

		// a shorter log (cleared, archived) is read again in full, chat and loot too
		if (Session_Shrank(&session))
		{
			std::string same_log = session.path;  // a copy: opening resets the session
			App_OpenLog(same_log, false);
		}
		Session_Poll(&session, SDL_GetTicks());
		if (shot_dir.empty())  // screenshots never write history
			History_Sync(&session);
		Multi_Poll(SDL_GetTicks());
		Spawns_Frame();
		Bests_Frame(&session);
		Records_Frame(&session);
		Recast_Frame();
		Alerts_Frame(SDL_GetTicks());
		if (shot_dir.empty())
			Voice_Frame(SDL_GetTicks());
		Presence_Frame(&app_session, SDL_GetTicks());

		// overlay turned on or off from the menu
		if (cfg.overlay_on && !overlay.window && shot_dir.empty())
			OpenOverlay(&overlay);
		else if (!cfg.overlay_on && overlay.window && shot_dir.empty())
		{
			SDL_GetWindowPosition(overlay.window, &cfg.overlay_x, &cfg.overlay_y);
			SDL_GetWindowSize(overlay.window, &cfg.overlay_w, &cfg.overlay_h);
			CloseWindow(&overlay);
		}
		if (cfg.fct_on && !fct.window && shot_dir.empty())
			OpenFct(&fct);
		else if (!cfg.fct_on && fct.window && shot_dir.empty())
		{
			SDL_GetWindowPosition(fct.window, &cfg.fct_x, &cfg.fct_y);
			SDL_GetWindowSize(fct.window, &cfg.fct_w, &cfg.fct_h);
			CloseWindow(&fct);
		}
		if (cfg.voice_on && !voice.window && shot_dir.empty())
			OpenVoice(&voice);
		else if (!cfg.voice_on && voice.window && shot_dir.empty())
		{
			SDL_GetWindowPosition(voice.window, &cfg.voice_x, &cfg.voice_y);
			SDL_GetWindowSize(voice.window, &cfg.voice_w, &cfg.voice_h);
			CloseVoice(&voice);
		}
		if (cfg.alerts_on && !alerts.window && shot_dir.empty())
			OpenAlerts(&alerts);
		else if (!cfg.alerts_on && alerts.window && shot_dir.empty())
		{
			SDL_GetWindowPosition(alerts.window, &cfg.alerts_x, &cfg.alerts_y);
			SDL_GetWindowSize(alerts.window, &cfg.alerts_w, &cfg.alerts_h);
			CloseWindow(&alerts);
		}

		// locked overlays let clicks through to the game
		bool extras_shown = cfg.alerts_on || !shot_dir.empty();
		if (!extras_shown && !extra_alerts.empty())
			SaveExtraPlaces(extra_alerts);  // keep their places before they close
		SyncExtraAlerts(extra_alerts, extras_shown);
		std::vector<ui_window_t *> overlays = { &overlay, &alerts, &fct, &voice };
		std::transform(extra_alerts.begin(), extra_alerts.end(), std::back_inserter(overlays), [] (ui_window_t &win)
			{ return &win; });
		for (ui_window_t *win : overlays)
		{
			if (win->window && win->click_through != cfg.overlay_locked)
			{
				Window_SetClickThrough(win->window, cfg.overlay_locked);
				win->click_through = cfg.overlay_locked;
			}
			// eqlp: Hide all overlays hides the windows without closing them, so places and switches stay
			if (win->window && shot_dir.empty())
			{
				bool hidden = (SDL_GetWindowFlags(win->window) & SDL_WINDOW_HIDDEN) != 0;
				if (hidden != cfg.overlays_hidden)
				{
					if (cfg.overlays_hidden)
						SDL_HideWindow(win->window);
					else
					{
						// eqlp: the window manager drops "keep above" when a window is hidden: set it again
						SDL_ShowWindow(win->window);
						SDL_SetWindowAlwaysOnTop(win->window, false);
						SDL_SetWindowAlwaysOnTop(win->window, true);
						Window_SetClickThrough(win->window, cfg.overlay_locked);
					}
				}
			}
		}

		// screenshot mode: let layout settle a few frames, then save and quit
		bool shoot = !shot_dir.empty() && frame == 4;
		// the tray's "Show", or a second copy started: bring the window back
		if (Tray_Frame() | Single_ShowAsked())
		{
			SDL_ShowWindow(main_window.window);
			SDL_RaiseWindow(main_window.window);
		}
		bool every = shoot || !shot_dir.empty();  // screenshots draw every frame
		if (!(SDL_GetWindowFlags(main_window.window) & SDL_WINDOW_HIDDEN) && (every || parse_post_wanted || WantsDraw(&main_window, &session, fighting)))  // hidden in the tray: nothing to draw
			DrawWindow(&main_window, &session, &main_view, &quit, shoot ? shot_dir + "/main.png" : "");
		if (shoot && !fight_report_arg.empty())
		{
			std::string error = "history days keep only totals";
			if (!FightPage_Possible(&main_view) || !FightPage_Write(&session, &main_view, fight_report_arg, &error))
				fprintf(stderr, "no fight report: %s\n", error.c_str());
		}
		if (shoot && main_view.has_fight)
			App_RequestParsePost(&main_view, MODE_DAMAGE, "");  // screenshots: the parse picture too
		if (parse_post_wanted)
			PostParse(&main_window, shot_dir);
		if (Shown(&overlay) && (every || WantsDraw(&overlay, &session, fighting)))
			DrawWindow(&overlay, &session, &overlay_view, &quit, shoot ? shot_dir + "/overlay.png" : "");
		if (Shown(&alerts) && (every || WantsDraw(&alerts, &session, fighting)))
			DrawWindow(&alerts, &session, nullptr, &quit, shoot ? shot_dir + "/alerts.png" : "");
		if (Shown(&fct) && (every || WantsDraw(&fct, &session, fighting)))
			DrawWindow(&fct, &session, nullptr, &quit, shoot ? shot_dir + "/fct.png" : "");
		if (Shown(&voice) && (every || WantsDraw(&voice, &session, fighting)))
			DrawWindow(&voice, &session, nullptr, &quit, shoot ? shot_dir + "/voice.png" : "");
		for (ui_window_t &win : extra_alerts)
			if (Shown(&win) && (every || WantsDraw(&win, &session, fighting)))
				DrawWindow(&win, &session, nullptr, &quit, shoot ? shot_dir + "/alerts-" + win.name + ".png" : "");
		if (reread_requested)
		{
			reread_requested = false;
			App_OpenLog(app_session.path, false);
		}
		if (shoot || quit_requested)
			quit = true;
		frame++;
	}

	if (shot_dir.empty())
	{
		SDL_GetWindowPosition(main_window.window, &cfg.main_x, &cfg.main_y);
		SDL_GetWindowSize(main_window.window, &cfg.main_w, &cfg.main_h);
		if (overlay.window)
		{
			SDL_GetWindowPosition(overlay.window, &cfg.overlay_x, &cfg.overlay_y);
			SDL_GetWindowSize(overlay.window, &cfg.overlay_w, &cfg.overlay_h);
		}
		if (alerts.window)
		{
			SDL_GetWindowPosition(alerts.window, &cfg.alerts_x, &cfg.alerts_y);
			SDL_GetWindowSize(alerts.window, &cfg.alerts_w, &cfg.alerts_h);
		}
		if (fct.window)
		{
			SDL_GetWindowPosition(fct.window, &cfg.fct_x, &cfg.fct_y);
			SDL_GetWindowSize(fct.window, &cfg.fct_w, &cfg.fct_h);
		}
		if (voice.window)
		{
			SDL_GetWindowPosition(voice.window, &cfg.voice_x, &cfg.voice_y);
			SDL_GetWindowSize(voice.window, &cfg.voice_w, &cfg.voice_h);
		}
		SaveExtraPlaces(extra_alerts);
		Cfg_Save();
	}

	Logview_Shutdown();
	Multi_Shutdown();
	Archive_Shutdown();
	Alerts_Shutdown();
	Spawns_Save();
	Bests_Save();
	Records_Save();
	Setup_Shutdown();
	Triggers_Shutdown();
	Tray_Shutdown();
	Voice_Shutdown();
	Presence_Shutdown();
	Single_Release();
	for (ui_window_t &win : extra_alerts)
		CloseWindow(&win);
	CloseVoice(&voice);
	CloseWindow(&fct);
	CloseWindow(&alerts);
	CloseWindow(&overlay);
	CloseWindow(&main_window);
	Session_Close(&session);
	SDL_Quit();

	// File > Restore settings: everything above has saved, so put the backup
	// in place now, then start again
	if (!app_restore_path.empty())
	{
		std::string saved_to, error;
		if (!App_FinishRestore(&saved_to, &error))
		{
			fprintf(stderr, "restore failed: %s (your settings before it are in %s)\n", error.c_str(), saved_to.c_str());
			return 1;
		}
		fprintf(stderr, "restored %s; what was there before is in %s\n", app_restore_path.c_str(), saved_to.c_str());
		execv("/proc/self/exe", argv);
		fprintf(stderr, "restored; start EQ-Linux-Parse again\n");
	}
	return 0;
}
