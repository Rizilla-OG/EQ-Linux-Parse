// trigger.cpp -- trigger matching, timers and the triggers.txt file, see trigger.h.
//
// Each pattern is turned into one PCRE2 regex (plain text is escaped
// first) and JIT compiled. Most lines match no trigger at all, so before
// running a regex the line is checked for the longest piece of fixed text
// the pattern needs; a plain substring search rules out nearly every line.

#include "trigger.h"
#include "files.h"
#include "eq_log.h"

#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>

#include <algorithm>
#include <deque>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>

namespace
{
typedef std::vector<std::pair<std::string, std::string>> values_t;  // capture name (lowercase) -> text

bool IsRegexMeta (char c)
{
	return strchr("\\^$.|?*+()[]{}", c) != nullptr;
}

// one capture code: {C} {S} {S1} {N} {N2} {N>=50} {10<=N<=20} {TS}
struct code_t
{
	char kind = 0;  // 'C', 'S', 'N' or 'T' (TS)
	std::string group;  // "s1", "n", "ts"
	std::vector<number_check_t> checks;
};

// reads an operator ("<", "<=", ">", ">=", "=", "==") into op; returns chars used
int ReadOp (const char *p, char *op)
{
	op[1] = op[2] = 0;
	if (p[0] == '<' || p[0] == '>')
	{
		op[0] = p[0];
		if (p[1] == '=')
		{
			op[1] = '=';
			return 2;
		}
		return 1;
	}
	if (p[0] == '=')
	{
		op[0] = '=';
		return p[1] == '=' ? 2 : 1;
	}
	return 0;
}

// flips "<=" to ">=" for "10<=N" read the other way round
void FlipOp (char *op)
{
	if (op[0] == '<')
		op[0] = '>';
	else if (op[0] == '>')
		op[0] = '<';
}

// reads a capture code at p; returns its length, or 0 when p is not one
int ParseCode (const char *p, code_t *code)
{
	if (p[0] != '{')
		return 0;
	const char *close = strchr(p, '}');
	if (!close || close - p > 32)
		return 0;

	// copy the inside without spaces, upper case
	std::string in;
	for (const char *q = p + 1; q < close; q++)
	{
		if (*q != ' ')
			in += (char)toupper((unsigned char)*q);
	}
	int len = (int)(close - p) + 1;
	code->checks.clear();

	if (in == "C")
	{
		code->kind = 'C';
		return len;
	}
	if (in == "TS")
	{
		code->kind = 'T';
		code->group = "ts";
		return len;
	}
	if ((in[0] == 'S') && (in.size() == 1 || (in.size() == 2 && isdigit((unsigned char)in[1]))))
	{
		code->kind = 'S';
		code->group = Str_Lower(in);
		return len;
	}

	// numbers: N, N1, N>=50, 10<=N<20
	const char *q = in.c_str();
	number_check_t left = {};
	bool has_left = false;
	if (isdigit((unsigned char)*q))
	{
		char *end;
		left.value = strtod(q, &end);
		q = end;
		int n = ReadOp(q, left.op);
		if (!n)
			return 0;
		FlipOp(left.op);
		q += n;
		has_left = true;
	}
	if (*q != 'N')
		return 0;
	q++;
	std::string group = "n";
	if (isdigit((unsigned char)*q))
		group += *q++;
	if (has_left)
	{
		left.group = group;
		code->checks.push_back(left);
	}
	if (*q)
	{
		number_check_t right = {};
		int n = ReadOp(q, right.op);
		if (!n)
			return 0;
		q += n;
		char *end;
		right.value = strtod(q, &end);
		if (end == q || *end)
			return 0;
		right.group = group;
		code->checks.push_back(right);
	}
	code->kind = 'N';
	code->group = group;
	return len;
}

void AppendEscaped (std::string &out, const char *s, int len)
{
	for (int i = 0; i < len; i++)
	{
		if (IsRegexMeta(s[i]))
			out += '\\';
		out += s[i];
	}
}

// pattern as written -> PCRE2 source with capture codes as named groups;
// number tests found on the way go into checks
std::string ToRegex (const std::string &pattern, bool regex, const std::string &player, std::vector<number_check_t> *checks)
{
	std::string out;
	const char *p = pattern.c_str();
	code_t code;
	while (*p)
	{
		int len = ParseCode(p, &code);
		if (len)
		{
			if (code.kind == 'C')
				AppendEscaped(out, player.c_str(), (int)player.size());
			else if (code.kind == 'S')
				out += "(?<" + code.group + ">.+)";
			else if (code.kind == 'T')
				out += "(?<ts>(?:\\d+[dhms]?:?){1,4})";
			else
			{
				out += "(?<" + code.group + ">\\d+)";
				checks->insert(checks->end(), code.checks.begin(), code.checks.end());
			}
			p += len;
			continue;
		}
		if (!regex && IsRegexMeta(*p))
			out += '\\';
		out += *p++;
	}
	return out;
}

// longest fixed text every match must contain, lowercased; "" if unsure
std::string FixedText (const std::string &pattern, bool regex)
{
	std::string best, run;
	auto keep = [&] ()
	{ if (run.size() > best.size()) best = run; run.clear(); };
	const char *p = pattern.c_str();
	int depth = 0;

	if (regex && pattern.find('|') != std::string::npos)
		return "";

	while (*p)
	{
		code_t code;
		int code_len = ParseCode(p, &code);
		if (code_len)
		{
			keep();
			p += code_len;
			continue;
		}
		if (!regex)
		{
			run += (char)tolower((unsigned char)*p++);
			continue;
		}

		char c = *p;
		if (c == '\\')
		{
			// \. \' etc are literal; \d \w \s \b and friends are not
			if (p[1] && !isalnum((unsigned char)p[1]))
			{
				if (depth == 0)
					run += p[1];
				else
					keep();
				p += 2;
				continue;
			}
			keep();
			p += p[1] ? 2 : 1;
			continue;
		}
		if (c == '*' || c == '+' || c == '?' || c == '{')
		{
			// the char before a quantifier may be missing or repeated
			if (!run.empty())
				run.pop_back();
			keep();
			// skip a {m,n} count whole: its digits aren't text to look for
			if (c == '{')
			{
				const char *close = strchr(p, '}');
				p = close ? close + 1 : p + 1;
			}
			else
				p++;
			continue;
		}
		if (c == '(')
			depth++;
		else if (c == ')')
			depth--;
		if (c == '[')
		{
			keep();
			while (*p && *p != ']')
				p++;
			if (*p)
				p++;
			continue;
		}
		if (IsRegexMeta(c) || depth > 0)
		{
			keep();
			p++;
			continue;
		}
		run += (char)tolower((unsigned char)c);
		p++;
	}
	keep();
	return best.size() >= 3 ? best : "";
}

// eqlp: 3-letter hashes. A line marks each of its own in a bitset; a pattern whose fixed text starts with
// letters the line doesn't have is skipped before any text search
const int GRAM_BITS = 8192;
int Gram (const char *text)
{
	unsigned a = (unsigned char)text[0], b = (unsigned char)text[1], c = (unsigned char)text[2];
	return (int)((a * 961u + b * 31u + c) & (GRAM_BITS - 1));
}

void LineGrams (const char *lower, int len, uint64_t *grams)
{
	memset(grams, 0, GRAM_BITS / 8);
	for (int i = 0; i + 2 < len; i++)
	{
		int gram = Gram(lower + i);
		grams[gram >> 6] |= 1ull << (gram & 63);
	}
}

trigger_match_t Compile (const std::string &pattern, bool regex, const std::string &player, std::string *error)
{
	trigger_match_t match = {};
	if (pattern.empty())
	{
		if (error)
			*error = "empty pattern";
		return match;
	}

	std::string source = ToRegex(pattern, regex, player, &match.checks);
	int err;
	PCRE2_SIZE err_at;
	match.code = pcre2_compile((PCRE2_SPTR)source.c_str(), source.size(), PCRE2_CASELESS | PCRE2_DUPNAMES, &err, &err_at, nullptr);
	if (!match.code)
	{
		if (error)
		{
			PCRE2_UCHAR msg[256];
			pcre2_get_error_message(err, msg, sizeof(msg));
			*error = std::string(reinterpret_cast<const char *>(msg)) + " at " + std::to_string(err_at);
		}
		return match;
	}
	pcre2_jit_compile(match.code, PCRE2_JIT_COMPLETE);
	match.literal = FixedText(pattern, regex);
	if (match.literal.size() >= 3)
	{
		size_t last = match.literal.size() - 3;
		match.gram[0] = Gram(match.literal.c_str());
		match.gram[1] = Gram(match.literal.c_str() + last / 2);
		match.gram[2] = Gram(match.literal.c_str() + last);
	}

	uint32_t capture_count = 0;
	pcre2_pattern_info(match.code, PCRE2_INFO_CAPTURECOUNT, &capture_count);
	match.groups = (int)capture_count;
	if ((int)match.group_names.size() <= match.groups)
		match.group_names.resize(match.groups + 1);

	// name table: entries of [2-byte group number][name\0]
	uint32_t count = 0, entry_size = 0;
	PCRE2_SPTR table = nullptr;
	pcre2_pattern_info(match.code, PCRE2_INFO_NAMECOUNT, &count);
	pcre2_pattern_info(match.code, PCRE2_INFO_NAMEENTRYSIZE, &entry_size);
	pcre2_pattern_info(match.code, PCRE2_INFO_NAMETABLE, &table);
	for (uint32_t i = 0; i < count; i++)
	{
		const unsigned char *entry = table + i * entry_size;
		int group = (entry[0] << 8) | entry[1];
		if ((int)match.group_names.size() <= group)
			match.group_names.resize(group + 1);
		match.group_names[group] = Str_Lower(reinterpret_cast<const char *>(entry) + 2);
	}
	return match;
}

void FreeMatch (trigger_match_t &match)
{
	if (match.code)
		pcre2_code_free(match.code);
	match.code = nullptr;
}

// a work limit on every match: a pack's regex that backtracks without end
// (a "catastrophic" pattern) gives up on that line instead of freezing the
// app, which matches every log line on the main thread
pcre2_match_context *MatchLimits ()
{
	static pcre2_match_context *limits;
	if (!limits)
	{
		limits = pcre2_match_context_create(nullptr);
		pcre2_set_match_limit(limits, 200000);  // a sane pattern on a log line uses a few hundred
		pcre2_set_depth_limit(limits, 10000);
	}
	return limits;
}

// runs m on body; lower is body lowercased for the pre-check
bool Match (const trigger_match_t &match, const char *body, int len, const char *lower, pcre2_match_data *md)
{
	if (!match.code)
		return false;
	if (!match.literal.empty() && !strstr(lower, match.literal.c_str()))
		return false;
	if (pcre2_match(match.code, (PCRE2_SPTR)body, len, 0, 0, md, MatchLimits()) < 0)
		return false;

	// number tests: every {N>=50} style condition must hold
	if (match.checks.empty())
		return true;
	PCRE2_SIZE *ov = pcre2_get_ovector_pointer(md);
	int pairs = (int)pcre2_get_ovector_count(md);
	for (const number_check_t &c : match.checks)
	{
		for (int g = 1; g < (int)match.group_names.size() && g < pairs; g++)
		{
			if (match.group_names[g] != c.group || ov[2 * g] == PCRE2_UNSET)
				continue;
			double n = atof(std::string(body + ov[2 * g], ov[2 * g + 1] - ov[2 * g]).c_str());
			bool ok = c.op[0] == '<'   ? (c.op[1] ? n <= c.value : n < c.value)
					  : c.op[0] == '>' ? (c.op[1] ? n >= c.value : n > c.value)
									   : n == c.value;
			if (!ok)
				return false;
			break;
		}
	}
	return true;
}

// "90", "1:30", "1:02:03", "2m:10s" -> seconds; 0 when unreadable
double TimeToSeconds (const std::string &text)
{
	double total = 0, part = 0;
	bool any = false;
	const char *p = text.c_str();
	while (*p)
	{
		if (isdigit((unsigned char)*p))
		{
			part = part * 10 + (*p - '0');
			any = true;
		}
		else if (*p == 'd' || *p == 'h' || *p == 'm' || *p == 's')
		{
			total += part * (*p == 'd' ? 86400 : *p == 'h' ? 3600
											 : *p == 'm'   ? 60
														   : 1);
			part = 0;
		}
		else if (*p == ':')
		{
			total = (total + part) * 60;
			part = 0;
		}
		p++;
	}
	return any ? total + part : 0;
}

// capture values of the last match, plus {C} and {L}
values_t Values (const trigger_match_t &match, const char *body, int len, pcre2_match_data *md, const std::string &player)
{
	values_t values;
	values.push_back({ "c", player });
	values.push_back({ "l", std::string(body, len) });

	PCRE2_SIZE *ov = pcre2_get_ovector_pointer(md);
	uint32_t pairs = pcre2_get_ovector_count(md);
	for (int g = 1; g < (int)match.group_names.size() && g < (int)pairs; g++)
	{
		// eqlp: a group with no name is {1}, {2}... as in EQLogParser (one that took no part is "")
		if (match.group_names[g].empty())
		{
			std::string text = ov[2 * g] == PCRE2_UNSET ? "" : std::string(body + ov[2 * g], ov[2 * g + 1] - ov[2 * g]);
			values.push_back({ std::to_string(g), text });
			continue;
		}
		if (ov[2 * g] == PCRE2_UNSET)
			continue;
		// with duplicate names the first group that took part wins
		bool have = false;
		for (const auto &v : values)
			have |= v.first == match.group_names[g];
		if (!have)
			values.push_back({ match.group_names[g], std::string(body + ov[2 * g], ov[2 * g + 1] - ov[2 * g]) });
	}
	return values;
}

// replaces {name} (or EQLogParser's ${name}) with its capture; unknown
// codes stay as written
std::string Expand (const std::string &text, const values_t &values)
{
	std::string out;
	size_t i = 0;
	while (i < text.size())
	{
		size_t open = text[i] == '$' && i + 1 < text.size() && text[i + 1] == '{' ? i + 1 : i;
		size_t close = text[open] == '{' ? text.find('}', open) : std::string::npos;
		if (close != std::string::npos)
		{
			std::string key = Str_Lower(text.substr(open + 1, close - open - 1));
			auto found = std::find_if(values.begin(), values.end(), [&] (const auto &v)
				{ return v.first == key; });
			if (found != values.end())
			{
				out += found->second;
				i = close + 1;
				continue;
			}
		}
		out += text[i++];
	}
	return out;
}

void PushAlert (trigger_engine_t *engine, const std::string &display, const std::string &speak, const std::string &sound,
	int priority, uint64_t now_ms, const std::string &window = "")
{
	if (display.empty() && speak.empty() && sound.empty())
		return;
	engine->alerts.push_back({ display, speak, sound, priority, now_ms, window });
}

// the line without its "[Sat Nov 28 19:33:41 2026] " stamp
const char *Body (const char *line, int *len)
{
	while (*len > 0 && (line[*len - 1] == '\n' || line[*len - 1] == '\r'))
		(*len)--;
	if (*len >= 27 && line[0] == '[' && line[25] == ']')
	{
		*len -= 27;
		return line + 27;
	}
	return line;
}

// "\n" and "\r" in the file stand for line breaks inside a value
std::string Escape (const std::string &s)
{
	std::string out;
	for (char c : s)
	{
		if (c == '\\')
			out += "\\\\";
		else if (c == '\n')
			out += "\\n";
		else if (c == '\r')
			out += "\\r";  // packs from Windows hold \r\n
		else
			out += c;
	}
	return out;
}

std::string Unescape (const char *s)
{
	std::string out;
	for (; *s; s++)
	{
		if (*s == '\\' && s[1])
		{
			s++;
			out += *s == 'n' ? '\n' : *s == 'r' ? '\r'
												: *s;
		}
		else
			out += *s;
	}
	return out;
}
}

