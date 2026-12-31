// app.h -- shared state for the EQ-linux-parse window and overlay.

#pragma once

#include "raid_roster.h"
#include "session.h"

#include <SDL3/SDL.h>
#include <map>
#include <set>
#include <string>
#include <vector>

struct ImGuiContext;

// what a meter is ranking
enum meter_mode_t
{
	MODE_DAMAGE,
	MODE_HEALING,
	MODE_TANKING,
	NUM_MODES
};

// settings saved between runs in ~/.config/eq-linux-parse/eq-linux-parse.ini
struct config_t
{
	std::string log_path;  // "" = newest live log found under Steam
	int main_x = 0, main_y = 0, main_w = 0, main_h = 0;
	bool overlay_on = false;
	bool overlay_locked = false;  // locked: no drag/resize strip
	int overlay_x = 0, overlay_y = 0, overlay_w = 0, overlay_h = 0;
	float overlay_opacity = 0;  // background only, text stays solid
	int overlay_mode = 0;  // meter_mode_t
	int overlay_rows = 0;
	float font_size = 0;
	bool hide_small_fights = false;
	int share_max_chars = 0;  // longest chat line Copy for chat makes
	std::string share_head;  // chat line format: the fight part ("{fight} {time} | ...")
	std::string share_player;  // each player ("{n}. {name} {total}@{dps} {pct}%")
	std::string share_between;  // between parts (" | ")
	int share_top = 0;  // at most this many players

	// trigger alerts window: text alerts on top, timer bars under them
	bool alerts_on = false;
	int alerts_x = 0, alerts_y = 0, alerts_w = 0, alerts_h = 0;
	float alert_seconds = 0;  // how long a text alert stays up
	float alert_font_size = 0;

	// speech
	int tts_engine = 0;  // tts_engine_t
	std::string piper_dir;  // holds the piper binary and espeak-ng-data
	std::string piper_voice;  // .onnx voice, its .onnx.json beside it
	int espeak_speed = 0;  // words a minute
	float piper_speed = 0;  // 1 = normal; Piper's --length_scale is 1 / this
	float tts_volume = 0;  // 0..1, also used for sound files

	bool buff_alerts = false;  // old built-in buff timers: "<buff> fading" (read once, to make the buff triggers)
	bool buff_bars = false;  // bars for buffs on you in the Alerts window (off: they still time and warn)
	int buff_warn_seconds = 0;  // buff triggers made from now on warn this long before a buff on you fades
	std::string watched_logs;  // other characters' logs for triggers, '|' between paths
	std::string alert_windows;  // extra alert windows: "name,x,y,w,h;..."
	bool fct_on = false;  // floating combat text window
	int fct_x = 0, fct_y = 0, fct_w = 0, fct_h = 0;
	bool class_colors = false;  // meter bars in class colors
	bool class_tags = false;  // "SHM" before names in the meters
	bool target_timers = false;  // old built-in timers for your spells on others (read once, to make the buff triggers)
	int target_warn_seconds = 0;  // buff triggers made from now on warn this long before your mez/slow fades
	bool spawn_bars = false;  // respawn bars in the Alerts window
	bool spawn_speak = false;  // say "X soon" / "X is up"
	bool spawn_all = false;  // time every mob, not just named ones
	bool exp_overlay = false;  // AA and exp rate line on the overlay
	std::string report_webhook;  // where the raid night report posts
	bool death_recap = false;  // "why did I die" in the Alerts window
	bool recast_timers = false;  // bars until your spells and disciplines are ready again
	bool recast_speak = false;  // say "X ready" (recasts of a minute or more)
	bool box_merge = false;  // watched characters' fights count in the parse
	bool overlay_autohide = false;  // locked meter vanishes when there's no fight
	int meter_fps = 0;  // redraws a second during a fight (10 when quiet)
	bool setup_done = false;  // the first-run setup was finished (or settings existed before it)
	std::string buff_check;  // key buffs: "Haste=Celerity,Swift Like the Wind;SoW=Spirit of Wolf"
	bool close_to_tray = false;  // closing the main window hides it to the tray (when there is one)
	bool range_coach = false;  // say "too far" / "can't see" when your swings keep failing
	bool start_hidden = false;  // main window starts in the tray (minimized without one)
	bool voice_on = false;  // Discord voice window: who is talking
	bool voice_everyone = false;  // list the whole channel, not just talkers
	int voice_x = 0, voice_y = 0, voice_w = 0, voice_h = 0;
	std::string parse_webhook;  // Post to Discord sends fight pictures here
	bool report_kills = false;  // raid night report: the kills part
	bool report_deaths = false;  // raid night report: the deaths part
	int report_loot = 0;  // raid night report: LOOT_ bits shown
	bool report_randoms = false;  // raid night report: /random rolls
	bool presence_on = false;  // Discord Rich Presence
	std::string presence_app_id;  // the Discord developer app it shows as
	int presence_line = 0;  // presence_line_t: what the second line shows
	bool presence_fight = true;  // "Fighting <mob>" in front while fighting
	bool class_icons = false;  // with class_tags: the class picture beside "SHM" (main table still, overlay animated)
	bool overlay_own_dps = false;  // overlay damage: DPS over each player's own time instead of the whole fight (SDPS)
	bool buffs_are_triggers = false;  // the old built-in buff timers were turned into triggers (once)
	int presence_fights = 30;  // presence averages: over your last this many fights
	std::string presence_custom = "{dps} avg DPS in {zone}";  // PRESENCE_CUSTOM text; codes {dps} {hps} {zone} {fights}
	bool spawn_text = true;  // "X spawns in 30 s" / "X is up" text in the Alerts window
	bool overlays_hidden = false;  // Overlay > Hide all overlays: every overlay window hidden, each keeps its own switch
	bool raid_groups = false;  // the meter tables add players up by raid group, when it's known
	bool by_pull = false;  // the fight list has a row per pull (src/pulls.h) instead of one per mob
	int pull_gap = JOIN_GAP;  // seconds: fights this far apart or less are one pull
};

