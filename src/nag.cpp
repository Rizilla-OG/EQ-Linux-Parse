// nag.cpp -- EQ Nag triggers -> ours.
//
// A NAG trigger has several phrases (lines to look for) and several actions (text, speech, sound,
// timers, variables, counters), and each action names the phrases it runs for. Ours has one pattern,
// one timer and one variable, so a NAG trigger can become a few of ours: one per phrase, one more for
// each extra timer or variable. What can't come along is said in the trigger's comments.
//
// The rules follow NAG's own source (src/electron/threads/log-watcher.js and renderer.js):
//   - an action without phrases ticked never runs
//   - a counter shows nothing by itself; its duration is how long it lives without another hit
//   - end texts only show with "notify when ended" or "remain after ended", and not on a repeating timer
//   - a folder's conditions count for every trigger inside
//   - "Sequential" phrases must come in order (other lines may come between): a variable keeps the step

#include "nag.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <map>
#include <set>
#include "files.h"

namespace
{
// NAG's numbers for things
enum nag_action_t
{
	NAG_TEXT = 0,
	NAG_SOUND = 1,
	NAG_SPEAK = 2,
	NAG_TIMER = 3,
	NAG_COUNTDOWN = 4,
	NAG_SET = 5,
	NAG_DOT_TIMER = 6,
	NAG_CLEAR = 7,
	NAG_COUNTER = 8,
	NAG_CLIPBOARD = 9,
	NAG_BUFF_TIMER = 10,
};

enum nag_condition_t
{
	NAG_IF_VARIABLE = 1,
	NAG_IF_COUNTER = 3,
};

enum nag_operator_t
{
	NAG_IS_EMPTY = 0,
	NAG_EQUALS = 1,
	NAG_NOT_EQUAL = 2,
	NAG_LESS = 4,
	NAG_GREATER = 8,
	NAG_CONTAINS = 16,
};

const float UNLIMITED = 1000;  // loops, for a timer that repeats until a line stops it
const char TIME_MARK = '\x01';  // stands for {TS} until it's known if the trigger has a timer

// one phrase, turned into our kind of pattern
struct phrase_t
{
	std::string pattern;  // {TS} is TIME_MARK
	bool regex = false;
	std::vector<std::string> groups = { "" };  // captures by number, "" = no name; [0] is the whole line
	std::vector<std::pair<std::string, std::string>> stored;  // variable, capture: the line must have the stored value there
};

struct variable_step_t
{
	int action = VAR_NONE;
	std::string name, value;
	float seconds = 0;
};

// one timer action: only the timer fields are used
typedef trigger_t timer_part_t;

struct nag_reader_t
{
	trigger_import_t *result = nullptr;
	std::map<std::string, std::string> sounds;  // file id -> name
	std::map<std::string, std::vector<std::string>> folder_path;
	std::map<std::string, std::vector<const json_t *>> folder_conditions;  // its own and its parents'
	std::set<std::string> variables_set;  // lowercase: what some trigger in the file sets or counts
	std::set<std::string> notes;  // for the trigger being read: what stayed behind
};

// numbers and yes/no can be text in NAG's files
double Number (const json_t &value, double otherwise = 0)
{
	double number = otherwise;
	if (value.type == JSON_NUMBER)
		number = value.number;
	else if (value.type == JSON_STRING && !value.text.empty())
	{
		char *end;
		double read = strtod(value.text.c_str(), &end);
		if (end != value.text.c_str())
			number = read;
	}
	return std::isfinite(number) ? std::min(std::max(number, -1e9), 1e9) : otherwise;
}

bool Flag (const json_t &value, bool otherwise = false)
{
	if (value.type == JSON_STRING)
		return Str_Lower(value.text) == "true" || value.text == "1";
	return value.type == JSON_NULL ? otherwise : value.Bool();
}

float Seconds (const json_t &value)
{
	return (float)std::min(std::max(Number(value), 0.0), 86400.0);
}

std::string Trimmed (const std::string &text)
{
	size_t first = text.find_first_not_of(" \t\r\n"), last = text.find_last_not_of(" \t\r\n");
	return first == std::string::npos ? "" : text.substr(first, last - first + 1);
}

// a name PCRE2 takes for a capture: letters, digits and _, not a digit first, 32 at most
std::string GroupName (const std::string &name)
{
	std::string out;
	for (char ch : name)
		out += isalnum((unsigned char)ch) ? ch : '_';
	if (out.empty() || isdigit((unsigned char)out[0]))
		out = "_" + out;
	return out.substr(0, 32);
}

// a variable's name without the signs an "only if" is split at
std::string VariableName (const std::string &name)
{
	std::string out;
	for (char ch : Trimmed(name))
	{
		if (!strchr("<>=!{}|", ch))
			out += ch;
	}
	for (const char *word : { " and ", " contains " })
	{
		for (size_t at = Str_Lower(out).find(word); at != std::string::npos; at = Str_Lower(out).find(word))
			out.replace(at, strlen(word), ", ");
	}
	return out;
}

// the name of the capture a text means by `name`, "" when the phrase has none like it
std::string FindGroup (const phrase_t &phrase, const std::string &name)
{
	std::string want = Str_Lower(GroupName(name));
	auto found = std::find_if(phrase.groups.begin() + 1, phrase.groups.end(), [&] (const std::string &group)
		{ return Str_Lower(group) == want; });
	return found == phrase.groups.end() ? "" : *found;
}

// "#{2}" / "{2}": the capture with that number, as our texts write it
std::string GroupByNumber (const phrase_t &phrase, size_t number)
{
	if (number == 0)
		return "{L}";  // the whole match: near enough the line
	if (number >= phrase.groups.size())
		return "";
	const std::string &name = phrase.groups[number];
	return name == "ts" ? std::string(1, TIME_MARK) : "{" + (name.empty() ? std::to_string(number) : name) + "}";
}

bool IsNumber (const std::string &text)
{
	return !text.empty() && text.size() <= 3 && std::all_of(text.begin(), text.end(), [] (unsigned char ch)
													{ return isdigit(ch); });
}

// NAG's {N[5,10)} -> our {5<=N<10}; {N>=5} is the same in both. "" when it isn't a number code
std::string NumberCode (const std::string &inside, std::string *group, std::set<std::string> *notes)
{
	size_t at = 1;
	while (at < inside.size() && isdigit((unsigned char)inside[at]))
		at++;
	std::string name = inside.substr(0, at);
	std::string rest = inside.substr(at);
	if (toupper((unsigned char)inside[0]) != 'N' || name.size() > 2)
		return "";
	*group = name;
	if (rest.empty())
		return "{" + name + "}";
	if (rest[0] == '[' || rest[0] == '(')
	{
		size_t comma = rest.find(',');
		char close = rest.back();
		if (comma == std::string::npos || (close != ']' && close != ')'))
			return "";
		std::string low = Trimmed(rest.substr(1, comma - 1)), high = Trimmed(rest.substr(comma + 1, rest.size() - comma - 2));
		bool has_low = !low.empty() && isdigit((unsigned char)low[0]), has_high = !high.empty() && isdigit((unsigned char)high[0]);
		return "{" + (has_low ? low + (rest[0] == '[' ? "<=" : "<") : "") + name + (has_high ? (close == ']' ? "<=" : "<") + high : "") + "}";
	}
	if (rest[0] == '!')
	{
		notes->insert("a \"not this number\" test in its pattern");
		return "{" + name + "}";
	}
	return strchr("<>=", rest[0]) ? "{" + name + rest + "}" : "";
}

// the "(" at `at` in a regex: is it a capture, and under what name. *name_end: just past "(?<name>"
bool IsCapture (const std::string &text, size_t at, std::string *name, size_t *name_end)
{
	name->clear();
	*name_end = at + 1;
	if (text.compare(at, 2, "(?") != 0)
		return true;
	if (text.compare(at, 3, "(?<") != 0 || at + 3 >= text.size() || text[at + 3] == '=' || text[at + 3] == '!')
		return false;
	size_t close = text.find('>', at);
	if (close == std::string::npos)
		return false;
	*name = GroupName(text.substr(at + 3, close - at - 3));
	*name_end = close + 1;
	return true;
}

// Is there enough plain text at `at` to tell where the value before it ends? "Your ${spell} spell is" has,
// "${who} (.+)" hasn't: the value would stop at its first space
bool EndsClearly (const std::string &text, size_t at, bool regex)
{
	size_t signs = 0;
	bool letter = false;
	for (; at < text.size() && signs < 3; at++, signs++)
	{
		if (regex && text[at] == '$' && at + 1 == text.size())
			return true;
		if (regex && text[at] == '\\' && at + 1 < text.size() && ispunct((unsigned char)text[at + 1]))
			at++;
		else if (strchr(regex ? "\\^$.|?*+()[]{}" : "${", text[at]))
			return false;
		letter |= isalpha((unsigned char)text[at]) != 0;
	}
	return (signs == 3 && letter) || (regex && signs > 0 && text.compare(at, std::string::npos, "$") == 0);
}

void AddEscaped (std::string *out, char ch)
{
	if (strchr("\\^$.|?*+()[]{}", ch))
		*out += '\\';
	*out += ch;
}

// A NAG phrase as our pattern. start: for a line that ends a timer or steps a sequence, the phrase
// before it, whose captures it can use.
phrase_t ReadPhrase (const json_t &from, const phrase_t *start, std::set<std::string> *notes)
{
	const std::string &text = from.Get("phrase").Str();
	phrase_t phrase;
	phrase.regex = Flag(from.Get("useRegEx"));
	bool as_written = phrase.regex;  // else its signs are plain text

	// a stored value in plain text needs a regex here: ours can't look a variable up inside a pattern
	for (size_t at = text.find("${"); !as_written && at != std::string::npos; at = text.find("${", at + 2))
	{
		std::string name = text.substr(at + 2, text.find('}', at) - at - 2);
		if (Str_Lower(name) != "character" && Str_Lower(name) != "c" && !(start && !FindGroup(*start, name).empty()))
			phrase.regex = true;
	}

	size_t at = 0;
	while (at < text.size())
	{
		char ch = text[at];
		size_t open = (ch == '$' || ch == '#' || ch == '?') && at + 1 < text.size() && text[at + 1] == '{' ? at + 1 : at;
		size_t close = text[open] == '{' ? text.find('}', open) : std::string::npos;
		std::string inside = close == std::string::npos ? "" : text.substr(open + 1, close - open - 1);
		std::string lower = Str_Lower(inside), group;
		bool code = !inside.empty();

		if (code && (lower == "c" || lower == "character") && ch != '#' && ch != '?' && (lower == "c" || ch == '$'))
			phrase.pattern += "{C}";
		else if (code && start && IsNumber(inside) && atoi(inside.c_str()) > 0 && !GroupByNumber(*start, atoi(inside.c_str())).empty() &&
				 (ch != '{' || at == 0 || !as_written || isspace((unsigned char)text[at - 1]) || text[at - 1] == '^'))
		{
			// {2} after a letter or a bracket is a count, not a capture
			std::string wanted = GroupByNumber(*start, atoi(inside.c_str()));
			phrase.pattern += wanted[0] == TIME_MARK ? "{ts}" : wanted;
		}
		else if (code && (ch == '$' || (ch == '?' && isalpha((unsigned char)inside[0]))))
		{
			if (start && !FindGroup(*start, inside).empty())
				phrase.pattern += "{" + FindGroup(*start, inside) + "}";
			else if (!FindGroup(phrase, inside).empty())
				phrase.pattern += "\\k<" + FindGroup(phrase, inside) + ">";
			else
			{
				// NAG puts the stored value in the pattern. Ours catches what's there and asks if it's the
				// stored one, when the text around it shows where it starts and ends. The rest of the line
				// when nothing comes after it: ".+?" would stop at one letter
				phrase.groups.push_back(GroupName(inside));
				if (!start && !phrase.pattern.empty() && EndsClearly(text, close + 1, as_written))
					phrase.stored.push_back({ VariableName(inside), phrase.groups.back() });
				else
					notes->insert("the check that a line has the stored " + inside + ": any text passes");
				phrase.pattern += "(?<" + phrase.groups.back() + (close + 1 == text.size() ? ">.+)" : ">.+?)");
			}
		}
		else if (code && as_written && ch == '{' && lower == "ts")
		{
			phrase.pattern += TIME_MARK;
			phrase.groups.push_back("ts");
		}
		else if (code && as_written && ch == '{' && lower[0] == 's' && (inside.size() == 1 || IsNumber(inside.substr(1))))
		{
			phrase.groups.push_back(inside);
			phrase.pattern += inside.size() <= 2 ? "{" + inside + "}" : "(?<" + inside + ">.+)";
		}
		else if (code && as_written && ch == '{' && !NumberCode(inside, &group, notes).empty())
		{
			phrase.pattern += NumberCode(inside, &group, notes);
			phrase.groups.push_back(group);
		}
		else if (code && as_written && ch == '{' && (lower == "l" || lower == "ln" || (lower[0] == 'l' && IsNumber(lower.substr(1)))))
		{
			phrase.pattern += ".+?";
			notes->insert("its list");
		}
		else
		{
			// not a code: one sign at a time
			if (!as_written)
			{
				if (phrase.regex)
					AddEscaped(&phrase.pattern, ch);
				else
					phrase.pattern += ch;
				at++;
			}
			else if (ch == '\\' && at + 1 < text.size())
			{
				phrase.pattern += text.substr(at, 2);
				at += 2;
			}
			else if (ch == '[')
			{
				// a set of letters, whole: a "(" or "{" in it means nothing. JavaScript's [^] is "any"
				size_t end = at + 1;
				while (end < text.size() && text[end] != ']')
					end += text[end] == '\\' ? 2 : 1;
				std::string set = text.substr(at, end + 1 - at);
				phrase.pattern += set == "[^]" ? "[\\s\\S]" : set;
				at = std::min(end + 1, text.size());
			}
			else if (ch == '(')
			{
				size_t name_end;
				bool named = false;
				if (IsCapture(text, at, &group, &name_end))
				{
					phrase.groups.push_back(group);
					named = !group.empty();
				}
				phrase.pattern += named ? "(?<" + group + ">" : "(";
				at = named ? name_end : at + 1;
			}
			else
			{
				phrase.pattern += ch;
				at++;
			}
			continue;
		}
		at = close + 1;
	}

	// NAG tells upper and lower case apart when it's told to; "[A-Z]" only means something then
	if (phrase.regex && from.Get("ignoreCase").type != JSON_NULL && !Flag(from.Get("ignoreCase")))
		phrase.pattern = "(?-i)" + phrase.pattern;
	return phrase;
}

// a NAG text as ours: ${name} and #{1} -> {name} and {1}, a stored value or +{counter} -> {var:name}
std::string ReadText (const std::string &text, const phrase_t &phrase, float seconds = 0)
{
	std::string out;
	size_t at = 0;
	while (at < text.size())
	{
		char ch = text[at];
		size_t open = strchr("$#+", ch) && at + 1 < text.size() && text[at + 1] == '{' ? at + 1 : at;
		size_t close = text[open] == '{' ? text.find('}', open) : std::string::npos;
		if (close == std::string::npos)
		{
			out += ch;
			at++;
			continue;
		}
		std::string inside = text.substr(open + 1, close - open - 1);
		// {S1.upper}: how NAG writes a value in capitals and the like
		for (const char *change : { ".upper", ".lower", ".capitalize", ".number" })
		{
			size_t dot = Str_Lower(inside).find(change);
			if (dot != std::string::npos)
				inside.resize(dot);
		}
		std::string lower = Str_Lower(inside);
		bool has_time = !FindGroup(phrase, "ts").empty();
		if (ch == '+')
			out += "{var:" + VariableName(inside) + "}";
		else if (IsNumber(inside) && !GroupByNumber(phrase, atoi(inside.c_str())).empty())
			out += GroupByNumber(phrase, atoi(inside.c_str()));
		else if (lower == "ts" || lower == "timerduration")
			out += has_time ? std::string(1, TIME_MARK) : seconds > 0 ? std::to_string((int)seconds) + "s"
																	  : "";
		else if (lower == "character" || lower == "c")
			out += "{C}";
		else if (lower == "logtime")
			out += "";
		else if (ch == '$')
			out += FindGroup(phrase, inside).empty() ? "{var:" + VariableName(inside) + "}" : "{" + FindGroup(phrase, inside) + "}";
		else
			out += text.substr(at, open - at) + "{" + inside + "}";
		at = close + 1;
	}
	return out;
}

// "Knowledge | Tranquility" -> "Knowledge|Tranquility"
std::string Choices (const std::string &text)
{
	std::string out;
	size_t from = 0;
	while (from <= text.size())
	{
		size_t bar = std::min(text.find('|', from), text.size());
		std::string one = Trimmed(text.substr(from, bar - from));
		if (!one.empty())
			out += (out.empty() ? "" : "|") + one;
		from = bar + 1;
	}
	return out;
}

// one NAG condition as an "only if"; "" when it has none like it (or NAG passes over it itself)
std::string ReadCondition (const json_t &from, std::set<std::string> *notes)
{
	std::string name = VariableName(from.Get("variableName").Str());
	int kind = (int)Number(from.Get("conditionType")), sign = (int)Number(from.Get("operatorType"));
	const json_t &wanted = from.Get("variableValue");
	std::string value = wanted.type == JSON_NUMBER ? std::to_string((int)Number(wanted)) : Choices(wanted.Str());
	if (name.empty() || (kind != NAG_IF_VARIABLE && kind != NAG_IF_COUNTER))
		return "";

	if (kind == NAG_IF_COUNTER)
	{
		// a counter that never counted is 0 in NAG and nothing here: "< 1" is true for both
		int count = atoi(value.c_str());
		if (sign == NAG_EQUALS)
			return count == 0 ? name + " < 1" : name + " == " + std::to_string(count);
		if (sign == NAG_NOT_EQUAL)
			return count == 0 ? name + " > 0" : name + " != " + std::to_string(count);
		if (sign == NAG_LESS || sign == NAG_GREATER)
			return name + (sign == NAG_LESS ? " < " : " > ") + std::to_string(count);
	}
	else if (sign == NAG_IS_EMPTY)
		return name + " == ";
	else if (sign == NAG_NOT_EQUAL)
		return name + " != " + value;  // != nothing: it has a value
	else if (sign == NAG_EQUALS && !value.empty())
		return name + " == " + value;
	else if (sign == NAG_CONTAINS && !value.empty())
		return name + " contains " + value;
	notes->insert("a condition on " + name);
	return "";
}

// does the action run for this phrase
bool RunsFor (const json_t &action, const std::string &phrase_id)
{
	const json_t &phrases = action.Get("phrases");
	if (phrases.type == JSON_ARRAY)
		return std::any_of(phrases.items.begin(), phrases.items.end(), [&] (const json_t &id)
			{ return id.Str() == phrase_id; });
	const std::string &only = action.Get("phraseId").Str();
	return only.empty() || only == phrase_id;  // old files: one phrase, or no choice at all
}

std::string SoundName (nag_reader_t *nag, const std::string &id)
{
	if (id.empty())
		return "";
	auto found = nag->sounds.find(id);
	std::string name = found == nag->sounds.end() ? id : found->second;
	size_t slash = name.find_last_of("/\\");
	return slash == std::string::npos ? name : name.substr(slash + 1);
}

// the lines that end a timer or reset a counter
void ReadEnders (const json_t &from, const phrase_t &phrase, std::vector<end_early_t> *enders, std::set<std::string> *notes)
{
	for (const json_t &ender : from.items)
	{
		if (Trimmed(ender.Get("phrase").Str()).empty())
			continue;
		phrase_t read = ReadPhrase(ender, &phrase, notes);
		std::replace(read.pattern.begin(), read.pattern.end(), TIME_MARK, ' ');
		enders->push_back({ read.pattern, read.regex });
	}
}

// a timer action. false when NAG itself would show no bar for it
bool ReadTimer (nag_reader_t *nag, const json_t &action, const std::string &trigger_name, const phrase_t &phrase, timer_part_t *timer)
{
	int kind = (int)Number(action.Get("actionType"));
	float seconds = Seconds(action.Get("duration"));
	bool has_time = !FindGroup(phrase, "ts").empty();
	if (!action.Get("storageDuration").Str().empty())
		nag->notes.insert("a timer length kept in a variable (it uses the fixed one)");
	if (seconds <= 0 && !has_time)
		return false;
	auto text = [&] (const char *key)
	{ return ReadText(action.Get(key).Str(), phrase, seconds); };

	timer->timer_seconds = seconds;
	timer->timer_name = text("displayText");
	if (kind == NAG_DOT_TIMER || kind == NAG_BUFF_TIMER)
	{
		// one bar per target: the target is in the bar's name
		std::string spell = kind == NAG_BUFF_TIMER && !timer->timer_name.empty() ? timer->timer_name : trigger_name;
		std::string target = FindGroup(phrase, "target");
		timer->timer_name = target.empty() ? spell : spell + " - {" + target + "}";
		if (kind == NAG_BUFF_TIMER && Number(action.Get("castTime")) > 0)
			nag->notes.insert("the check that you cast the buff yourself");
		if (!action.Get("excludeTargets").items.empty())
			nag->notes.insert("the targets it leaves out");
	}
	else if (timer->timer_name.empty())
		timer->timer_name = trigger_name;

	// NAG: 0 a new bar, 1 same text starts over, 2 any of its bars starts over, 3 nothing while one runs
	static const int again[] = { TIMER_START_NEW, TIMER_RESTART, TIMER_RESTART_ALL, TIMER_IGNORE_ANY };
	int restart = (int)Number(action.Get("restartBehavior"));
	timer->timer_again = restart >= 0 && restart <= 3 ? again[restart] : TIMER_START_NEW;

	ReadEnders(action.Get("endEarlyPhrases"), phrase, &timer->end_early, &nag->notes);
	bool repeats = kind == NAG_COUNTDOWN && Flag(action.Get("repeatTimer"));
	if (repeats)
	{
		float times = (float)Number(action.Get("repeatCount"));
		// without a number it repeats until a line stops it; with no such line, five times (as for GINA)
		if (times <= 0 && timer->end_early.empty())
			nag->notes.insert("repeating without end (it stops after five)");
		timer->timer_loops = (int)std::min(times > 0 ? times : timer->end_early.empty() ? 5.0f
																						: UNLIMITED,
			UNLIMITED);
	}

	// older files don't have the switches: then the texts count by themselves
	float warning = Seconds(action.Get("endingDuration"));
	if (warning > 0 && Flag(action.Get("ifEndingSoon"), true))
	{
		if (Flag(action.Get("endingSoonDisplayText")))
			timer->warning_display = text("endingSoonText");
		if (Flag(action.Get("endingSoonSpeak")))
			timer->warning_speak = text("endingSoonSpeakPhrase");
		if (Flag(action.Get("endingPlayAudio")))
			nag->notes.insert("a sound when the timer is nearly done");
		if (!timer->warning_display.empty() || !timer->warning_speak.empty())
			timer->warning_seconds = warning;
	}
	bool switches = action.Get("notifyWhenEnded").type != JSON_NULL || action.Get("remainAfterEnded").type != JSON_NULL;
	bool tells_end = !switches || Flag(action.Get("notifyWhenEnded")) || Flag(action.Get("remainAfterEnded"));
	if (tells_end && !repeats)
	{
		if (Flag(action.Get("endedDisplayText")))
			timer->end_display = text("endedText");
		if (Flag(action.Get("endedSpeak")))
			timer->end_speak = text("endedSpeakPhrase");
		if (Flag(action.Get("endedPlayAudio")))
			timer->end_sound = SoundName(nag, action.Get("endedPlayAudioFileId").Str());
		if (!timer->end_sound.empty())
			nag->result->missing_sounds++;
		// a DoT bar that a line ends goes quietly
		bool says = !timer->end_display.empty() || !timer->end_speak.empty() || !timer->end_sound.empty();
		if (says && !timer->end_early.empty() && (kind == NAG_DOT_TIMER || Flag(action.Get("remainUnlessEndedEarly"))))
			timer->end_early_display = timer->end_early_speak = "{null}";
	}
	if (!action.Get("endedSubActions").items.empty() || !action.Get("endingSoonSubActions").items.empty())
		nag->notes.insert("other actions its timer starts");
	return true;
}

const char *LeftOutAction (int kind)
{
	static const std::map<int, const char *> names = {
		{ NAG_CLIPBOARD, "text for the clipboard" },
		{ 11, "opening a NAG window" },
		{ 12, "the screen glow" },
		{ 13, "\"clear all\"" },
		{ 14, "the stopwatch" },
		{ 15, "its list" },
		{ 16, "opening a NAG window" },
	};
	auto found = names.find(kind);
	return found == names.end() ? "an action this version doesn't know" : found->second;
}

void AddLine (std::string *text, const std::string &more, const char *between)
{
	if (!more.empty())
		*text += (text->empty() ? "" : between) + more;
}

// {TS} starts a bar by itself here, so a trigger without a timer gets a plain capture instead
void PlaceTime (trigger_t *trigger, bool has_timer)
{
	static const std::string any_time = "(?<timerduration>(?:\\d+[dhms]?:?){1,4})";
	for (std::string *text : { &trigger->pattern, &trigger->display, &trigger->speak, &trigger->var_value, &trigger->timer_name,
			 &trigger->warning_display, &trigger->warning_speak, &trigger->end_display, &trigger->end_speak })
	{
		std::string in_text = has_timer ? "{TS}" : text == &trigger->pattern ? any_time
																			 : "{timerduration}";
		for (size_t at = text->find(TIME_MARK); at != std::string::npos; at = text->find(TIME_MARK, at))
			text->replace(at, 1, in_text);
	}
}

// everything one phrase of a NAG trigger does
struct phrase_work_t
{
	std::string display, speak, sound;
	bool urgent = false;
	std::vector<timer_part_t> timers;
	std::vector<variable_step_t> variables;
};

phrase_work_t ReadActions (nag_reader_t *nag, const json_t &from, const std::string &phrase_id, const phrase_t &phrase)
{
	phrase_work_t work;
	for (const json_t &action : from.Get("actions").items)
	{
		int kind = (int)Number(action.Get("actionType"), -1);
		if (kind < 0 || Flag(action.Get("onlyExecuteInDev")) || !RunsFor(action, phrase_id))
			continue;
		const std::string &text = action.Get("displayText").Str();
		std::string variable = VariableName(action.Get("variableName").Str());
		variable_step_t step;
		switch (kind)
		{
		case NAG_TEXT:
			AddLine(&work.display, ReadText(text, phrase, Seconds(action.Get("duration"))), "\n");
			break;
		case NAG_SPEAK:
			AddLine(&work.speak, ReadText(text, phrase, Seconds(action.Get("duration"))), ", ");
			work.urgent |= Flag(action.Get("interruptSpeech"));
			break;
		case NAG_SOUND:
			if (!work.sound.empty())
				nag->notes.insert("a second sound");
			else
				work.sound = SoundName(nag, action.Get("audioFileId").Str());
			break;
		case NAG_TIMER:
		case NAG_COUNTDOWN:
		case NAG_DOT_TIMER:
		case NAG_BUFF_TIMER:
		{
			timer_part_t timer;
			if (ReadTimer(nag, action, from.Get("name").Str(), phrase, &timer))
				work.timers.push_back(timer);
			break;
		}
		case NAG_SET:
			if (variable.empty() || action.Get("variableStorageType").Str() == "persistentDictionary")
			{
				nag->notes.insert("a stored value kept per name");
				break;
			}
			// the first capture, unless the action says what to keep
			step = { VAR_SET, variable, ReadText(action.Get("storeValueText").Str(), phrase), 0 };
			if (Trimmed(step.value).empty())
				step.value = GroupByNumber(phrase, phrase.groups.size() > 1 ? 1 : 0);
			work.variables.push_back(step);
			break;
		case NAG_CLEAR:
			if (!variable.empty())
				work.variables.push_back({ VAR_CLEAR, variable, "", 0 });
			break;
		case NAG_COUNTER:
			if (!VariableName(text).empty())
				work.variables.push_back({ VAR_ADD, VariableName(text), "", Seconds(action.Get("duration")) });
			break;
		default:
			nag->notes.insert(LeftOutAction(kind));
			break;
		}
	}
	return work;
}

void GiveVariable (trigger_t *trigger, const variable_step_t &step)
{
	trigger->var_action = step.action;
	trigger->var_name = step.name;
	trigger->var_value = step.value;
	trigger->var_seconds = step.seconds;
}

void GiveTimer (trigger_t *trigger, const timer_part_t &timer)
{
	trigger->timer_seconds = timer.timer_seconds;
	trigger->timer_name = timer.timer_name;
	trigger->timer_again = timer.timer_again;
	trigger->timer_loops = timer.timer_loops;
	trigger->warning_seconds = timer.warning_seconds;
	trigger->warning_display = timer.warning_display;
	trigger->warning_speak = timer.warning_speak;
	trigger->end_display = timer.end_display;
	trigger->end_speak = timer.end_speak;
	trigger->end_sound = timer.end_sound;
	trigger->end_early = timer.end_early;
	trigger->end_early_display = timer.end_early_display;
	trigger->end_early_speak = timer.end_early_speak;
}

// one phrase's work as our triggers. The ones that change a variable the "only if" asks about go last:
// triggers run in order, and the others on the same line must still see the old value
void AddTriggers (const trigger_t &base, const phrase_work_t &work, const std::set<std::string> &asked, std::set<std::string> *notes,
	std::vector<trigger_t> *out)
{
	trigger_t main = base;
	main.display = work.display;
	main.speak = work.speak;
	main.sound = work.sound;
	main.priority = work.urgent ? 1 : 3;
	bool says = !main.display.empty() || !main.speak.empty() || !main.sound.empty();

	std::vector<variable_step_t> before;
	const variable_step_t *last = nullptr;
	for (const variable_step_t &step : work.variables)
	{
		if (!asked.count(Str_Lower(step.name)))
			before.push_back(step);
		else if (last)
			notes->insert("a change to " + step.name);
		else
			last = &step;
	}
	if (!last && !before.empty())
	{
		GiveVariable(&main, before.back());
		before.pop_back();
	}
	else if (last)
		GiveVariable(&main, *last);
	for (const variable_step_t &step : before)
	{
		trigger_t extra = base;
		extra.name += (step.action == VAR_SET ? " (sets " : step.action == VAR_ADD ? " (counts "
																				   : " (clears ") +
					  step.name + ")";
		GiveVariable(&extra, step);
		PlaceTime(&extra, false);
		out->push_back(extra);
	}

	// a repeating bar says its trigger's text again each time round, NAG's doesn't: that one is on its own
	size_t own_timer = work.timers.size();
	for (size_t i = 0; i < work.timers.size() && own_timer == work.timers.size(); i++)
	{
		if (!says || !work.timers[i].timer_loops)
			own_timer = i;
	}
	int number = 1;
	for (size_t i = 0; i < work.timers.size(); i++)
	{
		if (i == own_timer)
			continue;
		trigger_t extra = base;
		extra.name += number == 1 ? " (timer)" : " (timer " + std::to_string(number) + ")";
		number++;
		GiveTimer(&extra, work.timers[i]);
		PlaceTime(&extra, true);
		out->push_back(extra);
	}
	bool has_timer = own_timer < work.timers.size();
	if (has_timer)
		GiveTimer(&main, work.timers[own_timer]);
	if (says || has_timer || main.var_action != VAR_NONE)
	{
		PlaceTime(&main, has_timer);
		out->push_back(main);
	}
}

// the counters' reset lines: a trigger of its own each
void AddResets (nag_reader_t *nag, const json_t &from, const trigger_t &base, std::vector<trigger_t> *out)
{
	for (const json_t &action : from.Get("actions").items)
	{
		std::string counter = VariableName(action.Get("displayText").Str());
		if ((int)Number(action.Get("actionType"), -1) != NAG_COUNTER || counter.empty())
			continue;
		std::vector<end_early_t> resets;
		ReadEnders(action.Get("resetCounterPhrases"), phrase_t(), &resets, &nag->notes);
		for (const end_early_t &reset : resets)
		{
			trigger_t clears = base;
			clears.name += " (resets " + counter + ")";
			clears.pattern = reset.pattern;
			clears.regex = reset.regex;
			clears.condition.clear();
			clears.lockout = 0;
			GiveVariable(&clears, { VAR_CLEAR, counter, "", 0 });
			out->push_back(clears);
		}
	}
}

// a NAG trigger -> ours; empty when nothing in it has a match here
std::vector<trigger_t> ReadTrigger (nag_reader_t *nag, const json_t &from)
{
	std::vector<trigger_t> out;
	nag->notes.clear();
	trigger_t base;
	base.enabled = false;
	base.name = from.Get("name").Str();
	auto path = nag->folder_path.find(from.Get("folderId").Str());
	if (path == nag->folder_path.end())
		base.group = "EQ Nag";
	else
	{
		for (const std::string &folder : path->second)
			AddLine(&base.group, folder, " / ");
	}
	if (Flag(from.Get("useCooldown")))
		base.lockout = Seconds(from.Get("cooldownDuration"));

	// its own conditions and its folders'
	std::vector<const json_t *> conditions;
	auto folder = nag->folder_conditions.find(from.Get("folderId").Str());
	if (folder != nag->folder_conditions.end())
		conditions = folder->second;
	std::transform(from.Get("conditions").items.begin(), from.Get("conditions").items.end(), std::back_inserter(conditions),
		[] (const json_t &condition)
		{ return &condition; });
	std::set<std::string> asked;
	for (const json_t *condition : conditions)
	{
		std::string only_if = ReadCondition(*condition, &nag->notes);
		if (only_if.empty())
			continue;
		AddLine(&base.condition, only_if, " and ");
		asked.insert(Str_Lower(VariableName(condition->Get("variableName").Str())));
	}

	std::vector<const json_t *> phrases;
	for (const json_t &phrase : from.Get("capturePhrases").items)
	{
		if (!Trimmed(phrase.Get("phrase").Str()).empty())
			phrases.push_back(&phrase);
	}
	bool in_order = from.Get("captureMethod").Str() == "Sequential" && phrases.size() > 1;
	std::string step_name = "step of " + VariableName(base.name);
	for (size_t i = 0; i < phrases.size(); i++)
	{
		phrase_t phrase = ReadPhrase(*phrases[i], nullptr, &nag->notes);
		phrase_work_t work = ReadActions(nag, from, phrases[i]->Get("phraseId").Str(), phrase);
		trigger_t one = base;
		one.pattern = phrase.pattern;
		one.regex = phrase.regex;
		if (i > 0)
			one.name += " #" + std::to_string(i + 1);
		std::set<std::string> asked_here = asked;
		for (const auto &[variable, group] : phrase.stored)
		{
			AddLine(&one.condition, variable + " == {" + group + "}", " and ");
			asked_here.insert(Str_Lower(variable));
		}
		if (in_order)
		{
			if (i > 0)
				AddLine(&one.condition, step_name + " == " + std::to_string(i), " and ");
			// what this line caught, for the texts of the lines after it
			for (size_t group = 1; group < phrase.groups.size() && i + 1 < phrases.size(); group++)
			{
				const std::string &name = phrase.groups[group];
				if (!name.empty() && name != "ts")
					work.variables.push_back({ VAR_SET, name, "{" + name + "}", 0 });
			}
			bool done = i + 1 == phrases.size();
			work.variables.push_back({ done ? VAR_CLEAR : VAR_SET, step_name, done ? "" : std::to_string(i + 1), 0 });
			asked_here.insert(Str_Lower(step_name));
		}
		AddTriggers(one, work, asked_here, &nag->notes, &out);
	}
	if (!out.empty())
		AddResets(nag, from, base, &out);

	// what stays behind goes in the comments
	std::string classes;
	for (const json_t &level : from.Get("classLevels").items)
		AddLine(&classes, level.Get("class").Str(), ", ");
	if (!classes.empty())
		nag->notes.insert("only for " + classes);
	for (const trigger_t &trigger : out)
	{
		if (!trigger.sound.empty())
			nag->result->missing_sounds++;
		std::string error = Trig_Test(trigger, "Tester", "").error;
		if (!error.empty())
			nag->notes.insert("its pattern: it has something we can't read (" + error + ")");
	}
	std::string comments = from.Get("comments").Str(), left_out;
	for (const std::string &note : nag->notes)
		AddLine(&left_out, note, "; ");
	if (!left_out.empty())
		AddLine(&comments, "From EQ Nag. Not carried over: " + left_out + ".", "\n\n");
	for (trigger_t &trigger : out)
		trigger.comments = comments;
	return out;
}

void WalkFolders (nag_reader_t *nag, const json_t &folders, const std::vector<std::string> &path, const std::vector<const json_t *> &conditions)
{
	for (const json_t &folder : folders.items)
	{
		std::vector<std::string> here = path;
		here.push_back(folder.Get("name").Str());
		std::vector<const json_t *> asks = conditions;
		std::transform(folder.Get("folderConditions").items.begin(), folder.Get("folderConditions").items.end(), std::back_inserter(asks),
			[] (const json_t &condition)
			{ return &condition; });
		const std::string &id = folder.Get("folderId").Str();
		if (!id.empty())
		{
			nag->folder_path[id] = here;
			nag->folder_conditions[id] = asks;
		}
		nag->result->folders++;
		WalkFolders(nag, folder.Get("children"), here, asks);
	}
}

void ReadSounds (nag_reader_t *nag, const json_t &files)
{
	for (const json_t &file : files.items)
	{
		if (!file.Get("fileId").Str().empty() && !file.Get("fileName").Str().empty())
			nag->sounds[file.Get("fileId").Str()] = file.Get("fileName").Str();
	}
}

// NAG comes with triggers that keep your zone and the spell you're casting; a share asks about them
// without bringing them. Made here (as NAG writes them) when some trigger needs one and none sets it
trigger_t Helper (const char *name, const char *pattern, const char *variable, const char *what, const char *when)
{
	trigger_t helper;
	helper.name = name;
	helper.group = "EQ Nag";
	helper.enabled = false;
	helper.regex = true;
	helper.pattern = pattern;
	helper.comments = std::string("Keeps ") + what + " in the variable " + variable + ". Turn it on with the triggers that ask about it; it knows from the next " + when + " on.";
	GiveVariable(&helper, { VAR_SET, variable, "{1}", 0 });
	return helper;
}

void AddHelpers (nag_reader_t *nag, const std::vector<std::set<std::string>> &asked, trigger_import_t *result)
{
	bool zone = false, spell = false;
	for (size_t i = 0; i < asked.size(); i++)
	{
		for (const std::string &name : asked[i])
		{
			if (nag->variables_set.count(name))
				continue;
			zone |= name == "currentzone";
			spell |= name == "spellbeingcast";
			bool helped = name == "currentzone" || name == "spellbeingcast";
			AddLine(&result->triggers[i].comments,
				helped ? "Needs a trigger in the folder \"EQ Nag\" turned on: " + std::string(name == "currentzone" ? "Your zone." : "The spell you cast.")
					   : "Waits for the variable \"" + name + "\", and nothing in this file sets it.",
				"\n\n");
		}
	}
	if (zone)
		result->triggers.push_back(Helper("Your zone", "(?-i)^You have entered ([A-Z].*)\\.$", "CurrentZone", "the zone you're in", "zoning"));
	if (spell)
		result->triggers.push_back(Helper("The spell you cast", "(?-i)^You begin (?:casting|singing) (.*)\\.$", "SpellBeingCast", "the spell you began last", "cast"));
}

// one list of triggers with its folders and sounds
void ReadPack (const json_t &model, const json_t &files, trigger_import_t *result, std::vector<std::set<std::string>> *asked,
	std::set<std::string> *variables_set)
{
	nag_reader_t nag;
	nag.result = result;
	ReadSounds(&nag, files);
	WalkFolders(&nag, model.Get("folders"), {}, {});
	result->skipped_overlays += (int)model.Get("overlays").items.size();
	for (const json_t &from : model.Get("triggers").items)
	{
		// no phrases: a divider in NAG's list
		if (from.type != JSON_OBJECT || from.Get("capturePhrases").items.empty())
			continue;
		std::vector<trigger_t> made;
		if (!Flag(from.Get("onlyExecuteInDev")))
			made = ReadTrigger(&nag, from);
		if (made.empty())
			result->skipped++;
		else if (!nag.notes.empty())
			result->partly++;
		for (const trigger_t &trigger : made)
		{
			if (trigger.var_action == VAR_SET || trigger.var_action == VAR_ADD)
				variables_set->insert(Str_Lower(trigger.var_name));
			std::vector<std::string> names = Trig_ConditionNames(trigger.condition);
			asked->push_back({ names.begin(), names.end() });
			result->triggers.push_back(trigger);
		}
	}
}
}

