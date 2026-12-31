// trigger.h -- GINA-style triggers: a pattern, and what to show, say or
// play when a new log line matches it, plus optional countdown timers.
//
// Patterns match the line without its "[stamp] " prefix, ignoring case.
// Plain text patterns match anywhere in the line; regex patterns are PCRE2.
// Both understand the GINA / EQLogParser capture codes:
//   {C}          the logging character's name
//   {S} {S1}..   any text            -> {S} {S1}.. in the outputs
//   {N} {N1}..   a whole number      -> {N} {N1}..
//   {N>=50} {10<=N2<20}  a number that must pass the test to match
//   {TS}         a time ("90", "1:30", "2m:10s"); it sets the timer's length
// A trigger can be limited to some characters, can set, count or clear a
// variable ({var:name} shows it) and need a condition on one ("adds >= 3"),
// and can post its text to a webhook. A trigger can also require the line just before to match a second
// pattern (EQLogParser's "previous line"); captures from both can be used.
// Regex named groups (?<who>...) come out as {who}; {L} is the whole line,
// {COUNTER} how many times the trigger fired in a row (gaps under 10 s).
//
// The engine is plain C++ with no SDL: it hands back alerts for the app to
// show and speak, and keeps the timers ticking.

#pragma once

#include <cstdint>
#include <atomic>
#include <array>
#include <string>
#include <unordered_map>
#include <vector>

struct pcre2_real_code_8;
struct pcre2_real_match_data_8;

// what a trigger with a running timer does when it fires again.
// Numbered as EQLogParser's TriggerAgainOption, so imports map 1:1.
enum timer_again_t
{
	TIMER_START_NEW,  // another bar alongside the others
	TIMER_RESTART_ALL,  // all of this trigger's bars go, one new bar starts
	TIMER_RESTART,  // the bar with the same name starts over
	TIMER_IGNORE_ANY,  // do nothing while any of its bars run
	TIMER_IGNORE,  // do nothing while a bar with the same name runs
	NUM_TIMER_AGAIN
};

// what a trigger does to a variable when it fires
enum var_action_t
{
	VAR_NONE,
	VAR_SET,  // name = value
	VAR_ADD,  // name += step (a counter)
	VAR_CLEAR,  // forget name
	NUM_VAR_ACTIONS
};

// a webhook post waiting for the app to send
struct webhook_post_t
{
	std::string url;
	std::string text;
};

// a line that cancels a running timer
struct end_early_t
{
	std::string pattern;
	bool regex = false;
};

struct trigger_t
{
	int id = 0;  // stable while the app runs (0 = not given one yet); not saved
	std::string name;
	std::string group;  // folder path, "Raids / PoP / Time"
	std::string comments;
	bool enabled = true;
	std::string pattern;
	bool regex = false;
	std::string previous_pattern;  // the line just before must match this too ("" = any)
	bool previous_regex = false;

	std::string display;  // text overlay ("" = none)
	std::string speak;  // text to speech ("" = none)
	std::string sound;  // sound file to play ("" = none)
	int priority = 3;  // 1 is most urgent; urgent speech cuts in
	std::string window;  // alert window its text and timer show in ("" = the main Alerts)
	std::string characters;  // only for these characters, "Rizilla, Fennick" ("" = everyone)

	// a variable it changes when it fires, and a condition it needs
	int var_action = VAR_NONE;
	std::string var_name;  // codes work: "cast {spell}"
	std::string var_value;  // set: text (codes work); add: the step ("" = 1)
	float var_seconds = 0;  // set, add: the variable forgets itself this long after (0 = keeps it)
	std::string condition;  // "adds >= 3", "phase == two|three", "zone contains Hate and adds > 0" ("" = always)

	// a Discord (or other) webhook it posts to
	std::string webhook_url;
	std::string webhook_text;  // "" = its display text
	float lockout = 0;  // seconds to ignore repeats after firing
	// {COUNTER}: fires within this many seconds of the first one count up (EQLogParser's RepeatedResetTime);
	// with counter_slides each fire starts the window over (how GINA counted)
	float counter_reset = 0.75f;
	bool counter_slides = false;

	// timer, when timer_seconds > 0
	float timer_seconds = 0;
	std::string timer_name;  // "" = trigger name; capture codes work
	int timer_again = TIMER_RESTART;
	int timer_loops = 0;  // times the bar starts over by itself after ending
	float warning_seconds = 0;
	std::string warning_display;
	std::string warning_speak;
	std::string end_display;
	std::string end_speak;
	std::string end_sound;
	std::vector<end_early_t> end_early;
	// said when an end-early line stops the timer ("" = the end text and sound; "{null}" = nothing)
	std::string end_early_display;
	std::string end_early_speak;
};

// something for the app to show, say and/or play right now
struct alert_t
{
	std::string display;
	std::string speak;
	std::string sound;
	int priority = 0;
	uint64_t when_ms = 0;
	std::string window;  // the trigger's alert window ("" = main)
};