// eqlp: what Rich Presence's second line shows (cfg.presence_line)
enum presence_line_t
{
	PRESENCE_AVG_DPS,  // your average DPS over your last cfg.presence_fights fights
	PRESENCE_AVG_HEALS,  // the same for heals
	PRESENCE_ZONE,
	PRESENCE_FIGHT_DPS,  // the mob and your DPS in this fight, the zone between fights
	PRESENCE_CUSTOM,  // cfg.presence_custom
	NUM_PRESENCE_LINES
};

extern config_t cfg;

std::string Cfg_Dir ();
std::string Cfg_DataDir ();  // ~/.local/share/eq-linux-parse
void Cfg_Load ();
void Cfg_Save ();

enum window_kind_t
{
	WINDOW_MAIN,
	WINDOW_METER,  // the damage/heal/tank overlay
	WINDOW_ALERTS,  // trigger text and timer bars
	WINDOW_FCT,  // floating combat text
	WINDOW_VOICE,  // Discord voice: who is talking
};

// one SDL window with its own renderer and ImGui context
struct ui_window_t
{
	SDL_Window *window = nullptr;
	SDL_Renderer *renderer = nullptr;
	ImGuiContext *imgui = nullptr;
	bool transparent = false;
	int kind = 0;  // window_kind_t
	std::string name;  // an extra alert window's name
	bool click_through = false;  // clicks currently fall through to the game
	// eqlp: redrawn only when something changed (main.cpp WantsDraw)
	uint64_t drawn_ms = 0;  // last drawn
	uint64_t active_until_ms = 0;  // input on it: drawn every wake until then
	int drawn_version = -1;  // session_t::version when last drawn
	long long drawn_lines = -1;  // session_t::lines when last drawn
};

// X11 only: an empty input region so clicks reach the window underneath;
// false when it can't (another video driver, no SHAPE extension)
bool Window_SetClickThrough (SDL_Window *window, bool through);

