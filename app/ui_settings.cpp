// ui_settings.cpp -- File > Settings: every setting in one window.
//
// Sections down the left, their settings on the right. The menus keep their
// quick toggles; this is the one place that has them all, with a line on
// what each does. Changes save to disk as soon as they're made.

#include "app.h"
#include "imgui.h"
#include "imgui_stdlib.h"
#include "speech.h"

#include <algorithm>

bool settings_window_open;

namespace
{
enum section_t
{
	SECTION_GENERAL,
	SECTION_OVERLAY,
	SECTION_ALERTS,
	SECTION_VOICE,
	SECTION_TIMERS,
	SECTION_BUFFS,
	SECTION_SHARING,
	SECTION_BOXING,
	NUM_SECTIONS
};

const char *const section_names[NUM_SECTIONS] = { "General", "Overlay", "Alerts", "Voice", "Timers", "Buffs", "Sharing", "Boxing" };

bool changed;  // something was edited this frame: save

// a setting with a line under it saying what it does
bool Check (const char *label, bool *value, const char *help)
{
	bool edited = ImGui::Checkbox(label, value);
	if (help && help[0])
	{
		ImGui::Indent(28);
		ImGui::PushTextWrapPos(0);
		ImGui::TextDisabled("%s", help);
		ImGui::PopTextWrapPos();
		ImGui::Unindent(28);
	}
	changed |= edited;
	return edited;
}

void Help (const char *text)
{
	ImGui::PushTextWrapPos(0);
	ImGui::TextDisabled("%s", text);
	ImGui::PopTextWrapPos();
}

// marks a save once the last edited widget is let go (sliders save once, not every frame)
void SaveWhenDone ()
{
	if (ImGui::IsItemDeactivatedAfterEdit())
		changed = true;
}

void General ()
{
	ImGui::SeparatorText("Log");
	ImGui::TextWrapped("%s", current_log.empty() ? "(no log open)" : current_log.c_str());
	if (ImGui::Button("Open log..."))
		App_ShowOpenDialog(SDL_GetKeyboardFocus(), PICK_LOG);
	ImGui::SameLine();
	if (ImGui::Button("Follow newest live log"))
	{
		if (App_OpenLog(Session_FindLiveLog(), false))
		{
			cfg.log_path.clear();
			changed = true;
		}
	}
	Help(cfg.log_path.empty() ? "Following the newest eqlog_*.txt in EverQuest's Logs folder." : "Staying on this log.");

	ImGui::SeparatorText("Tray");
	Check("Start hidden", &cfg.start_hidden, Tray_Active() ? "The main window starts in the tray; its icon's menu shows it. Overlays and alerts open as usual." : "The main window starts minimized. Overlays and alerts open as usual.");
	if (Tray_Active())
		Check("Closing the window keeps it running in the tray", &cfg.close_to_tray,
			"The tray icon's menu shows it again, locks the overlays, silences speech or quits.");
	else
		Help("No tray icon: it needs the AppIndicator library (libayatana-appindicator on Arch, "
			 "libayatana-appindicator3-1 on Debian/Ubuntu). Install it and start EQ-Linux-Parse again.");

	ImGui::SeparatorText("Meters");
	Check("Class colors", &cfg.class_colors, "Meter bars in each class's color.");
	{
		// eqlp: Off / Text ("SHM") / Icons (the class picture from your EQ folder, plus "SHM")
		int class_mode = !cfg.class_tags ? 0 : cfg.class_icons ? 2
															   : 1;
		ImGui::TextUnformatted("Class tags:");
		ImGui::SameLine();
		bool picked = ImGui::RadioButton("Off##class", &class_mode, 0);
		ImGui::SameLine();
		picked |= ImGui::RadioButton("Text##class", &class_mode, 1);
		ImGui::SameLine();
		picked |= ImGui::RadioButton("Icons##class", &class_mode, 2);
		if (picked)
		{
			cfg.class_tags = class_mode > 0;
			cfg.class_icons = class_mode == 2;
		}
		Help("Text: \"SHM\", \"WIZ\"... before names. Icons: the class picture too, read from your own EverQuest "
			 "folder (uifiles/default); still in the main window, moving in the overlay. Classes with no picture show text.");
	}
	Check("Hide fights under 1k damage", &cfg.hide_small_fights, "Keeps the fight list to real fights.");
	ImGui::SetNextItemWidth(200);
	ImGui::SliderFloat("Text size", &cfg.font_size, 10.0f, 32.0f, "%.0f");
	SaveWhenDone();
	Help("Takes effect the next time the app starts.");
}

void Overlay ()
{
	Check("Show the DPS meter", &cfg.overlay_on, "A see-through meter over the game.");
	Check("Lock in place", &cfg.overlay_locked, "Locked overlays let the mouse click through to EverQuest. Unlock to drag and resize them.");
	Check("Hide the meter when there's no fight", &cfg.overlay_autohide, "Locked: it disappears 30 s after a fight and comes back with the next.");
	static const char *const modes[] = { "Damage", "Healing", "Tanking" };
	ImGui::SetNextItemWidth(200);
	changed |= ImGui::Combo("Shows", &cfg.overlay_mode, modes, NUM_MODES);
	ImGui::TextUnformatted("Damage DPS over:");
	ImGui::SameLine();
	int own = cfg.overlay_own_dps ? 1 : 0;
	changed |= ImGui::RadioButton("the whole fight (SDPS)", &own, 0);
	ImGui::SameLine();
	changed |= ImGui::RadioButton("each player's own time (DPS)", &own, 1);
	cfg.overlay_own_dps = own != 0;
	ImGui::SetNextItemWidth(200);
	ImGui::SliderInt("Rows", &cfg.overlay_rows, 3, 40);
	SaveWhenDone();
	ImGui::SetNextItemWidth(200);
	ImGui::SliderFloat("Background", &cfg.overlay_opacity, 0.0f, 1.0f, "%.2f");
	SaveWhenDone();
	ImGui::SetNextItemWidth(200);
	ImGui::SliderInt("Overlay frame rate", &cfg.meter_fps, 10, 60);
	SaveWhenDone();
	Help("How often the overlays (the meter, alerts, combat text) redraw while a fight goes on. Outside fights "
		 "it's 10 a second, to stay light beside the game.");
	Check("Exp and AA line", &cfg.exp_overlay, "\"AA 6.0/h  next ~4m  81 kills/h\" under the title.");
	ImGui::SeparatorText("Floating combat text");
	Check("Show combat text", &cfg.fct_on, "Your hits rise in the middle, damage taken on the left, heals on the right.");
	ImGui::SeparatorText("Discord voice");
	Check("Show who's talking", &cfg.voice_on, "Avatar and name pop up while someone talks in your Discord voice channel. "
											   "Needs the Discord desktop app; the first time, Discord asks you to Authorize.");
	Check("Show everyone in the channel", &cfg.voice_everyone, "Everyone listed, dimmed; whoever talks lights up.");
	ImGui::TextDisabled("Discord: %s", Voice_Status().c_str());
	ImGui::SameLine();
	if (ImGui::SmallButton("Sign out"))
		Voice_SignOut();
	ImGui::SeparatorText("Discord Rich Presence");
	Check("Show what I'm doing on my Discord profile", &cfg.presence_on,
		"\"Playing <your app>: Rizilla, Monk, 12.3k avg DPS, last 30 fights\" (or the line you pick below). Needs the Discord desktop app.");
	static const char *const lines[NUM_PRESENCE_LINES] = { "Average DPS", "Average heals", "Zone", "This fight's DPS", "Custom" };
	ImGui::SetNextItemWidth(220);
	changed |= ImGui::Combo("Shows##presence", &cfg.presence_line, lines, NUM_PRESENCE_LINES);
	Help("Average DPS / heals: yours over your last fights (below), total over total time, so long fights count most. "
		 "This fight's DPS: live while you fight, the zone between fights. Zone or nothing to show yet: \"In <zone>\".");
	if (cfg.presence_line == PRESENCE_AVG_DPS || cfg.presence_line == PRESENCE_AVG_HEALS || cfg.presence_line == PRESENCE_CUSTOM)
	{
		ImGui::SetNextItemWidth(220);
		ImGui::InputInt("Last fights##presence", &cfg.presence_fights);
		cfg.presence_fights = std::clamp(cfg.presence_fights, 1, 1000);
		SaveWhenDone();
	}
	if (cfg.presence_line == PRESENCE_CUSTOM)
	{
		ImGui::SetNextItemWidth(320);
		ImGui::InputTextWithHint("##presence_custom", "{dps} avg DPS in {zone}", &cfg.presence_custom);
		SaveWhenDone();
		Help("Codes: {dps} and {hps} = your averages, {zone} = where you are, {fights} = how many fights the DPS covers.");
	}
	Check("\"Fighting <mob>\" while fighting", &cfg.presence_fight, "While you fight: the mob's name, then the line above.");
	ImGui::SetNextItemWidth(220);
	ImGui::InputTextWithHint("##presence_app_id", "Application ID (numbers)", &cfg.presence_app_id);
	SaveWhenDone();
	Help("Discord shows a game by its app. Make one, free: discord.com/developers/applications > New Application. "
		 "Its name is what Discord shows after \"Playing\" (say, EverQuest), its icon the picture. Copy the "
		 "Application ID from its General Information page and paste it here.");
	ImGui::TextDisabled("Rich Presence: %s", Presence_Status().c_str());
}

void Alerts ()
{
	Check("Show the Alerts window", &cfg.alerts_on, "Trigger text, timer bars, buffs fading, spawns and recasts.");
	ImGui::SetNextItemWidth(200);
	ImGui::SliderFloat("Text stays up (s)", &cfg.alert_seconds, 2.0f, 20.0f, "%.0f");
	SaveWhenDone();
	ImGui::SetNextItemWidth(200);
	ImGui::SliderFloat("Text size", &cfg.alert_font_size, 14.0f, 48.0f, "%.0f");
	SaveWhenDone();
	Check("Death recap when I die", &cfg.death_recap, "The 10 s before your death, in the Alerts window for 20 s.");
	if (ImGui::Button("Show my last death"))
	{
		cfg.alerts_on = true;
		DeathRecap_ShowLast(&app_session);
	}
	ImGui::SeparatorText("More windows");
	Help("Named alert windows (\"Raid calls\"): each trigger picks the one it shows in.");
	if (ImGui::Button("Alert windows..."))
		alert_windows_open = true;
	ImGui::SameLine();
	if (ImGui::Button("Edit triggers..."))
		trigger_editor_open = true;
}

void Voice ()
{
	Help("What speaks trigger alerts. Piper sounds natural; espeak-ng is small and robotic.");
	UI_SpeechSettings();
	ImGui::SeparatorText("Piper");
	ImGui::SetNextItemWidth(-1);
	ImGui::InputText("##piperdir", &cfg.piper_dir);
	if (ImGui::IsItemDeactivatedAfterEdit())
	{
		if (cfg.piper_dir.empty())  // empty means the default
			cfg.piper_dir = Cfg_DataDir() + "/piper";
		changed = true;
		Speech_Start();
	}
	Help("Piper folder (clear it for the default, ~/.local/share/eq-linux-parse/piper)");
	ImGui::SetNextItemWidth(-1);
	ImGui::InputText("##pipervoice", &cfg.piper_voice);
	if (ImGui::IsItemDeactivatedAfterEdit())
	{
		if (cfg.piper_voice.empty())
			cfg.piper_voice = Cfg_DataDir() + "/voices/en_US-amy-medium.onnx";
		changed = true;
		Speech_Start();
	}
	Help("Voice file (.onnx, with its .onnx.json beside it)");
}

void Timers ()
{
	ImGui::SeparatorText("Melee");
	Check("Range coach", &cfg.range_coach, "Says \"too far\" (or \"can't see\") when your swings keep failing for it: 3 times in 6 s.");
	ImGui::SeparatorText("Your spells");
	Check("Recast timers", &cfg.recast_timers, "Bars until your spells and disciplines (10 s reuse or more) are ready again.");
	Check("Say when they're ready", &cfg.recast_speak, "Spoken for reuses of a minute or more.");
	Check("Your spells on others", &cfg.target_timers, "Bars for your mez, slow, DoTs and buffs on other people and mobs.");
	ImGui::SetNextItemWidth(200);
	ImGui::SliderInt("Warn before they fade (s)", &cfg.target_warn_seconds, 0, 60);
	SaveWhenDone();
	ImGui::SeparatorText("Spawns");
	Check("Spawn bars", &cfg.spawn_bars, "Respawn bars for mobs in your zone, learned from your kills.");
	Check("Say when one is up", &cfg.spawn_speak, "\"X soon\" 30 s before, \"X is up\" when it's up.");
	Check("Time every mob", &cfg.spawn_all, "Not just named ones.");
	if (ImGui::Button("Spawn timers..."))
		spawns_window_open = true;
}

void Buffs ()
{
	Check("Buff fading alerts", &cfg.buff_alerts, "\"<buff> fading\" before buffs on you wear off.");
	ImGui::SetNextItemWidth(200);
	ImGui::SliderInt("Warn before (s)", &cfg.buff_warn_seconds, 0, 120);
	SaveWhenDone();
	Check("Buff bars", &cfg.buff_bars, "A bar for every buff on you in the Alerts window.");
	if (ImGui::Button("Choose buffs..."))
		trigger_editor_open = true;
	ImGui::SameLine();
	Help("(the Buffs tab of the trigger editor)");
	ImGui::SeparatorText("Zones that stop buffs");
	ImGui::SetNextItemWidth(-1);
	ImGui::InputText("##frozen", &cfg.frozen_zones);
	SaveWhenDone();
	Help("Buff timers hold still in these zones, as the game's do. Parts of zone names, split by ';'.");
}

void Sharing ()
{
	ImGui::SeparatorText("Copy for chat");
	ImGui::SetNextItemWidth(-1);
	ImGui::InputText("##head", &cfg.share_head);
	SaveWhenDone();
	Help("Fight part: {fight} {name} {killed} {time} {total} {what} {rate} {per} {players}");
	ImGui::SetNextItemWidth(-1);
	ImGui::InputText("##player", &cfg.share_player);
	SaveWhenDone();
	Help("Each player: {n} {name} {class} {total} {dps} {pct}");
	ImGui::SetNextItemWidth(120);
	ImGui::InputText("Between", &cfg.share_between);
	SaveWhenDone();
	ImGui::SetNextItemWidth(200);
	ImGui::SliderInt("Players at most", &cfg.share_top, 1, 40);
	SaveWhenDone();
	ImGui::SetNextItemWidth(200);
	ImGui::SliderInt("Characters at most", &cfg.share_max_chars, 80, 2000);
	SaveWhenDone();
	ImGui::SeparatorText("Post to Discord");
	ImGui::SetNextItemWidth(-1);
	ImGui::InputTextWithHint("##parse_webhook", "https://discord.com/api/webhooks/...", &cfg.parse_webhook);
	SaveWhenDone();
	Help("Your parse channel's webhook (channel settings > Integrations > Webhooks). The fight's Post to Discord button "
		 "sends a picture of the whole table there. Empty: the button is greyed out.");
	ImGui::SeparatorText("Raid night report");
	ImGui::SetNextItemWidth(-1);
	ImGui::InputTextWithHint("##webhook", "https://discord.com/api/webhooks/...", &cfg.report_webhook);
	SaveWhenDone();
	Help("Where the report's Post button sends it. Empty: no posting.");
}

void Boxing ()
{
	if (Check("Add their fights to the parse", &cfg.box_merge,
			"Each ticked character counts from their own log, and their lines in yours aren't counted, so nothing counts twice."))
		Multi_Sync();
	if (ImGui::Button("Characters..."))
		characters_window_open = true;
	ImGui::SameLine();
	Help("Tick which characters' logs to follow.");
}
}