bool Trig_Load (std::vector<trigger_t> *triggers, const char *path)
{
	FILE *file = fopen(path, "r");
	if (!file)
		return false;

	triggers->clear();
	trigger_t *trigger = nullptr;
	std::string whole;
	while (Log_ReadLine(file, &whole))  // values can be long: read whole lines
	{
		whole.resize(strcspn(whole.c_str(), "\r\n"));
		char *line = &whole[0];
		if (!strcmp(line, "[trigger]"))
		{
			triggers->push_back(trigger_t());
			trigger = &triggers->back();
			continue;
		}
		char *eq = strchr(line, '=');
		if (!trigger || !eq)
			continue;
		*eq = 0;
		const char *key = line;
		std::string value = Unescape(eq + 1);
		float number = (float)atof(value.c_str());

		if (!strcmp(key, "name"))
			trigger->name = value;
		else if (!strcmp(key, "group"))
			trigger->group = value;
		else if (!strcmp(key, "comments"))
			trigger->comments = value;
		else if (!strcmp(key, "enabled"))
			trigger->enabled = number != 0;
		else if (!strcmp(key, "pattern"))
			trigger->pattern = value;
		else if (!strcmp(key, "regex"))
			trigger->regex = number != 0;
		else if (!strcmp(key, "display"))
			trigger->display = value;
		else if (!strcmp(key, "speak"))
			trigger->speak = value;
		else if (!strcmp(key, "sound"))
			trigger->sound = value;
		else if (!strcmp(key, "priority"))
			trigger->priority = (int)number;
		else if (!strcmp(key, "window"))
			trigger->window = value;
		else if (!strcmp(key, "characters"))
			trigger->characters = value;
		else if (!strcmp(key, "var_action"))
			trigger->var_action = (int)number;
		else if (!strcmp(key, "var_name"))
			trigger->var_name = value;
		else if (!strcmp(key, "var_value"))
			trigger->var_value = value;
		else if (!strcmp(key, "var_seconds"))
			trigger->var_seconds = (float)number;
		else if (!strcmp(key, "condition"))
			trigger->condition = value;
		else if (!strcmp(key, "webhook_url"))
			trigger->webhook_url = value;
		else if (!strcmp(key, "webhook_text"))
			trigger->webhook_text = value;
		else if (!strcmp(key, "lockout"))
			trigger->lockout = number;
		else if (!strcmp(key, "timer_seconds"))
			trigger->timer_seconds = number;
		else if (!strcmp(key, "timer_name"))
			trigger->timer_name = value;
		else if (!strcmp(key, "timer_again"))
			trigger->timer_again = (int)number;
		else if (!strcmp(key, "timer_loops"))
			trigger->timer_loops = (int)number;
		else if (!strcmp(key, "warning_seconds"))
			trigger->warning_seconds = number;
		else if (!strcmp(key, "warning_display"))
			trigger->warning_display = value;
		else if (!strcmp(key, "warning_speak"))
			trigger->warning_speak = value;
		else if (!strcmp(key, "end_display"))
			trigger->end_display = value;
		else if (!strcmp(key, "end_speak"))
			trigger->end_speak = value;
		else if (!strcmp(key, "end_sound"))
			trigger->end_sound = value;
		else if (!strcmp(key, "end_early"))
			trigger->end_early.push_back({ value, false });
		else if (!strcmp(key, "end_early_re"))
			trigger->end_early.push_back({ value, true });
		else if (!strcmp(key, "end_early_display"))
			trigger->end_early_display = value;
		else if (!strcmp(key, "end_early_speak"))
			trigger->end_early_speak = value;
		else if (!strcmp(key, "counter_reset"))
			trigger->counter_reset = number;
		else if (!strcmp(key, "counter_slides"))
			trigger->counter_slides = number != 0;
		else if (!strcmp(key, "previous_pattern"))
			trigger->previous_pattern = value;
		else if (!strcmp(key, "previous_regex"))
			trigger->previous_regex = number != 0;
	}
	fclose(file);
	return true;
}