// which fight a view shows and a pet-folded copy of it, rebuilt only when
// the session or the pick changes
struct view_t
{
	std::string day;  // "" = the open log, else a history day "2026-11-28"
	int pick = 0;  // index into the shown list, or -1 = live / latest
	std::vector<int> picks;  // two or more: those fights combined
	int built_version = 0;
	uint64_t built_ms = 0;  // when the live fight was last rebuilt: new lines rebuild it at most 4 times a second
	int built_names = 0;  // Fight_NamesVersion when built
	size_t built_pets = 0;  // pets known when built (a new one can change how picked fights fold)
	int built_pick = 0;
	std::vector<int> built_picks;
	std::string built_day;
	int built_day_version = 0;
	int built_opens = 0;  // session->opens when built: a reopened log drops the picks
	std::vector<std::pair<time_t, std::string>> pick_ids;  // start + NPC of each pick, to find them again
	int combined = 0;  // how many fights the shown one is made of
	bool built_live = false;  // the copy is of the still-open fight
	int built_pulls = 0;  // Meter_PullRule when built
	fight_t fight;
	bool has_fight = false;
	std::string person;  // row picked for the ability breakdown
	int tab = 0;  // meter_mode_t
	bool force_tab = false;  // select `tab` on the next frame (command line)
	int build = 0;  // counts every rebuild of `fight`
	bool has_seconds = false;  // best second and busy time are in `fight` (not for history days: they keep totals only)
	int seconds_for_build = 0;

	// raid groups (app/groups.cpp)
	std::map<std::string, int> groups;  // player -> raid group at the fight
	fight_t by_group;  // the fight with a row per group, empty unless two or more are known
	int grouped_players = 0;  // how many of the fight's players have a known group
	int group_count = 0;  // in how many different groups
	int groups_for_build = 0, groups_for_looks = 0;  // what the above was made from
	std::set<std::string> open_groups;  // opened to show their players

	std::set<time_t> open_pulls;  // the fight list by pull: those opened to show their fights, by start
};

// --- raid groups (app/groups.cpp, src/raid_groups.cpp)
struct raid_dump_t
{
	time_t when = 0;
	std::vector<raid_member_t> members;
};
const std::vector<raid_dump_t> &RaidDumps (const session_t *session);  // the EverQuest folder's /outputfile raidlist files, oldest first
void Groups_Line (const char *line, int len, time_t when);  // every line: "/who raid" lists
void Groups_Clear ();  // a new log
void Groups_Update (view_t *view, const session_t *session);  // after View_Update
bool Groups_Shown (const view_t &view);  // the meter tables show groups
const fight_t &Groups_TableFight (const view_t &view);  // what they (and the copy buttons) show: players or groups

// what an open fight will be called: the NPC that took the most damage
std::string Meter_LiveName (const fight_t &fight);

// everything being fought now merged into one, or when nothing is, the
// last pull; *is_open says which. Cached until the session changes.
const fight_t &Meter_LiveFight (const session_t *session, bool *is_open);

// players' damage in a fight; "Hide fights under 1k damage" leaves out those with less than SMALL_FIGHT_DAMAGE
const int64_t SMALL_FIGHT_DAMAGE = 1000;  // stray AE ticks and one-hit pulls
int64_t Meter_PlayerTotal (const fight_t &fight);

// refreshes view->fight from the session when stale
void View_Update (view_t *view, const session_t *session);
// then, for the main window: everyone's best second and busy time (src/seconds.h)
void View_MeasureSeconds (view_t *view, const session_t *session);

// the fights a view lists: the open log's, or a history day's
const std::vector<fight_t> &View_Fights (const view_t *view, const session_t *session);

// --- fight history (app/history.cpp)
void History_Sync (const session_t *session);  // saves fights that finished since last time
const std::vector<std::string> &History_Days ();  // "2026-11-28", newest first
const std::vector<fight_t> &History_Day (const std::string &day);
int History_DayVersion (const std::string &day);  // bumps when the day's list changes
std::string History_DayLabel (const std::string &day);  // "Sat Nov 28"

// one ranked meter line
struct meter_row_t
{
	std::string name;
	int64_t total = 0;
	double per_second = 0;  // over the whole fight (SDPS)
	double own_per_second = 0;  // damage: over their own damage time (DPS); other modes: per_second
	int own_seconds = 0;  // damage: that time
	double share = 0;  // 0..1 of the fight's total for this mode
};

void Meter_Rows (const fight_t &fight, meter_mode_t mode, std::vector<meter_row_t> *rows);