void UI_SettingsWindow (bool *open)
{
	ImGui::SetNextWindowSize(ImVec2(680, 460), ImGuiCond_FirstUseEver);
	if (!ImGui::Begin("Settings###settings", open))
	{
		ImGui::End();
		return;
	}
	static int section = SECTION_GENERAL;
	changed = false;

	ImGui::BeginChild("sections", ImVec2(130, 0), ImGuiChildFlags_Borders);
	for (int i = 0; i < NUM_SECTIONS; i++)
	{
		if (ImGui::Selectable(section_names[i], section == i))
			section = i;
	}
	ImGui::EndChild();
	ImGui::SameLine();
	ImGui::BeginChild("section", ImVec2(0, 0));
	switch (section)
	{
	case SECTION_GENERAL:
		General();
		break;
	case SECTION_OVERLAY:
		Overlay();
		break;
	case SECTION_ALERTS:
		Alerts();
		break;
	case SECTION_VOICE:
		Voice();
		break;
	case SECTION_TIMERS:
		Timers();
		break;
	case SECTION_BUFFS:
		Buffs();
		break;
	case SECTION_SHARING:
		Sharing();
		break;
	case SECTION_BOXING:
		Boxing();
		break;
	}
	ImGui::EndChild();
	ImGui::End();

	if (changed)
		Cfg_Save();
}
