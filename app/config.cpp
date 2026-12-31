// config.cpp -- eq-linux-parse.ini, plain "key=value" lines. Unknown keys are
// ignored and missing ones keep their defaults.

#include "app.h"
#include "files.h"
#include "speech.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>

namespace fs = std::filesystem;

config_t cfg = {
	"",
	SDL_WINDOWPOS_CENTERED,
	SDL_WINDOWPOS_CENTERED,
	1100,
	680,
	true,
	false,
	60,
	60,
	300,
	230,
	0.55f,
	MODE_DAMAGE,
	10,
	16.0f,
	true,
	450,
	"{fight} {time} | {total} {what} @{rate} {per}",
	"{n}. {name} {total}@{dps} {pct}%",
	" | ",
	40,
	true,
	60,
	320,
	380,
	260,
	6.0f,
	26.0f,
	TTS_PIPER,
	"",
	"",
	170,
	1.0f,
	0.8f,
	true,
	false,
	30,
	"",
	"",
	false,
	600,
	200,
	420,
	420,
	true,
	true,
	true,
	6,
	true,
	true,
	false,
	true,
	"",
	true,
	true,
	true,
	false,
	true,
	30,
	false,
	"Haste=Quickness,Alacrity,Celerity,Swift Like the Wind,Augmentation,Aanya's Quickening;"
	"Clarity=Clarity,Clarity II,Boon of the Clear Mind,Gift of Pure Thought;"
	"SoW=Spirit of Wolf",
	true,
	true,
	false,
	false,
	false,
	60,
	330,
	240,
	170,
	"",
	false,
	false,
	3,
	true,
	false,
	"",
	PRESENCE_AVG_DPS,
	true,
};