bool Trig_Save (const std::vector<trigger_t> &triggers, const char *path)
{
	return File_WriteAtomic(path, [&] (FILE *file)
		{
		auto	text = [file](const char *key, const std::string &value)
			{ if (!value.empty()) fprintf(file, "%s=%s\n", key, Escape(value).c_str()); };
		auto	number = [file](const char *key, double value)
			{ if (value != 0) fprintf(file, "%s=%g\n", key, value); };

		for (const trigger_t &trigger : triggers)
		{
			fprintf(file, "[trigger]\n");
			text("name", trigger.name);
			text("group", trigger.group);
			text("comments", trigger.comments);
			fprintf(file, "enabled=%d\n", trigger.enabled ? 1 : 0);
			text("pattern", trigger.pattern);
			number("regex", trigger.regex);
			text("display", trigger.display);
			text("speak", trigger.speak);
			text("sound", trigger.sound);
			fprintf(file, "priority=%d\n", trigger.priority);
			text("window", trigger.window);
			text("characters", trigger.characters);
			number("var_action", trigger.var_action);
			text("var_name", trigger.var_name);
			text("var_value", trigger.var_value);
			number("var_seconds", trigger.var_seconds);
			text("condition", trigger.condition);
			text("webhook_url", trigger.webhook_url);
			text("webhook_text", trigger.webhook_text);
			number("lockout", trigger.lockout);
			number("timer_seconds", trigger.timer_seconds);
			text("timer_name", trigger.timer_name);
			fprintf(file, "timer_again=%d\n", trigger.timer_again);
			number("timer_loops", trigger.timer_loops);
			number("warning_seconds", trigger.warning_seconds);
			text("warning_display", trigger.warning_display);
			text("warning_speak", trigger.warning_speak);
			text("end_display", trigger.end_display);
			text("end_speak", trigger.end_speak);
			text("end_sound", trigger.end_sound);
			for (const end_early_t &ender : trigger.end_early)
				text(ender.regex ? "end_early_re" : "end_early", ender.pattern);
			text("end_early_display", trigger.end_early_display);
			text("end_early_speak", trigger.end_early_speak);
			if (trigger.counter_reset != 0.75f)
				fprintf(file, "counter_reset=%g\n", trigger.counter_reset);
			number("counter_slides", trigger.counter_slides);
			text("previous_pattern", trigger.previous_pattern);
			number("previous_regex", trigger.previous_regex);
			fprintf(file, "\n");
		} });
}

