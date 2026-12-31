// trigger_import.cpp -- reads trigger packs made by other tools.
//
// EQLogParser .tgf: JSON (often gzipped, .tgf.gz), a tree of nodes. A node
// with TriggerData is a trigger, one with OverlayData an overlay (skipped),
// anything else a folder; folder names become our group path. Fields map
// as EQLogParser uses them (EQLogParser/src/control/processors/TriggerProcessor.cs):
//   TimerType 0 none, 1 countdown, 3 count-up bar (run as countdown), 4 repeating
//   TriggerAgainOption 0..4 == timer_again_t
// The export does not say which triggers were on, so all come in off.
//
// GINA .gtp: a zip with ShareData.xml, <TriggerGroups> of <TriggerGroup>s
// with <Triggers>; mapped as EQLogParser's GinaUtil.cs does.
//
// EQ Nag .nag: a zip with share.json, or JSON on its own: nag.cpp reads it.

#include "trigger_import.h"

#include <algorithm>
#include <cmath>
#include "json.h"
#include "nag.h"
#include "xml.h"

#include <zip.h>
#include <zlib.h>

namespace
{
// no trigger pack is near this: more is a damaged file or a "zip bomb"
const size_t MOST_BYTES = 256u << 20;

// whole file, gunzipped when it starts with the gzip magic
bool ReadFile (const char *path, std::string *data, std::string *error)
{
	gzFile f = gzopen(path, "rb");  // reads plain files as-is too
	if (!f)
	{
		*error = std::string("can't open ") + path;
		return false;
	}
	char buf[1 << 16];
	int got;
	while ((got = gzread(f, buf, sizeof(buf))) > 0)
	{
		data->append(buf, got);
		if (data->size() > MOST_BYTES)
		{
			gzclose(f);
			*error = "the pack unpacks to over 256 MB: not a trigger pack";
			return false;
		}
	}
	bool ok = got == 0;
	gzclose(f);
	if (!ok)
		*error = "read error (damaged .gz?)";
	return ok;
}

std::string JoinPath (const std::vector<std::string> &path)
{
	std::string out;
	for (const std::string &p : path)
	{
		if (!out.empty())
			out += " / ";
		out += p;
	}
	return out;
}

void AddEnd (trigger_t *trigger, const json_t &d, const char *pattern_key, const char *regex_key)
{
	const std::string &pattern = d.Get(pattern_key).Str();
	if (!pattern.empty())
		trigger->end_early.push_back({ pattern, d.Get(regex_key).Bool() });
}

trigger_t FromEqlp (const json_t &node, const std::vector<std::string> &path)
{
	const json_t &d = node.Get("TriggerData");
	trigger_t trigger;

	trigger.name = node.Get("Name").Str();
	trigger.group = JoinPath(path);
	trigger.enabled = false;
	trigger.comments = d.Get("Comments").Str();
	trigger.pattern = d.Get("Pattern").Str();
	trigger.regex = d.Get("UseRegex").Bool();
	trigger.display = d.Get("TextToDisplay").Str();
	trigger.speak = d.Get("TextToSpeak").Str();
	trigger.sound = d.Get("SoundToPlay").Str();
	trigger.priority = d.Get("Priority").type == JSON_NUMBER ? (int)d.Get("Priority").Num() : 3;
	trigger.lockout = (float)d.Get("LockoutTime").Num();

	int timer_type = (int)d.Get("TimerType").Num();
	if (timer_type == 0 && d.Get("EnableTimer").Bool())  // old exports
		timer_type = 1;
	// 1 countdown, 2 fast countdown (tenths shown), 3 stopwatch, 4 repeating: all bars here
	if (timer_type >= 1 && timer_type <= 4)
	{
		trigger.timer_seconds = (float)d.Get("DurationSeconds").Num();
		trigger.timer_loops = timer_type == 4 ? (int)d.Get("TimesToLoop").Num() : 0;
	}
	trigger.timer_name = d.Get("AltTimerName").Str();
	trigger.timer_again = (int)d.Get("TriggerAgainOption").Num();
	if (trigger.timer_again < 0 || trigger.timer_again >= NUM_TIMER_AGAIN)
		trigger.timer_again = TIMER_START_NEW;

	trigger.warning_seconds = (float)d.Get("WarningSeconds").Num();
	trigger.warning_display = d.Get("WarningTextToDisplay").Str();
	trigger.warning_speak = d.Get("WarningTextToSpeak").Str();
	trigger.end_display = d.Get("EndTextToDisplay").Str();
	trigger.end_speak = d.Get("EndTextToSpeak").Str();
	trigger.end_sound = d.Get("EndSoundToPlay").Str();
	trigger.end_early_display = d.Get("EndEarlyTextToDisplay").Str();
	trigger.end_early_speak = d.Get("EndEarlyTextToSpeak").Str();
	if (d.Get("RepeatedResetTime").type == JSON_NUMBER)
		trigger.counter_reset = (float)d.Get("RepeatedResetTime").Num();
	trigger.counter_slides = d.Get("RepeatedResetSlides").Bool();
	trigger.previous_pattern = d.Get("PreviousPattern").Str();
	// a pack's webhook URL is never taken (it could send your log text anywhere); its text is
	trigger.webhook_text = d.Get("TextToSendToChat").Str();
	trigger.previous_regex = d.Get("PreviousUseRegex").Bool();
	// numbers from a pack: never trusted (a huge, infinite or not-a-number
	// value would overflow the timer clock): seconds between 0 and a day
	auto seconds = [] (float value)
	{ return std::isfinite(value) ? std::min(std::max(value, 0.0f), 86400.0f) : 0.0f; };
	trigger.timer_seconds = seconds(trigger.timer_seconds);
	trigger.lockout = seconds(trigger.lockout);
	trigger.warning_seconds = seconds(trigger.warning_seconds);
	trigger.counter_reset = seconds(trigger.counter_reset);
	trigger.timer_loops = std::min(std::max(trigger.timer_loops, 0), 1000);
	trigger.priority = std::min(std::max(trigger.priority, 1), 5);
	AddEnd(&trigger, d, "EndEarlyPattern", "EndUseRegex");
	AddEnd(&trigger, d, "EndEarlyPattern2", "EndUseRegex2");
	AddEnd(&trigger, d, "EndEarlyPattern3", "EndUseRegex3");
	return trigger;
}

void WalkEqlp (const json_t &nodes, std::vector<std::string> &path, trigger_import_t *result)
{
	for (const json_t &node : nodes.items)
	{
		if (node.Get("TriggerData").type == JSON_OBJECT)
			result->triggers.push_back(FromEqlp(node, path));
		else if (node.Get("OverlayData").type == JSON_OBJECT)
			result->skipped_overlays++;
		else
		{
			path.push_back(node.Get("Name").Str());
			result->folders++;
			WalkEqlp(node.Get("Nodes"), path, result);
			path.pop_back();
			continue;
		}
		// triggers can hold child nodes too in old exports
		WalkEqlp(node.Get("Nodes"), path, result);
	}
}

// one file from inside a zip, by name (any case)
bool ReadZipEntry (const char *path, const char *name, std::string *out, std::string *error)
{
	int open_error = 0;
	zip_t *archive = zip_open(path, ZIP_RDONLY, &open_error);
	if (!archive)
	{
		*error = "can't open the pack as a zip";
		return false;
	}
	zip_int64_t index = zip_name_locate(archive, name, ZIP_FL_NOCASE | ZIP_FL_NODIR);
	zip_file_t *entry = index >= 0 ? zip_fopen_index(archive, (zip_uint64_t)index, 0) : nullptr;
	if (!entry)
	{
		*error = std::string("no ") + name + " in the pack";
		zip_close(archive);
		return false;
	}
	char chunk[1 << 16];
	zip_int64_t got;
	while ((got = zip_fread(entry, chunk, sizeof(chunk))) > 0 && out->size() <= MOST_BYTES)
		out->append(chunk, (size_t)got);
	zip_fclose(entry);
	zip_close(archive);
	if (got < 0)
		*error = "the pack is damaged";
	else if (out->size() > MOST_BYTES)
		*error = "the pack unpacks to over 256 MB: not a trigger pack";
	return got == 0;
}

// JSON text, with or without the mark some Windows programs put in front
bool ParseJson (const std::string &data, json_t *root, std::string *error)
{
	size_t skip = data.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
	return Json_Parse(data.data() + skip, data.size() - skip, root, error);
}

// NAG keeps its sounds' names in a file beside the trigger database
json_t NagSounds (const std::string &path)
{
	json_t files;
	std::string data, error;
	size_t slash = path.find_last_of('/');
	if (!ReadFile((path.substr(0, slash == std::string::npos ? 0 : slash + 1) + "files-database.json").c_str(), &data, &error) ||
		!ParseJson(data, &files, &error))
		return json_t();
	return files;
}

bool LooksLikeXml (const std::string &data)
{
	// UTF-16 (a byte order mark either way round)
	if (data.size() >= 2 && (((unsigned char)data[0] == 0xFF && (unsigned char)data[1] == 0xFE) || ((unsigned char)data[0] == 0xFE && (unsigned char)data[1] == 0xFF)))
		return true;
	size_t first = data.find_first_not_of(" \t\r\n\xEF\xBB\xBF");
	return first != std::string::npos && data[first] == '<';
}

// GINA writes UTF-16 at times: make it UTF-8 (BMP is enough for trigger text)
std::string FromUtf16 (const std::string &data)
{
	bool big_endian = (unsigned char)data[0] == 0xFE;
	std::string out;
	for (size_t at = 2; at + 1 < data.size(); at += 2)
	{
		unsigned code = big_endian ? ((unsigned char)data[at] << 8) | (unsigned char)data[at + 1]
								   : ((unsigned char)data[at + 1] << 8) | (unsigned char)data[at];
		if (code < 0x80)
			out += (char)code;
		else if (code < 0x800)
		{
			out += (char)(0xC0 | (code >> 6));
			out += (char)(0x80 | (code & 0x3F));
		}
		else
		{
			out += (char)(0xE0 | (code >> 12));
			out += (char)(0x80 | ((code >> 6) & 0x3F));
			out += (char)(0x80 | (code & 0x3F));
		}
	}
	return out;
}

// one GINA <Trigger>, mapped the way EQLogParser's GinaUtil.cs does, except
// that texts GINA had switched off (UseText false) stay off
trigger_t FromGina (const xml_node_t &node, const std::vector<std::string> &path, trigger_import_t *result)
{
	trigger_t trigger;
	trigger.name = node.Text("Name");
	trigger.group = JoinPath(path);
	trigger.enabled = false;
	trigger.comments = node.Text("Comments");
	trigger.pattern = node.Text("TriggerText");
	trigger.regex = node.Flag("EnableRegex");
	if (node.Flag("UseText"))
		trigger.display = node.Text("DisplayText");
	if (node.Flag("UseTextToVoice"))
		trigger.speak = node.Text("TextToVoiceText");
	trigger.priority = node.Flag("InterruptSpeech") ? 1 : 3;
	if (node.Flag("PlayMediaFile"))
		result->missing_sounds++;  // GINA's sound files aren't in the pack

	std::string timer_type = node.Text("TimerType");
	if (!timer_type.empty() && timer_type != "NoTimer")
	{
		if (timer_type == "Stopwatch")
			trigger.timer_seconds = 60;  // GINA stopwatches count up; give them a minute, as EQLogParser does
		else
		{
			int seconds = atoi(node.Text("TimerDuration").c_str());
			int millis = atoi(node.Text("TimerMillisecondDuration").c_str());
			trigger.timer_seconds = millis > 0 ? std::max(0.2f, millis / 1000.0f) : (float)seconds;
			if (timer_type == "RepeatingTimer")
				trigger.timer_loops = 5;  // GINA repeats forever; stop after five
		}
		std::string timer_name = node.Text("TimerName");
		if (timer_name != trigger.name)
			trigger.timer_name = timer_name;

		const xml_node_t &ending = node.Child("TimerEndingTrigger");
		if (ending.Flag("UseText"))
			trigger.warning_display = ending.Text("DisplayText");
		if (ending.Flag("UseTextToVoice"))
			trigger.warning_speak = ending.Text("TextToVoiceText");
		int warn = atoi(node.Text("TimerEndingTime").c_str());
		if (node.Flag("UseTimerEnding") || !trigger.warning_speak.empty() || !trigger.warning_display.empty() || warn > 1)
			trigger.warning_seconds = (float)warn;

		const xml_node_t &ended = node.Child("TimerEndedTrigger");
		if (ended.Flag("UseText"))
			trigger.end_display = ended.Text("DisplayText");
		if (ended.Flag("UseTextToVoice"))
			trigger.end_speak = ended.Text("TextToVoiceText");

		std::string behavior = node.Text("TimerStartBehavior");
		if (behavior == "StartNewTimer")
			trigger.timer_again = TIMER_START_NEW;
		else if (behavior == "RestartTimer")
			trigger.timer_again = node.Flag("RestartBasedOnTimerName") ? TIMER_RESTART : TIMER_RESTART_ALL;
		else
			trigger.timer_again = TIMER_IGNORE;

		for (const xml_node_t &ender : node.Child("TimerEarlyEnders").children)
		{
			if (ender.name == "EarlyEnder" && !ender.Text("EarlyEndText").empty())
				trigger.end_early.push_back({ ender.Text("EarlyEndText"), ender.Flag("EnableRegex") });
		}
	}
	return trigger;
}

// <TriggerGroups> holds <TriggerGroup>s; each has a <Name>, <Triggers> and
// maybe more <TriggerGroups>
void WalkGina (const xml_node_t &groups, std::vector<std::string> &path, trigger_import_t *result)
{
	for (const xml_node_t &group : groups.children)
	{
		if (group.name == "TriggerGroups")
		{
			WalkGina(group, path, result);
			continue;
		}
		if (group.name != "TriggerGroup")
			continue;
		path.push_back(group.Text("Name"));
		result->folders++;
		for (const xml_node_t &trigger : group.Child("Triggers").children)
		{
			if (trigger.name == "Trigger")
				result->triggers.push_back(FromGina(trigger, path, result));
		}
		for (const xml_node_t &inner : group.children)
		{
			if (inner.name == "TriggerGroups")
				WalkGina(inner, path, result);
		}
		path.pop_back();
	}
}

bool ImportGina (std::string xml, trigger_import_t *result)
{
	if (xml.size() >= 2 && (((unsigned char)xml[0] == 0xFF && (unsigned char)xml[1] == 0xFE) || ((unsigned char)xml[0] == 0xFE && (unsigned char)xml[1] == 0xFF)))
		xml = FromUtf16(xml);

	xml_node_t root;
	if (!Xml_Parse(xml, &root, &result->error))
	{
		result->error = "not a GINA trigger file: " + result->error;
		return false;
	}
	std::vector<std::string> path;
	WalkGina(root, path, result);
	if (result->triggers.empty())
	{
		result->error = "no triggers found in the GINA file";
		return false;
	}
	return true;
}
}