namespace
{
std::string IniPath ()
{
	return Cfg_Dir() + "/eq-linux-parse.ini";
}

struct cfg_key_t
{
	const char *key;
	char kind;  // 's' string, 'i' int, 'b' bool, 'f' float
	void *value;
};

const cfg_key_t cfg_keys[] = {
	{ "log_path", 's', &cfg.log_path },
	{ "main_x", 'i', &cfg.main_x },
	{ "main_y", 'i', &cfg.main_y },
	{ "main_w", 'i', &cfg.main_w },
	{ "main_h", 'i', &cfg.main_h },
	{ "overlay_on", 'b', &cfg.overlay_on },
	{ "overlay_locked", 'b', &cfg.overlay_locked },
	{ "overlay_x", 'i', &cfg.overlay_x },
	{ "overlay_y", 'i', &cfg.overlay_y },
	{ "overlay_w", 'i', &cfg.overlay_w },
	{ "overlay_h", 'i', &cfg.overlay_h },
	{ "overlay_opacity", 'f', &cfg.overlay_opacity },
	{ "overlay_mode", 'i', &cfg.overlay_mode },
	{ "overlay_rows", 'i', &cfg.overlay_rows },
	{ "font_size", 'f', &cfg.font_size },
	{ "hide_small_fights", 'b', &cfg.hide_small_fights },
	{ "share_max_chars", 'i', &cfg.share_max_chars },
	{ "share_head", 's', &cfg.share_head },
	{ "share_player", 's', &cfg.share_player },
	{ "share_between", 's', &cfg.share_between },
	{ "share_top", 'i', &cfg.share_top },
	{ "alerts_on", 'b', &cfg.alerts_on },
	{ "alerts_x", 'i', &cfg.alerts_x },
	{ "alerts_y", 'i', &cfg.alerts_y },
	{ "alerts_w", 'i', &cfg.alerts_w },
	{ "alerts_h", 'i', &cfg.alerts_h },
	{ "alert_seconds", 'f', &cfg.alert_seconds },
	{ "alert_font_size", 'f', &cfg.alert_font_size },
	{ "tts_engine", 'i', &cfg.tts_engine },
	{ "piper_dir", 's', &cfg.piper_dir },
	{ "piper_voice", 's', &cfg.piper_voice },
	{ "espeak_speed", 'i', &cfg.espeak_speed },
	{ "piper_speed", 'f', &cfg.piper_speed },
	{ "tts_volume", 'f', &cfg.tts_volume },
	{ "buff_alerts", 'b', &cfg.buff_alerts },
	{ "buff_bars", 'b', &cfg.buff_bars },
	{ "watched_logs", 's', &cfg.watched_logs },
	{ "alert_windows", 's', &cfg.alert_windows },
	{ "spawn_bars", 'b', &cfg.spawn_bars },
	{ "spawn_speak", 'b', &cfg.spawn_speak },
	{ "spawn_all", 'b', &cfg.spawn_all },
	{ "spawn_text", 'b', &cfg.spawn_text },
	{ "raid_groups", 'b', &cfg.raid_groups },
	{ "by_pull", 'b', &cfg.by_pull },
	{ "pull_gap", 'i', &cfg.pull_gap },
	{ "exp_overlay", 'b', &cfg.exp_overlay },
	{ "report_webhook", 's', &cfg.report_webhook },
	{ "death_recap", 'b', &cfg.death_recap },
	{ "recast_timers", 'b', &cfg.recast_timers },
	{ "recast_speak", 'b', &cfg.recast_speak },
	{ "box_merge", 'b', &cfg.box_merge },
	{ "overlay_autohide", 'b', &cfg.overlay_autohide },
	{ "meter_fps", 'i', &cfg.meter_fps },
	{ "setup_done", 'b', &cfg.setup_done },
	{ "buff_check", 's', &cfg.buff_check },
	{ "close_to_tray", 'b', &cfg.close_to_tray },
	{ "range_coach", 'b', &cfg.range_coach },
	{ "start_hidden", 'b', &cfg.start_hidden },
	{ "parse_webhook", 's', &cfg.parse_webhook },
	{ "report_kills", 'b', &cfg.report_kills },
	{ "report_deaths", 'b', &cfg.report_deaths },
	{ "report_loot", 'i', &cfg.report_loot },
	{ "report_randoms", 'b', &cfg.report_randoms },
	{ "presence_on", 'b', &cfg.presence_on },
	{ "presence_app_id", 's', &cfg.presence_app_id },
	{ "presence_line", 'i', &cfg.presence_line },
	{ "presence_fights", 'i', &cfg.presence_fights },
	{ "presence_custom", 's', &cfg.presence_custom },
	{ "presence_fight", 'b', &cfg.presence_fight },
	{ "voice_on", 'b', &cfg.voice_on },
	{ "voice_everyone", 'b', &cfg.voice_everyone },
	{ "voice_x", 'i', &cfg.voice_x },
	{ "voice_y", 'i', &cfg.voice_y },
	{ "voice_w", 'i', &cfg.voice_w },
	{ "voice_h", 'i', &cfg.voice_h },
	{ "fct_on", 'b', &cfg.fct_on },
	{ "fct_x", 'i', &cfg.fct_x },
	{ "fct_y", 'i', &cfg.fct_y },
	{ "fct_w", 'i', &cfg.fct_w },
	{ "fct_h", 'i', &cfg.fct_h },
	{ "class_colors", 'b', &cfg.class_colors },
	{ "class_tags", 'b', &cfg.class_tags },
	{ "class_icons", 'b', &cfg.class_icons },
	{ "overlay_own_dps", 'b', &cfg.overlay_own_dps },
	{ "buffs_are_triggers", 'b', &cfg.buffs_are_triggers },
	{ "overlays_hidden", 'b', &cfg.overlays_hidden },
	{ "target_timers", 'b', &cfg.target_timers },
	{ "target_warn_seconds", 'i', &cfg.target_warn_seconds },
	{ "buff_warn_seconds", 'i', &cfg.buff_warn_seconds },
};
}

std::string Cfg_Dir ()
{
	const char *xdg = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	std::string dir = xdg && *xdg ? std::string(xdg) + "/eq-linux-parse" : std::string(home ? home : ".") + "/.config/eq-linux-parse";
	std::error_code ec;
	fs::create_directories(dir, ec);
	return dir;
}