void Trig_Free (trigger_engine_t *engine)
{
	for (trigger_match_t &match : engine->compiled)
		FreeMatch(match);
	for (auto &list : engine->compiled_end)
	{
		for (trigger_match_t &match : list)
			FreeMatch(match);
	}
	for (trigger_match_t &previous : engine->compiled_previous)
		FreeMatch(previous);
	for (auto &[key, match] : engine->end_cache)
		FreeMatch(match);
	engine->end_cache.clear();  // running timers keep their keys and compile them again when next used
	engine->compiled.clear();
	engine->compiled_end.clear();
	engine->compiled_previous.clear();
	if (engine->match_data)
		pcre2_match_data_free(engine->match_data);
	engine->match_data = nullptr;
}

// eqlp: does any of the trigger's texts use a {var:name} code
static bool UsesVars (const trigger_t &trigger)
{
	auto has = [] (const std::string &text)
	{ return Str_Lower(text).find("{var:") != std::string::npos; };
	for (const std::string *text : { &trigger.display, &trigger.speak, &trigger.var_name, &trigger.var_value, &trigger.condition,
			 &trigger.webhook_text, &trigger.timer_name, &trigger.warning_display, &trigger.warning_speak, &trigger.end_display,
			 &trigger.end_speak, &trigger.end_early_display, &trigger.end_early_speak })
	{
		if (has(*text))
			return true;
	}
	return std::any_of(trigger.end_early.begin(), trigger.end_early.end(), [&] (const end_early_t &end)
		{ return has(end.pattern); });
}

void Trig_Compile (trigger_engine_t *engine)
{
	Trig_Free(engine);

	// new triggers (loaded, added, imported, copied) get an id
	for (trigger_t &trigger : engine->triggers)
	{
		if (trigger.id <= 0)
			trigger.id = engine->next_id++;
		else
			engine->next_id = std::max(engine->next_id, trigger.id + 1);
	}

	// lockout and {COUNTER} state carries over to the same triggers
	struct kept_t
	{
		uint64_t last_fired_ms;
		int counter;
		uint64_t counter_start_ms;
	};
	std::unordered_map<int, kept_t> kept;
	for (size_t i = 0; i < engine->compiled_ids.size() && i < engine->last_fired_ms.size(); i++)
		kept[engine->compiled_ids[i]] = { engine->last_fired_ms[i], engine->counter[i], engine->counter_start_ms[i] };

	// only enabled triggers are compiled: a big imported pack is mostly off
	size_t n = engine->triggers.size();
	engine->compiled.resize(n);
	engine->compiled_end.resize(n);
	engine->compiled_previous.resize(n);
	engine->errors.assign(n, "");
	engine->last_fired_ms.assign(n, 0);
	engine->counter.assign(n, 0);
	engine->counter_start_ms.assign(n, 0);
	engine->compiled_ids.resize(n);
	engine->uses_vars.assign(n, 0);
	engine->enabled.clear();
	engine->enabled_grams.clear();
	for (size_t i = 0; i < n; i++)
	{
		engine->compiled_ids[i] = engine->triggers[i].id;
		engine->uses_vars[i] = UsesVars(engine->triggers[i]);
		if (engine->triggers[i].enabled)
			engine->enabled.push_back((int)i);
		auto old = kept.find(engine->triggers[i].id);
		if (old != kept.end())
		{
			engine->last_fired_ms[i] = old->second.last_fired_ms;
			engine->counter[i] = old->second.counter;
			engine->counter_start_ms[i] = old->second.counter_start_ms;
		}
	}
	for (size_t i = 0; i < n; i++)
	{
		const trigger_t &trigger = engine->triggers[i];
		if (!trigger.enabled)
			continue;
		engine->compiled[i] = Compile(trigger.pattern, trigger.regex, engine->player, &engine->errors[i]);
		if (!trigger.previous_pattern.empty())
			engine->compiled_previous[i] = Compile(trigger.previous_pattern, trigger.previous_regex, engine->player, nullptr);
		for (const end_early_t &ender : trigger.end_early)
		{
			if (!ender.pattern.empty())
				engine->compiled_end[i].push_back(Compile(ender.pattern, ender.regex, engine->player, nullptr));
		}
	}
	engine->match_data = pcre2_match_data_create(64, nullptr);

	// running timers follow their trigger by id; ones whose trigger went
	// away or was turned off stop
	std::unordered_map<int, int> index_of;
	for (size_t i = 0; i < n; i++)
		index_of[engine->triggers[i].id] = (int)i;
	for (size_t i = 0; i < engine->timers.size();)
	{
		auto found = index_of.find(engine->timers[i].trigger_id);
		if (found == index_of.end() || !engine->triggers[found->second].enabled)
		{
			engine->timers.erase(engine->timers.begin() + i);
			continue;
		}
		engine->timers[i].trigger = found->second;
		i++;
	}
	for (int index : engine->enabled)
	{
		const int *gram = engine->compiled[(size_t)index].gram;
		engine->enabled_grams.push_back({ gram[0], gram[1], gram[2] });
	}
}