bool Trig_Import (const char *path, trigger_import_t *result)
{
	*result = trigger_import_t();
	std::string data;
	if (!ReadFile(path, &data, &result->error))
		return false;

	// a zip: NAG's holds share.json (its backups trigger-database.json), GINA's .gtp ShareData.xml
	if (data.size() >= 2 && data[0] == 'P' && data[1] == 'K')
	{
		for (const char *name : { "share.json", "trigger-database.json" })
		{
			std::string text, error;
			json_t share;
			if (!ReadZipEntry(path, name, &text, &error))
				continue;
			if (!ParseJson(text, &share, &result->error) || !Nag_IsNag(share))
			{
				result->error = "not an EQ Nag trigger file" + (result->error.empty() ? "" : ": " + result->error);
				return false;
			}
			return Nag_Import(share, json_t(), result);
		}
		std::string xml;
		if (!ReadZipEntry(path, "ShareData.xml", &xml, &result->error))
			return false;
		return ImportGina(xml, result);
	}
	if (LooksLikeXml(data))
		return ImportGina(data, result);

	json_t root;
	if (!ParseJson(data, &root, &result->error))
	{
		result->error = "not a trigger file: " + result->error;
		return false;
	}
	if (Nag_IsNag(root))
		return Nag_Import(root, NagSounds(path), result);
	if (root.type == JSON_OBJECT)  // a single node exported on its own
	{
		json_t list;
		list.type = JSON_ARRAY;
		list.items.push_back(root);
		root = list;
	}

	std::vector<std::string> folder;
	WalkEqlp(root, folder, result);

	// every node sits under EQLogParser's root "Triggers" folder (exports
	// can nest it twice); drop it
	const std::string prefix = "Triggers / ";
	for (trigger_t &trigger : result->triggers)
	{
		while (trigger.group.compare(0, prefix.size(), prefix) == 0)
			trigger.group.erase(0, prefix.size());
		if (trigger.group == "Triggers")
			trigger.group.clear();
	}
	if (result->triggers.empty())
	{
		result->error = "no triggers found in the file";
		return false;
	}
	return true;
}