// one running countdown bar
struct live_timer_t
{
	std::string name;
	int trigger = 0;  // index into triggers (refreshed by Trig_Compile)
	int trigger_id = 0;  // trigger_t::id: survives edits that move triggers around
	uint64_t start_ms = 0;
	uint64_t end_ms = 0;
	bool warned = false;
	int loops_done = 0;
	std::vector<std::string> captures;  // for warning/end text: name, value pairs
	// eqlp: per end-early pattern, its text with this timer's captures put in ("" = the trigger's own,
	// it had none): a "{S} died" ender ends only the timer started for that {S}
	std::vector<std::string> end_keys;
};

// "{N>=50}": the number in group must pass op against value
struct number_check_t
{
	std::string group;
	char op[3] = {};  // "<", "<=", ">", ">=", "="
	double value = 0;
};

// a compiled pattern and its cheap pre-check
struct trigger_match_t
{
	pcre2_real_code_8 *code = nullptr;
	std::string literal;  // lowercase text every match must hold ("" = none)
	int gram[3] = { -1, -1, -1 };  // eqlp: hashes of 3 letters at the literal's start, middle and end (-1 = none): a line without all of them can't match
	std::vector<std::string> group_names;  // lowercased, index = group number
	int groups = 0;  // capture groups in the pattern, named or not
	std::vector<number_check_t> checks;
};

struct trigger_engine_t
{
	std::vector<trigger_t> triggers;
	std::vector<trigger_match_t> compiled;  // one per trigger
	std::vector<std::vector<trigger_match_t>> compiled_end;  // end-early patterns per trigger
	std::vector<trigger_match_t> compiled_previous;  // line-before patterns per trigger (code null = none)
	std::string previous_body;  // the last line seen, without its stamp
	std::string previous_lower;
	std::vector<uint64_t> last_fired_ms;
	std::vector<int> counter;  // {COUNTER}
	std::vector<uint64_t> counter_start_ms;  // when the {COUNTER} window opened
	std::vector<int> compiled_ids;  // trigger ids at the last compile, to carry lockouts over
	std::vector<int> enabled;  // eqlp: indexes of the enabled triggers, in order: a line walks only these
	std::vector<std::array<int, 3>> enabled_grams;  // their trigger_match_t::gram, side by side: the first check reads only this
	std::vector<char> uses_vars;  // per trigger: a text has a {var:...} code, so a match copies the variables in
	int next_id = 1;
	std::unordered_map<std::string, std::string> variables;  // lower-case name -> value
	std::unordered_map<std::string, uint64_t> variable_ends_ms;  // set for a while (var_seconds): when it's forgotten
	std::vector<webhook_post_t> webhooks;  // new posts since the app last took them
	std::vector<std::string> errors;  // per trigger, "" when the pattern compiled

	std::vector<live_timer_t> timers;
	std::unordered_map<std::string, trigger_match_t> end_cache;  // live_timer_t::end_keys -> compiled
	std::vector<alert_t> alerts;  // new since the app last took them
	pcre2_real_match_data_8 *match_data = nullptr;
	std::string player;  // {C}
};

bool Trig_Load (std::vector<trigger_t> *triggers, const char *path);
bool Trig_Save (const std::vector<trigger_t> &triggers, const char *path);

// (re)builds the patterns after triggers or the player name changed
void Trig_Compile (trigger_engine_t *engine);
void Trig_Free (trigger_engine_t *engine);

// checks one new log line (with its stamp) against every trigger; returns
// how many fired
int Trig_Line (trigger_engine_t *engine, const char *line, int len, uint64_t now_ms);

// fires timer warnings and ends that are due
void Trig_Tick (trigger_engine_t *engine, uint64_t now_ms);

// cancels every running timer
void Trig_StopAll (trigger_engine_t *engine);

// result of testing one line against one trigger, for the editor
struct trigger_test_t
{
	bool matched = false;
	std::string display;
	std::string speak;
	std::string timer_name;
	std::string error;
};

// previous_line: the line before, for triggers with a previous_pattern
trigger_test_t Trig_Test (const trigger_t &trigger, const char *player, const char *line, const char *previous_line = "");

// the variables an "only if" asks about, lowercase
std::vector<std::string> Trig_ConditionNames (const std::string &condition);

// a plain (not regex) pattern matching a log line's text: the player's name
// becomes {C} and each number {N}, {N2}..., so the same line with other
// numbers matches too. "{" and "}" are left out (they'd read as codes).
std::string Trig_PatternFromLine (const std::string &body, const std::string &player);

// every line of a log file the trigger matches: the newest `keep` are kept
// (line, what it would show and say), *matches counts them all
struct trigger_hit_t
{
	std::string line;
	std::string display;
	std::string speak;
};

// every line of the log at path the trigger fires on (the newest `keep`);
// safe on its own thread. A set *stop ends it early.
bool Trig_TestLog (const trigger_t &trigger, const char *player, const char *path, size_t keep,
	std::vector<trigger_hit_t> *hits, int *matches, std::string *error, const std::atomic<bool> *stop = nullptr);