namespace
{
// "Rizilla, Fennick" holds name (any case)?
bool NameInList (const std::string &list, const std::string &name)
{
	std::string wanted = Str_Lower(name);
	size_t start = 0;
	while (start <= list.size())
	{
		size_t comma = list.find(',', start);
		std::string one = list.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
		size_t first = one.find_first_not_of(' '), last = one.find_last_not_of(' ');
		if (first != std::string::npos && Str_Lower(one.substr(first, last - first + 1)) == wanted)
			return true;
		if (comma == std::string::npos)
			break;
		start = comma + 1;
	}
	return false;
}

// one part of an "only if": a variable, how it's compared, with what
struct condition_part_t
{
	std::string name;  // lowercase
	std::string how;
	std::string want;
};

// where the comparing starts in a piece of an "only if", and by what; npos when nothing is compared
size_t FindCompare (const std::string &piece, std::string *how)
{
	size_t first = std::string::npos;
	for (const char *op : { ">=", "<=", "==", "!=", ">", "<", "=", " contains " })  // longer ones first
	{
		size_t at = Str_Lower(piece).find(op);
		if (at < first)
		{
			first = at;
			*how = op;
		}
	}
	return first;
}

// "zone == Hate and adds >= 3" -> its parts. An "and" inside a value ("boss == Tick and Tock") stays there:
// only one with a comparison after it starts a new part
std::vector<condition_part_t> SplitCondition (const std::string &condition)
{
	std::vector<std::string> pieces;
	std::string lower = Str_Lower(condition), how;
	size_t from = 0;
	while (from <= condition.size())
	{
		size_t at = std::min(lower.find(" and ", from), condition.size());
		std::string piece = condition.substr(from, at - from);
		if (!pieces.empty() && (FindCompare(piece, &how) == std::string::npos || FindCompare(pieces.back(), &how) == std::string::npos))
			pieces.back() += " and " + piece;
		else
			pieces.push_back(piece);
		from = at + 5;
	}

	auto trim = [] (const std::string &text)
	{
		size_t first = text.find_first_not_of(' '), last = text.find_last_not_of(' ');
		return first == std::string::npos ? std::string() : text.substr(first, last - first + 1);
	};
	std::vector<condition_part_t> parts;
	for (const std::string &piece : pieces)
	{
		size_t at = FindCompare(piece, &how);
		if (at != std::string::npos)
			parts.push_back({ Str_Lower(trim(piece.substr(0, at))), how, trim(piece.substr(at + how.size())) });
	}
	return parts;
}

// below, at or above 0. Numbers compare as numbers, anything else as text (any case)
int CompareValues (const std::string &have, const std::string &want)
{
	char *have_end, *want_end;
	double have_number = strtod(have.c_str(), &have_end);
	double want_number = strtod(want.c_str(), &want_end);
	if (have.empty() || want.empty() || *have_end || *want_end)
		return Str_Lower(have).compare(Str_Lower(want));
	return have_number < want_number ? -1 : have_number > want_number ? 1
																	  : 0;
}

// "adds >= 3" / "phase == two|three" / "zone contains Hate and boss != " against the variables: every part
// must hold, and "a|b" is either. A variable never set reads as "".
bool ConditionHolds (const std::string &condition, const std::unordered_map<std::string, std::string> &variables)
{
	for (const condition_part_t &part : SplitCondition(condition))
	{
		auto found = variables.find(part.name);
		const std::string have = found == variables.end() ? "" : found->second;
		bool contains = part.how == " contains ";
		if (contains || part.how == "==" || part.how == "=" || part.how == "!=")
		{
			bool any = false;
			size_t from = 0;
			while (from <= part.want.size() && !any)
			{
				size_t bar = std::min(part.want.find('|', from), part.want.size());
				std::string one = part.want.substr(from, bar - from);
				any = contains ? Str_Lower(have).find(Str_Lower(one)) != std::string::npos : CompareValues(have, one) == 0;
				from = bar + 1;
			}
			if (any == (part.how == "!="))
				return false;
			continue;
		}
		int order = CompareValues(have, part.want);
		bool holds = part.how == ">=" ? order >= 0 : part.how == "<=" ? order <= 0
												 : part.how == ">"    ? order > 0
																	  : order < 0;
		if (!holds)
			return false;
	}
	return true;  // nothing compared: nothing to check
}

// starts (or restarts) a timer for trigger i, following its fires-again rule
// eqlp: EQLogParser puts the start line's captures into a timer's end-early patterns, so "{S} died" ends
// only the timer started for that {S}. {C}, {L}, {TS} and {COUNTER} are left to the pattern itself.
std::string FillEndPattern (const std::string &pattern, bool regex, const values_t &values)
{
	std::string out;
	size_t i = 0;
	while (i < pattern.size())
	{
		size_t open = pattern[i] == '$' && i + 1 < pattern.size() && pattern[i + 1] == '{' ? i + 1 : i;
		size_t close = pattern[open] == '{' ? pattern.find('}', open) : std::string::npos;
		if (close != std::string::npos)
		{
			std::string key = Str_Lower(pattern.substr(open + 1, close - open - 1));
			bool word = !key.empty() && std::all_of(key.begin(), key.end(), [] (unsigned char c)
											{ return isalnum(c) || c == '_'; });
			bool own_code = key == "c" || key == "l" || key == "ts" || key == "counter";
			auto found = std::find_if(values.begin(), values.end(), [&] (const auto &v)
				{ return v.first == key; });
			if (word && !own_code && found != values.end())
			{
				// a regex gets the text escaped; a plain pattern is escaped later, by ToRegex
				if (regex)
					AppendEscaped(out, found->second.c_str(), (int)found->second.size());
				else
					out += found->second;
				i = close + 1;
				continue;
			}
		}
		out += pattern[i++];
	}
	return out;
}

// frees cached end-early patterns no running timer uses
void DropUnusedEnds (trigger_engine_t *engine)
{
	std::unordered_map<std::string, bool> used;
	for (const live_timer_t &timer : engine->timers)
	{
		for (const std::string &key : timer.end_keys)
			used[key] = true;
	}
	for (auto it = engine->end_cache.begin(); it != engine->end_cache.end();)
	{
		if (used.count(it->first))
		{
			++it;
			continue;
		}
		FreeMatch(it->second);
		it = engine->end_cache.erase(it);
	}
}

void StartTimer (trigger_engine_t *engine, int i, const values_t &values, double seconds, uint64_t now_ms)
{
	const trigger_t &trigger = engine->triggers[i];
	std::string name = Expand(trigger.timer_name.empty() ? trigger.name : trigger.timer_name, values);
	auto mine = [i] (const live_timer_t &timer)
	{ return timer.trigger == i; };
	auto same = [i, &name] (const live_timer_t &timer)
	{ return timer.trigger == i && timer.name == name; };
	auto &timers = engine->timers;

	switch (trigger.timer_again)
	{
	case TIMER_RESTART_ALL:
		timers.erase(std::remove_if(timers.begin(), timers.end(), mine), timers.end());
		break;
	case TIMER_RESTART:
		timers.erase(std::remove_if(timers.begin(), timers.end(), same), timers.end());
		break;
	case TIMER_IGNORE_ANY:
		if (std::any_of(timers.begin(), timers.end(), mine))
			return;
		break;
	case TIMER_IGNORE:
		if (std::any_of(timers.begin(), timers.end(), same))
			return;
		break;
	default:
		break;
	}

	live_timer_t timer;
	timer.name = name;
	timer.trigger = i;
	timer.trigger_id = trigger.id;
	timer.start_ms = now_ms;
	timer.end_ms = now_ms + (uint64_t)(seconds * 1000);
	timer.warned = false;
	timer.loops_done = 0;
	for (const auto &v : values)
	{
		timer.captures.push_back(v.first);
		timer.captures.push_back(v.second);
	}
	for (const end_early_t &ender : trigger.end_early)
	{
		if (ender.pattern.empty())
			continue;  // as in Trig_Compile, so end_keys lines up with compiled_end
		std::string filled = FillEndPattern(ender.pattern, ender.regex, values);
		timer.end_keys.push_back(filled == ender.pattern ? "" : (ender.regex ? "r" : "p") + filled);
	}
	timers.push_back(timer);
}

// the end-early pattern k of a running timer, compiled
const trigger_match_t &EndMatch (trigger_engine_t *engine, const live_timer_t &timer, int k)
{
	static const trigger_match_t none = {};
	const std::vector<trigger_match_t> &own = engine->compiled_end[timer.trigger];
	if (k >= (int)timer.end_keys.size() || timer.end_keys[k].empty())
		return k < (int)own.size() ? own[k] : none;
	const std::string &key = timer.end_keys[k];
	auto found = engine->end_cache.find(key);
	if (found == engine->end_cache.end())
	{
		// timers whose names come and go could fill it without end: keep only what running timers use
		if (engine->end_cache.size() >= 256)
			DropUnusedEnds(engine);
		found = engine->end_cache.emplace(key, Compile(key.substr(1), key[0] == 'r', engine->player, nullptr)).first;
	}
	return found->second;
}

// "" falls back to the other text; "{null}" means say nothing
const std::string &OrElse (const std::string &text, const std::string &fallback)
{
	static const std::string nothing;
	if (Str_Lower(text) == "{null}")
		return nothing;
	return text.empty() ? fallback : text;
}

const std::string *Find (const values_t &values, const char *key)
{
	auto found = std::find_if(values.begin(), values.end(), [&] (const auto &v)
		{ return v.first == key; });
	return found != values.end() ? &found->second : nullptr;
}
}