// where Piper was installed: ~/.local/share/eq-linux-parse
std::string Cfg_DataDir ()
{
	const char *xdg = getenv("XDG_DATA_HOME");
	const char *home = getenv("HOME");
	return xdg && *xdg ? std::string(xdg) + "/eq-linux-parse" : std::string(home ? home : ".") + "/.local/share/eq-linux-parse";
}

void Cfg_Load ()
{
	cfg.piper_dir = Cfg_DataDir() + "/piper";
	cfg.piper_voice = Cfg_DataDir() + "/voices/en_US-amy-medium.onnx";

	FILE *file = fopen(IniPath().c_str(), "r");
	if (!file)
		return;

	std::string text;
	bool saw_setup = false;  // settings from before the setup existed: don't show it
	while (Log_ReadLine(file, &text))  // whole lines, however long (watched_logs, alert_windows)
	{
		text.erase(text.find_last_not_of("\r\n") + 1);
		size_t eq = text.find('=');
		if (eq == std::string::npos)
			continue;
		std::string key = text.substr(0, eq);
		saw_setup |= key == "setup_done";
		const char *value = text.c_str() + eq + 1;
		for (const cfg_key_t &k : cfg_keys)
		{
			if (key != k.key)
				continue;
			switch (k.kind)
			{
			case 's':
				*static_cast<std::string *>(k.value) = value;
				break;
			case 'i':
				*static_cast<int *>(k.value) = atoi(value);
				break;
			case 'b':
				*static_cast<bool *>(k.value) = atoi(value) != 0;
				break;
			case 'f':
				*static_cast<float *>(k.value) = (float)atof(value);
				break;
			}
		}
	}
	fclose(file);
	if (!saw_setup)
		cfg.setup_done = true;

	// keep loaded values sane
	if (cfg.overlay_mode < 0 || cfg.overlay_mode >= NUM_MODES)
		cfg.overlay_mode = MODE_DAMAGE;
	cfg.overlay_rows = SDL_clamp(cfg.overlay_rows, 3, 40);
	cfg.overlay_opacity = SDL_clamp(cfg.overlay_opacity, 0.0f, 1.0f);
	cfg.font_size = SDL_clamp(cfg.font_size, 10.0f, 32.0f);
	cfg.meter_fps = SDL_clamp(cfg.meter_fps, 10, 60);
	cfg.pull_gap = SDL_clamp(cfg.pull_gap, 0, 60);
	if (cfg.piper_dir.empty())  // empty means the default (Settings says so)
		cfg.piper_dir = Cfg_DataDir() + "/piper";
	if (cfg.piper_voice.empty())
		cfg.piper_voice = Cfg_DataDir() + "/voices/en_US-amy-medium.onnx";
	cfg.share_max_chars = SDL_clamp(cfg.share_max_chars, 80, 2000);
	cfg.alert_font_size = SDL_clamp(cfg.alert_font_size, 12.0f, 72.0f);
	cfg.alert_seconds = SDL_clamp(cfg.alert_seconds, 1.0f, 60.0f);
	cfg.tts_engine = SDL_clamp(cfg.tts_engine, 0, NUM_TTS - 1);
	cfg.tts_volume = SDL_clamp(cfg.tts_volume, 0.0f, 1.0f);
	cfg.espeak_speed = SDL_clamp(cfg.espeak_speed, 80, 450);
	cfg.piper_speed = SDL_clamp(cfg.piper_speed, 0.5f, 2.0f);
}

void Cfg_Save ()
{
	File_WriteAtomic(IniPath(), [] (FILE *file)
		{
		for (const cfg_key_t &setting : cfg_keys)
		{
			switch (setting.kind)
			{
			case 's':	fprintf(file, "%s=%s\n", setting.key, static_cast<const std::string *>(setting.value)->c_str()); break;
			case 'i':	fprintf(file, "%s=%d\n", setting.key, *static_cast<const int *>(setting.value)); break;
			case 'b':	fprintf(file, "%s=%d\n", setting.key, *static_cast<const bool *>(setting.value) ? 1 : 0); break;
			case 'f':	fprintf(file, "%s=%.3f\n", setting.key, *static_cast<const float *>(setting.value)); break;
			}
		} });
}