// fight as one EQ chat line (best players first, cut to fit) or as a
// tab separated table for spreadsheets (app/share.cpp)
std::string Share_ChatLine (const fight_t &fight, meter_mode_t mode, int max_chars);
std::string Share_Table (const fight_t &fight, meter_mode_t mode, bool seconds);  // seconds: best second and busy time too

// "1.23M", "45.6k", "812"
const char *Fmt_Num (double value);

void UI_Main (session_t *session, view_t *view, bool *quit);
void UI_Overlay (const session_t *session, view_t *view);
void UI_Charts (const session_t *session, view_t *view);  // the Charts tab (app/ui_charts.cpp)
void UI_Timeline (const session_t *session, view_t *view);  // the Timeline tab (app/ui_timeline.cpp)
void UI_Logs (const session_t *session, view_t *view);  // the Hits & deaths tab (app/ui_logs.cpp)
void UI_Casts (const session_t *session, view_t *view);  // the Casts tab (app/ui_casts.cpp)
void UI_CastsShowMobs ();  // it lists what the mobs cast (the fight list's right-click, --mob-casts)
void UI_Npcs (const session_t *session, view_t *view);  // the NPCs tab (app/ui_npcs.cpp)
void UI_Replay (const session_t *session, const view_t *view);  // the Replay tab (app/ui_replay.cpp)
void UI_ReplaySetMode (int replay_mode);  // the combo's pick, for --replay-mode screenshots
void UI_WhoTable (const session_t *session, const view_t *view, meter_mode_t mode);  // whom healed / hit by (app/ui_who.cpp)

// --- the Log window: chat by channel and whole-log search (app/ui_logview.cpp)
extern bool log_window_open;
void Chat_Line (const char *line, int len);  // every line, backlog too
void Chat_Clear ();  // another log opened
void UI_LogWindow (bool *open);
void Logview_Shutdown ();  // stops a search in progress
void Loot_Line (const char *line, int len, time_t when);  // loot and /random lines (app/ui_loot.cpp)
void Loot_Clear ();
void UI_LootTab ();
void UI_RollsTab ();
void UI_LogWindowTab (const char *tab);  // open it on this tab ("Coin")

// --- coin from kills (app/ui_coin.cpp, src/coin.cpp)
void Coin_OnLine (const char *line, int len, const log_event_t &event);
void Coin_Clear ();  // a new log
std::string Coin_SessionText (time_t from, double hours);  // "12p 3g  (4p an hour)", "" = none
void UI_CoinTab ();
void UI_CoinShowWholeLog ();

// --- archiving old log text (app/logarchive.cpp)
extern bool archive_window_open;
bool Archive_EqRunning ();  // an eqgame.exe process exists
bool Archive_Start (const std::string &path, long long keep_bytes, bool check_eq = true);  // check_eq: tests only skip it
bool Archive_Running ();
float Archive_Progress ();
std::string Archive_Message ();
void Archive_Shutdown ();
void UI_ArchiveWindow (bool *open);

// --- other characters' logs for triggers (app/multichar.cpp)
struct Multi_timer_t
{
	std::string name;  // "[Fennick] Mez"
	uint64_t start_ms = 0;
	uint64_t end_ms = 0;
	float warning_seconds = 0;
};
extern bool characters_window_open;
void Multi_Sync ();  // open/close watches to match cfg.watched_logs
void Multi_Recompile ();  // triggers changed
void Multi_Poll (uint64_t now_ms);  // new lines, timers, alerts
void Multi_Shutdown ();
std::vector<Multi_timer_t> Multi_Timers ();
void UI_CharactersWindow (bool *open);

// --- spawn timers (app/ui_spawns.cpp, src/spawns.cpp)
bool Npc_IsNamed (const std::string &name);  // "Lord Bob", not "a gnoll" (players aren't ruled out)
void Spawns_Init (bool may_save);
void Spawns_Line (const log_event_t &event, bool live);  // notes kills
void Spawns_Frame ();  // warnings, saving
void Spawns_Save ();  // at exit
std::vector<Multi_timer_t> Spawns_Timers ();  // bars for the Alerts window
extern bool spawns_window_open;
void UI_SpawnsWindow (bool *open);