int Trig_Line (trigger_engine_t *engine, const char *line, int len, uint64_t now_ms)
{
	if (!engine->match_data)
		return 0;
	int fired = 0;

	// variables set for a while (var_seconds) whose time is up are forgotten
	for (auto it = engine->variable_ends_ms.begin(); it != engine->variable_ends_ms.end();)
	{
		if (now_ms < it->second)
		{
			++it;
			continue;
		}
		engine->variables.erase(it->first);
		it = engine->variable_ends_ms.erase(it);
	}

	const char *body = Body(line, &len);
	static std::string lower_line;  // kept between calls: no allocation per line
	lower_line.assign(body, len);
	std::transform(lower_line.begin(), lower_line.end(), lower_line.begin(), [] (unsigned char ch)
		{ return (char)tolower(ch); });
	const char *lower = lower_line.c_str();

	// early enders first, so a line that restarts a timer can't also kill it
	for (size_t i = 0; i < engine->timers.size();)
	{
		const live_timer_t &timer = engine->timers[i];
		int enders = (int)engine->compiled_end[timer.trigger].size();
		int hit = -1;
		for (int k = 0; k < enders && hit < 0; k++)
		{
			if (Match(EndMatch(engine, timer, k), body, len, lower, engine->match_data))
				hit = k;
		}
		if (hit < 0)
		{
			i++;
			continue;
		}

		// eqlp: says its end-early text, or else its end text (EQLogParser does the same)
		const trigger_t &trigger = engine->triggers[timer.trigger];
		values_t values = Values(EndMatch(engine, timer, hit), body, len, engine->match_data, engine->player);
		for (size_t k = 0; k + 1 < timer.captures.size(); k += 2)
			values.push_back({ timer.captures[k], timer.captures[k + 1] });
		const std::string &speak = OrElse(trigger.end_early_speak, trigger.end_speak);
		const std::string &sound = trigger.end_early_speak.empty() ? trigger.end_sound : "";
		PushAlert(engine, Expand(OrElse(trigger.end_early_display, trigger.end_display), values), Expand(speak, values), sound,
			trigger.priority, now_ms, trigger.window);
		engine->timers.erase(engine->timers.begin() + i);
	}

	static uint64_t grams[GRAM_BITS / 64];
	LineGrams(lower, len, grams);
	for (size_t k = 0; k < engine->enabled.size(); k++)
	{
		const std::array<int, 3> &gram = engine->enabled_grams[k];
		auto has = [] (int g)
		{ return (grams[g >> 6] >> (g & 63)) & 1; };
		if (gram[0] >= 0 && !(has(gram[0]) && has(gram[1]) && has(gram[2])))
			continue;  // the cheap test first, without touching the trigger
		size_t i = (size_t)engine->enabled[k];
		const trigger_t &trigger = engine->triggers[i];
		if (!trigger.enabled || !Match(engine->compiled[i], body, len, lower, engine->match_data))
			continue;
		uint64_t last = engine->last_fired_ms[i];
		if (trigger.lockout > 0 && last && now_ms - last < (uint64_t)(trigger.lockout * 1000))
			continue;
		values_t values = Values(engine->compiled[i], body, len, engine->match_data, engine->player);

		// the line before must match too; its captures fill in what this line's don't
		const trigger_match_t &previous = engine->compiled_previous[i];
		if (previous.code)
		{
			const std::string &before = engine->previous_body;
			if (before.empty() || !Match(previous, before.c_str(), (int)before.size(), engine->previous_lower.c_str(), engine->match_data))
				continue;
			values_t earlier = Values(previous, before.c_str(), (int)before.size(), engine->match_data, engine->player);
			values.insert(values.end(), earlier.begin(), earlier.end());
		}

		// only for some characters
		if (!trigger.characters.empty() && !NameInList(trigger.characters, engine->player))
			continue;

		// its condition on a variable, then what it does to one ({var:x} codes only where a text has one)
		if (i < engine->uses_vars.size() && engine->uses_vars[i])
		{
			for (auto &[name, value] : engine->variables)
				values.push_back({ "var:" + name, value });
		}
		if (!trigger.condition.empty() && !ConditionHolds(Expand(trigger.condition, values), engine->variables))
			continue;
		if (trigger.var_action != VAR_NONE && !trigger.var_name.empty())
		{
			std::string name = Str_Lower(Expand(trigger.var_name, values));  // codes work: "cast {spell}"
			engine->variable_ends_ms.erase(name);
			if (trigger.var_action == VAR_SET)
			{
				engine->variables[name] = Expand(trigger.var_value, values);
				if (trigger.var_seconds > 0)
					engine->variable_ends_ms[name] = now_ms + (uint64_t)(trigger.var_seconds * 1000);
			}
			else if (trigger.var_action == VAR_ADD)
			{
				double step = trigger.var_value.empty() ? 1 : atof(Expand(trigger.var_value, values).c_str());
				double now_value = atof(engine->variables[name].c_str()) + step;
				char text[32];
				snprintf(text, sizeof(text), "%g", now_value);
				// cppcheck-suppress autoVariables ; false positive: the std::string copies the buffer, no address is kept
				engine->variables[name] = text;
				if (trigger.var_seconds > 0)  // eqlp: a counter that starts over after a quiet while
					engine->variable_ends_ms[name] = now_ms + (uint64_t)(trigger.var_seconds * 1000);
			}
			else
				engine->variables.erase(name);
			for (auto &value : values)
			{
				if (value.first == "var:" + name)
					value.second = engine->variables.count(name) ? engine->variables[name] : "";
			}
			if (!std::any_of(values.begin(), values.end(), [&] (const auto &value)
					{ return value.first == "var:" + name; }) &&
				engine->variables.count(name))
				values.push_back({ "var:" + name, engine->variables[name] });
		}

		// {COUNTER}: fires within counter_reset seconds of the window's start count up, as EQLogParser counts
		// (whole seconds past the start, so with the 0.75 s default it's the fires in the same second)
		uint64_t &window = engine->counter_start_ms[i];
		if (!last || (now_ms - window) / 1000 > trigger.counter_reset)
		{
			engine->counter[i] = 1;
			window = now_ms;
		}
		else
		{
			engine->counter[i]++;
			if (trigger.counter_slides)
				window = now_ms;
		}
		engine->last_fired_ms[i] = now_ms;
		fired++;
		values.push_back({ "counter", std::to_string(engine->counter[i]) });
		PushAlert(engine, Expand(trigger.display, values), Expand(trigger.speak, values), trigger.sound, trigger.priority, now_ms, trigger.window);
		if (!trigger.webhook_url.empty())
		{
			std::string text = Expand(trigger.webhook_text.empty() ? trigger.display : trigger.webhook_text, values);
			if (!text.empty())
				engine->webhooks.push_back({ trigger.webhook_url, text });
		}

		// {TS} in the line sets the length, else the trigger's own
		double seconds = trigger.timer_seconds;
		const std::string *ts = Find(values, "ts");
		if (ts && TimeToSeconds(*ts) > 0)
			seconds = TimeToSeconds(*ts);
		if (seconds > 0)
			StartTimer(engine, (int)i, values, seconds, now_ms);
	}
	engine->previous_body.assign(body, len);
	engine->previous_lower = lower_line;
	return fired;
}