bool Nag_IsNag (const json_t &root)
{
	if (root.type != JSON_OBJECT)
		return false;
	return root.Get("quickShares").type == JSON_ARRAY || root.Get("share").Get("quickShares").type == JSON_ARRAY ||
		   root.Get("triggers").type == JSON_ARRAY || root.Get("capturePhrases").type == JSON_ARRAY;
}

bool Nag_Import (const json_t &root, const json_t &files, trigger_import_t *result)
{
	const json_t &share = root.Get("share").type == JSON_OBJECT ? root.Get("share") : root;
	std::vector<std::set<std::string>> asked;  // per trigger: the variables its "only if" asks about
	nag_reader_t all;
	if (share.Get("quickShares").type == JSON_ARRAY)
	{
		for (const json_t &pack : share.Get("quickShares").items)
			ReadPack(pack.Get("model"), share.Get("files"), result, &asked, &all.variables_set);
	}
	else if (root.Get("triggers").type == JSON_ARRAY)
		ReadPack(root, files.Get("files"), result, &asked, &all.variables_set);
	else
		ReadPack(Json_Object({ { "triggers", Json_Array({ root }) } }), files.Get("files"), result, &asked, &all.variables_set);
	AddHelpers(&all, asked, result);

	if (result->triggers.empty())
	{
		result->error = result->skipped ? "nothing in this EQ Nag file has a match here" : "no triggers found in the EQ Nag file";
		return false;
	}
	return true;
}