// --- experience and AA rates (app/ui_exp.cpp, src/exp_track.cpp)
void Exp_OnLine (const char *line, int len, time_t when);
void Exp_Clear ();  // a new log
time_t Exp_Session (double *hours);  // when this session started, and how long it has been
std::string Exp_OverlayLine ();  // "" when nothing known yet
extern bool exp_window_open;
void UI_ExpWindow (bool *open);

// --- personal bests (app/ui_bests.cpp, src/bests.cpp)
void Bests_Init (bool may_save);
void Bests_Frame (const session_t *session);  // counts newly closed fights
void Bests_Save ();
std::string Bests_OverlayLine (const view_t *view);  // "" when no best for this fight
extern bool bests_window_open;
// raid records (app/ui_records.cpp): fastest kill and top DPS per named mob
void Records_Init (bool may_save);
void Records_Frame (const session_t *session);  // fills from history once, then counts new kills
void Records_Save ();
void UI_RecordsWindow (bool *open);
extern bool records_window_open;
void UI_BestsWindow (bool *open);

// --- your recasts (app/recast.cpp)
void Recast_Line (const char *line, int len, const log_event_t &event);
void Recast_Frame ();  // "ready" alerts
void Recast_Clear ();
std::vector<Multi_timer_t> Recast_Timers ();

// --- tray icon (app/tray.cpp) and one copy at a time (app/single.cpp)
bool Tray_Init ();  // false: no tray here (no AppIndicator library)
bool Tray_Active ();
bool Tray_Frame ();  // true when "Show" was clicked
void Tray_Shutdown ();
bool Single_Claim ();  // false: another copy runs (and was asked to show itself)
bool Single_ShowAsked ();  // another copy asked us to show the window
void Single_Release ();
SDL_Surface *App_Icon ();  // the program's icon (main.cpp), null when not found

// --- loot helper (app/loot_helper.cpp)
extern bool loot_helper_open;
void LootLog_Init (bool save);  // false: screenshots, nothing written
void LootLog_NewRead ();  // a log is read from its start again
void LootLog_Add (time_t when, const std::string &who, int count, const std::string &item, const std::string &from);
void UI_LootHelper (bool *open);

// --- buff check (app/buffcheck.cpp)
extern bool buff_check_open;
void BuffCheck_Line (const char *line, int len, const log_event_t &event);
void BuffCheck_Clear ();
void UI_BuffCheckWindow (bool *open);

// --- back up and restore settings (app/backup.cpp)
extern std::string app_restore_path;  // restored once the app has closed, then it starts again
bool App_FinishRestore (std::string *saved_to, std::string *error);  // at exit, when app_restore_path is set
void Backup_MenuItems ();
void UI_Backup ();
void App_RequestQuit ();
void App_RequestReread ();  // the open log is read again after this frame

// --- first-run setup (app/setup.cpp)
extern bool setup_window_open;
void Setup_FirstRun ();  // opens the setup on a first start
void Setup_Shutdown ();
bool Setup_FetchVoiceNow ();  // --fetch-voice: download Piper and a voice, no window
void UI_SetupWindow (bool *open);

// --- settings (app/ui_settings.cpp)
extern bool settings_window_open;
void UI_SettingsWindow (bool *open);
void UI_SpeechSettings ();  // the voice row (ui_triggers.cpp)
void Triggers_Shutdown ();  // stops a running "Test on my log" (ui_triggers.cpp)

// --- why did I die (app/death_recap.cpp)
void DeathRecap_Line (const log_event_t &event, bool live);
void DeathRecap_ShowLast (const session_t *session);  // your last death in the log (or a sample)
bool DeathRecap_Draw (const session_t *session, float width);

// --- the shown fights as a web page (app/fight_page.cpp)
bool FightPage_Possible (const view_t *view);  // false for history days: they keep only totals
bool FightPage_Write (const session_t *session, const view_t *view, const std::string &path, std::string *error);
void FightPage_Ask (const view_t *view);  // the save dialog
void FightPage_Frame (const session_t *session, const view_t *view);  // writes it once a place is picked