void Trig_Tick (trigger_engine_t *engine, uint64_t now_ms)
{
	for (size_t i = 0; i < engine->timers.size();)
	{
		live_timer_t &timer = engine->timers[i];
		const trigger_t &trigger = engine->triggers[timer.trigger];

		values_t values;
		for (size_t k = 0; k + 1 < timer.captures.size(); k += 2)
			values.push_back({ timer.captures[k], timer.captures[k + 1] });

		// eqlp: a warning as long as the timer, or longer, is skipped (EQLogParser does the same)
		uint64_t warning_ms = (uint64_t)(trigger.warning_seconds * 1000);
		if (!timer.warned && trigger.warning_seconds > 0 && warning_ms < timer.end_ms - timer.start_ms && now_ms + warning_ms >= timer.end_ms)
		{
			timer.warned = true;
			PushAlert(engine, Expand(trigger.warning_display, values), Expand(trigger.warning_speak, values), "", trigger.priority, now_ms, trigger.window);
		}
		if (now_ms >= timer.end_ms)
		{
			PushAlert(engine, Expand(trigger.end_display, values), Expand(trigger.end_speak, values), trigger.end_sound, trigger.priority, now_ms, trigger.window);

			// repeating timers go round again
			if (timer.loops_done < trigger.timer_loops)
			{
				uint64_t length = timer.end_ms - timer.start_ms;
				timer.loops_done++;
				timer.start_ms = now_ms;
				timer.end_ms = now_ms + length;
				timer.warned = false;
				// eqlp: each loop fires the trigger's own text again, as EQLogParser's repeating timers do
				PushAlert(engine, Expand(trigger.display, values), Expand(trigger.speak, values), trigger.sound, trigger.priority, now_ms, trigger.window);
				i++;
				continue;
			}
			engine->timers.erase(engine->timers.begin() + i);
			continue;
		}
		i++;
	}
}

std::vector<std::string> Trig_ConditionNames (const std::string &condition)
{
	std::vector<condition_part_t> parts = SplitCondition(condition);
	std::vector<std::string> names(parts.size());
	std::transform(parts.begin(), parts.end(), names.begin(), [] (const condition_part_t &part)
		{ return part.name; });
	return names;
}

void Trig_StopAll (trigger_engine_t *engine)
{
	engine->timers.clear();
}

bool Trig_TestLog (const trigger_t &trigger, const char *player, const char *path, size_t keep,
	std::vector<trigger_hit_t> *hits, int *matches, std::string *error, const std::atomic<bool> *stop)
{
	hits->clear();
	*matches = 0;
	trigger_match_t match = Compile(trigger.pattern, trigger.regex, player, error);
	if (!match.code)
		return false;
	trigger_match_t previous = {};
	if (!trigger.previous_pattern.empty())
	{
		previous = Compile(trigger.previous_pattern, trigger.previous_regex, player, error);
		if (!previous.code)
		{
			FreeMatch(match);
			return false;
		}
	}
	FILE *file = fopen(path, "rb");
	if (!file)
	{
		*error = std::string("can't open ") + path;
		FreeMatch(match);
		FreeMatch(previous);
		return false;
	}

	pcre2_match_data *md = pcre2_match_data_create(64, nullptr);
	std::string whole, lower, before, before_lower;
	std::deque<trigger_hit_t> newest;  // the last `keep` hits
	long long read = 0;
	while (Log_ReadLine(file, &whole))
	{
		if (stop && (++read & 4095) == 0 && stop->load())
			break;
		const char *buf = whole.c_str();
		int len = (int)whole.size();
		const char *body = Body(buf, &len);
		lower.assign(body, len);
		std::transform(lower.begin(), lower.end(), lower.begin(), [] (unsigned char ch)
			{ return (char)tolower(ch); });
		bool hit = Match(match, body, len, lower.c_str(), md);
		values_t values;
		if (hit)
			values = Values(match, body, len, md, player);
		if (hit && previous.code)
		{
			hit = !before.empty() && Match(previous, before.c_str(), (int)before.size(), before_lower.c_str(), md);
			if (hit)
			{
				values_t earlier = Values(previous, before.c_str(), (int)before.size(), md, player);
				values.insert(values.end(), earlier.begin(), earlier.end());
			}
		}
		before.assign(body, len);
		before_lower = lower;
		if (!hit)
			continue;
		(*matches)++;
		values.push_back({ "counter", "1" });
		int full = (int)strcspn(buf, "\r\n");
		newest.push_back({ std::string(buf, full), Expand(trigger.display, values), Expand(trigger.speak, values) });
		if (newest.size() > keep)
			newest.pop_front();
	}
	hits->assign(newest.begin(), newest.end());
	fclose(file);
	pcre2_match_data_free(md);
	FreeMatch(match);
	FreeMatch(previous);
	return true;
}

trigger_test_t Trig_Test (const trigger_t &trigger, const char *player, const char *line, const char *previous_line)
{
	trigger_test_t result = {};
	trigger_match_t match = Compile(trigger.pattern, trigger.regex, player, &result.error);
	if (!match.code)
		return result;
	trigger_match_t previous = {};
	if (!trigger.previous_pattern.empty())
	{
		previous = Compile(trigger.previous_pattern, trigger.previous_regex, player, &result.error);
		if (!previous.code)
		{
			result.error = "line before: " + result.error;
			FreeMatch(match);
			return result;
		}
	}

	int len = (int)strlen(line);
	const char *body = Body(line, &len);
	std::string lower = Str_Lower(std::string(body, len));
	pcre2_match_data *md = pcre2_match_data_create(64, nullptr);
	result.matched = Match(match, body, len, lower.c_str(), md);
	values_t values;
	if (result.matched)
		values = Values(match, body, len, md, player);
	if (result.matched && previous.code)
	{
		int before_len = (int)strlen(previous_line);
		const char *before = Body(previous_line, &before_len);
		std::string before_lower = Str_Lower(std::string(before, before_len));
		result.matched = before_len > 0 && Match(previous, before, before_len, before_lower.c_str(), md);
		if (result.matched)
		{
			values_t earlier = Values(previous, before, before_len, md, player);
			values.insert(values.end(), earlier.begin(), earlier.end());
		}
	}
	if (result.matched)
	{
		values.push_back({ "counter", "1" });
		result.display = Expand(trigger.display, values);
		result.speak = Expand(trigger.speak, values);
		const std::string *ts = Find(values, "ts");
		if (trigger.timer_seconds > 0 || (ts && TimeToSeconds(*ts) > 0))
			result.timer_name = Expand(trigger.timer_name.empty() ? trigger.name : trigger.timer_name, values);
	}
	pcre2_match_data_free(md);
	FreeMatch(match);
	FreeMatch(previous);
	return result;
}

std::string Trig_PatternFromLine (const std::string &body, const std::string &player)
{
	std::string pattern;
	int numbers = 0;
	for (size_t at = 0; at < body.size();)
	{
		bool name_here = !player.empty() && !body.compare(at, player.size(), player) && (at == 0 || !isalnum((unsigned char)body[at - 1])) && (at + player.size() == body.size() || !isalnum((unsigned char)body[at + player.size()]));
		if (name_here)
		{
			pattern += "{C}";
			at += player.size();
		}
		else if (isdigit((unsigned char)body[at]))
		{
			numbers++;
			pattern += numbers == 1 ? "{N}" : "{N" + std::to_string(numbers) + "}";
			while (at < body.size() && isdigit((unsigned char)body[at]))
				at++;
		}
		else if (body[at] == '{' || body[at] == '}')
			at++;
		else
			pattern += body[at++];
	}
	return pattern;
}