// --- raid night report (app/report.cpp)
extern bool report_window_open;
void Report_Print (const session_t *session);  // --report-text
void UI_ReportWindow (const session_t *session, bool *open);
std::string Zone_At (time_t when);  // the zone you were in then ("" = not known)
void Zone_Clear ();  // also forgets raid lines
struct roster_event_t;
const std::vector<roster_event_t> &Raid_Events ();  // raid joins/leaves/linkdeads in the open log (alerts.cpp)
enum
{
	LOOT_GIVEN = 1,  // handed out by the master looter
	LOOT_NAMED = 2,  // looted off a named mob
	LOOT_OTHER = 4,  // looted off anything else
	LOOT_ROLLED = 8,  // won a need or greed roll
};
std::vector<std::string> Loot_Between (time_t from, time_t to, int kinds);  // "Brakka: Shadowed Blade (Overlord Vexxa)"; kinds: LOOT_ bits
std::vector<std::string> Rolls_Between (time_t from, time_t to);  // "21:04 0-100: Brakka 97, Velka 85" (best first)

// --- webhooks (app/webhook.cpp)
void Webhook_Post (const std::string &url, const std::string &text);  // https only, via curl
struct webhook_file_t
{
	std::string path, name, type;  // on disk; as Discord shows it; MIME type
};
void Webhook_PostFiles (const std::string &url, const std::string &text, const std::vector<webhook_file_t> &files);  // deletes the files after
void Webhook_PostImage (const std::string &url, const std::string &text, const std::string &png_path);  // deletes the PNG after
bool Webhook_Busy ();  // a post with files is still going out
void Webhook_Tick ();  // reaps finished posts

// --- Discord voice (app/discord_voice.cpp, app/ui_voice.cpp)
struct voice_member_t
{
	std::string id;  // Discord user id
	std::string name;  // server nickname, else display name
	std::string avatar;  // avatar hash ("" = none)
	std::string avatar_path;  // the downloaded PNG, once it's here
	bool speaking = false;
	bool muted = false, deafened = false;
	uint64_t last_spoke_ms = 0;
};
void Voice_Frame (uint64_t now_ms);  // connects, reads Discord, reaps downloads
void Voice_Shutdown ();

// --- Discord Rich Presence (app/discord_presence.cpp)
void Presence_Frame (const session_t *session, uint64_t now_ms);  // connects, keeps the profile current
void Presence_Shutdown ();  // clears it
const std::string &Presence_Status ();
void Voice_SignOut ();  // forgets the Discord sign-in
void Voice_Demo ();  // made-up people for screenshots
const std::vector<voice_member_t> &Voice_Members ();
const std::string &Voice_Status ();  // "In Raid", "Discord isn't running", ...
void UI_Voice (SDL_Renderer *renderer);
void UI_VoiceClose ();  // frees avatar textures before the window goes

// --- floating combat text (app/ui_fct.cpp)
void Fct_Event (const log_event_t &event, uint64_t now_ms);  // live events only
void UI_Fct ();
bool Fct_Busy ();  // numbers are floating: the window animates

// --- triggers (app/alerts.cpp, app/ui_triggers.cpp)

struct trigger_engine_t;
extern trigger_engine_t trigger_engine;

// a text alert on screen
struct shown_alert_t
{
	std::string text;
	uint64_t until_ms = 0;
	int priority = 0;
	std::string window;  // alert window it shows in ("" = main)
};

// extra alert windows ("Raid calls"), kept in cfg.alert_windows
struct alert_window_t
{
	std::string name;
	int x = 0, y = 0, w = 0, h = 0;
};
std::vector<alert_window_t> AlertWindows_Get ();
void AlertWindows_Set (const std::vector<alert_window_t> &windows);
std::string AlertWindows_Resolve (const std::string &name);  // "" unless it names an existing window
extern bool alert_windows_open;
void UI_AlertWindowsManager (bool *open);
extern std::vector<shown_alert_t> shown_alerts;

extern session_t app_session;  // the log being followed (main.cpp)
extern std::string current_zone;  // from "You have entered <zone>."
extern std::string current_log;  // the log being followed

void Alerts_Init ();  // loads triggers.txt, starts speech
void Alerts_Shutdown ();
void Alerts_SetPlayer (const char *name);
void Alerts_SaveTriggers ();  // writes triggers.txt and recompiles
void Alerts_OnLine (const char *line, int len, bool live, const log_event_t *event, void * /*user*/);  // session_t hook
void Alerts_Frame (uint64_t now_ms);  // timers, speech, sounds, expiring text
void Alerts_Replay (const char *path, int last_lines);  // old lines through the triggers
void Alerts_Test (const std::string &display, const std::string &speak, const std::string &sound, int priority);

void UI_Alerts (const std::string &window);
bool Alerts_Busy ();  // text is fading out: the window animates

// what a detail view (Charts, Timeline...) last built, so it rebuilds only when needed
struct view_cache_t
{
	std::string key;  // what it showed: fight, person, options
	uint64_t at_ms = 0;
	int opens = -1;  // session->opens it was built from
	size_t records = 0;  // event records it saw
};
// true (and the cache updated) when the view must rebuild: the log was reopened
// (old record indexes are void), what it shows changed, or new lines came for a
// live fight (at most once a second). A finished fight never changes.
bool View_Stale (const session_t *session, const view_t *view, const std::string &key, view_cache_t *cache);  // an alerts overlay window ("" = the main one)

// --- disciplines in a fight (app/discs.cpp)

// one discipline someone started: up from start to end (cut at the fight's end)
struct disc_use_t
{
	std::string player;
	std::string disc;  // "Innerflame Discipline"
	time_t start = 0;
	time_t end = 0;
	int64_t damage = 0;  // theirs (pets too) inside the fight while it was up
};

// every disc up during the shown fight (cached; rebuilt when the fight or records change)
const std::vector<disc_use_t> &Discs_InFight (const session_t *session, const view_t *view);
// the part of a use inside the fight, in seconds
int Discs_SecondsInFight (const disc_use_t &use, const fight_t &fight);

// --- player classes (app/classes.cpp)

enum
{
	CLASS_WAR,
	CLASS_CLR,
	CLASS_PAL,
	CLASS_RNG,
	CLASS_SHD,
	CLASS_DRU,
	CLASS_MNK,
	CLASS_BRD,
	CLASS_ROG,
	CLASS_SHM,
	CLASS_NEC,
	CLASS_WIZ,
	CLASS_MAG,
	CLASS_ENC,
	CLASS_BST,
	CLASS_BER,
	NUM_CLASSES
};

struct class_color_t
{
	unsigned char r, g, b;
};

void Class_Load ();
void Class_Save ();
void Class_Line (const char *line, int len, const log_event_t &event);  // every line, backlog too
int Class_Of (const std::string &name);  // CLASS_*, -1 = not known yet
void Class_Set (const std::string &name, int cls);  // by hand; -1 forgets
const char *Class_Short (int cls);  // "MNK"
const char *Class_Long (int cls);  // "Monk"

// ui_names.cpp: saying by hand who a name is (src/names.h), kept in names.txt
void NameFixes_Load ();
void UI_NameFixItems (const fight_t &fight, const std::string &row);  // menu items: a player, a pet of..., a mob
void UI_PetsOfItems (const fight_t &fight, const std::string &owner);  // a submenu for each pet that counts for them in this fight
void UI_NameFixes ();  // the list in Settings

// class_icons.cpp: class pictures from the player's own EQ folder (uifiles/default), never shipped
struct ImDrawList;
void ClassIcons_SetEqDir (const std::string &eq_dir);  // the EQ folder (next to Logs); read on first use
void ClassIcons_UseRenderer (SDL_Renderer *renderer);  // the window drawing now (textures are per renderer)
void ClassIcons_ForgetRenderer (SDL_Renderer *renderer);  // before the renderer is destroyed
float ClassIcons_Width (int cls, float height);  // 0 = no icon for that class: show the text tag
// draws the still frame, or the loop (phase = frames to start ahead); returns the width drawn
float ClassIcons_Draw (ImDrawList *draw, int cls, float x, float y, float height, bool animate, int phase = 0);
class_color_t Class_Color (int cls);

// --- buffs and spells seen (app/buffs.cpp). Their timers are triggers (src/buff_triggers.h,
// app/buff_triggers_app.cpp); these lists are what the Buffs tab offers triggers for.

// a buff seen landing on you; bar/speak are the choices from before triggers took over
struct buff_pref_t
{
	bool known = false;
	bool bar = true;
	bool speak = false;
};

void Buffs_Init (const std::string &log_path);  // loads the spell data next to the log

// your disciplines (self-only buffs), whole log, for the Replay tab's marks
struct disc_mark_t
{
	time_t when = 0;
	std::string name;
};
const std::vector<disc_mark_t> &Buffs_DiscMarks ();
void Buffs_Line (const char *line, int len, const log_event_t &event);
void Buffs_Save ();
void Buffs_SetDirty ();
bool Buffs_Ready ();
int Buffs_DataLength (const std::string &name);  // from the spell file, -1 = until removed
bool Buffs_IsBuff (const std::string &name);  // beneficial in the spell file
std::map<std::string, buff_pref_t> &Buffs_Prefs ();

// "Your <spell> spell has worn off of <target>." alerts, per spell
struct worn_pref_t
{
	bool alert = true;
	int seen = 0;
};
std::map<std::string, worn_pref_t> &Buffs_WornPrefs ();

// your spells seen landing on someone else (mez, slow, DoTs on mobs; buffs on players)
struct target_pref_t
{
	bool bar = true;
	bool warn = false;  // "<spell> fading on <target>"
	int seen = 0;
};
std::map<std::string, target_pref_t> &Buffs_TargetPrefs ();

struct spell_db_t;
const spell_db_t &Spells_Db ();  // EQ's spell data, loaded by Buffs_Init

// buff timers as triggers (app/buff_triggers_app.cpp, made by src/buff_triggers.h)
struct trigger_t;
enum buff_trigger_kind_t
{
	BUFF_ON_YOU,
	BUFF_ON_OTHERS,
	BUFF_WORN_OFF,
};
// true when `triggers` already has one for this spell
bool BuffTriggers_Have (const std::vector<trigger_t> &triggers, buff_trigger_kind_t kind, const std::string &spell);
// a trigger for this spell from the spell file, with a warning this long before it ends (0 = none);
// false when the spell file can't time it. BUFF_ON_OTHERS also adds "Your last cast" when missing.
bool BuffTriggers_Add (std::vector<trigger_t> *triggers, buff_trigger_kind_t kind, const std::string &spell, int warn_seconds);
// once: the choices made for the old built-in buff timers become triggers; how many were added
int BuffTriggers_FromOldChoices (std::vector<trigger_t> *triggers);
// the cast-keeping helper triggers on exactly while a timer needs them (added when missing); true if it changed any
bool BuffTriggers_KeepCasts (std::vector<trigger_t> *triggers);
void UI_TriggerEditor (bool *open);  // editor, a window inside the main window
void Triggers_Import (const char *path);  // adds a pack to the editor (unsaved)
void Triggers_NewFromLine (const std::string &line);  // a new trigger matching this log line, opened in the editor (unsaved)
extern bool trigger_editor_open;

// file dialogs answer later, from another thread; each purpose has a slot
enum pick_t
{
	PICK_LOG,
	PICK_TRIGGER_PACK,
	PICK_SOUND,
	PICK_BACKUP_SAVE,  // where to write a settings backup
	PICK_BACKUP_OPEN,  // a backup to restore
	PICK_TRIGGER_EXPORT,  // where to write a trigger pack
	PICK_REPLAY_EXPORT,  // where to write a replay page
	PICK_FIGHT_REPORT,  // where to write a fight report page
	NUM_PICKS
};

// opens a log for every part of the app at once (fights, buffs, {C},
// "Test on my log"); remember = keep it as the log to open next time.
// false leaves the current log as it was.
bool App_OpenLog (const std::string &path, bool remember);

void App_ShowOpenDialog (SDL_Window *parent, pick_t purpose);
void App_ShowSaveDialog (SDL_Window *parent, pick_t purpose, const std::string &suggested_name);

// copies part of the main window (x, y, w, h in window pixels) to the
// clipboard as a PNG once this frame is on screen
void App_RequestImageCopy (int x, int y, int w, int h);
void App_RequestParsePost (view_t *view, meter_mode_t mode, const std::string &text);  // Post to Discord, next frame
float UI_MeterPicture (view_t *view, meter_mode_t mode);
void UI_SetFightZone (const std::string &zone);  // the fight list's zone picker ("" = every zone)		// draws the whole table; its bottom edge
std::string App_TakePicked (pick_t purpose);  // "" until something was picked
