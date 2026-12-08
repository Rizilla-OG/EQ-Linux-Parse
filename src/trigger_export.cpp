// trigger_export.cpp -- triggers as an EQLogParser pack. See trigger_export.h.

#include "trigger_export.h"
#include "json.h"

#include <cmath>
#include <zlib.h>

namespace
{
json_t Text (const std::string &text)
{
	json_t value;
	value.type = JSON_STRING;
	value.text = text;
	return value;
}

json_t Number (double number)
{
	json_t value;
	value.type = JSON_NUMBER;
	value.number = number;
	return value;
}

// a float setting as EQLogParser keeps it: to the millisecond, no float noise (0.1f, not 0.10000000149)
json_t Seconds (float seconds)
{
	return Number(std::round(seconds * 1000.0) / 1000.0);
}

json_t Bool (bool on)
{
	json_t value;
	value.type = JSON_BOOL;
	value.boolean = on;
	return value;
}

json_t Null ()
{
	return json_t();
}

json_t Array ()
{
	json_t value;
	value.type = JSON_ARRAY;
	return value;
}

// a sound by its name only: a folder path is the sharer's own disk
std::string FileName (const std::string &path)
{
	size_t slash = path.find_last_of("/\\");
	return slash == std::string::npos ? path : path.substr(slash + 1);
}

// EQLogParser's TriggerData for one trigger
json_t Data (const trigger_t &trigger)
{
	json_t data;
	data.type = JSON_OBJECT;
	auto set = [&] (const char *key, json_t value)
	{ data.members.push_back({ key, value }); };
	// a {TS} in the pattern sets the length when it fires: still a timer
	bool timed = trigger.timer_seconds > 0 || trigger.pattern.find("{TS}") != std::string::npos || trigger.pattern.find("{ts}") != std::string::npos;
	int timer_type = !timed ? 0 : trigger.timer_loops > 0 ? 4
														  : 1;
	set("Comments", Text(trigger.comments));
	set("Pattern", Text(trigger.pattern));
	set("UseRegex", Bool(trigger.regex));
	set("PreviousPattern", Text(trigger.previous_pattern));
	set("PreviousUseRegex", Bool(trigger.previous_regex));
	set("TextToDisplay", Text(trigger.display));
	set("TextToSpeak", Text(trigger.speak));
	set("SoundToPlay", Text(FileName(trigger.sound)));
	set("Priority", Number(trigger.priority));
	set("LockoutTime", Seconds(trigger.lockout));
	set("TimerType", Number(timer_type));
	set("EnableTimer", Bool(timer_type != 0));
	set("DurationSeconds", Seconds(trigger.timer_seconds));
	set("TimesToLoop", Number(trigger.timer_loops));
	set("AltTimerName", Text(trigger.timer_name));
	set("TriggerAgainOption", Number(trigger.timer_again));
	set("WarningSeconds", Number(std::round(trigger.warning_seconds)));  // a whole number in EQLogParser
	set("WarningTextToDisplay", Text(trigger.warning_display));
	set("WarningTextToSpeak", Text(trigger.warning_speak));
	set("EndTextToDisplay", Text(trigger.end_display));
	set("EndTextToSpeak", Text(trigger.end_speak));
	set("EndSoundToPlay", Text(FileName(trigger.end_sound)));
	set("EndEarlyTextToDisplay", Text(trigger.end_early_display));
	set("EndEarlyTextToSpeak", Text(trigger.end_early_speak));
	set("RepeatedResetTime", Number(trigger.counter_reset));
	set("RepeatedResetSlides", Bool(trigger.counter_slides));
	static const char *const end_keys[3][2] = { { "EndEarlyPattern", "EndUseRegex" },
		{ "EndEarlyPattern2", "EndUseRegex2" }, { "EndEarlyPattern3", "EndUseRegex3" } };
	for (int i = 0; i < 3; i++)
	{
		bool have = i < (int)trigger.end_early.size();
		set(end_keys[i][0], Text(have ? trigger.end_early[i].pattern : ""));
		set(end_keys[i][1], Bool(have && trigger.end_early[i].regex));
	}
	set("TextToSendToChat", Text(trigger.webhook_text));
	set("ChatWebhook", Text(""));  // never the sharer's webhook
	set("Private", Bool(false));
	set("Volume", Number(4));
	set("VoiceRate", Number(0));
	set("SelectedOverlays", Array());
	return data;
}

json_t Node (const std::string &name, int index)
{
	json_t node;
	node.type = JSON_OBJECT;
	node.members = { { "Id", Null() }, { "Index", Number(index) }, { "IsExpanded", Bool(false) },
		{ "Name", Text(name) }, { "Nodes", Array() }, { "OverlayData", Null() }, { "Parent", Null() },
		{ "TriggerData", Null() } };
	return node;
}

json_t &Member (json_t &node, const char *key)
{
	for (auto &[name, value] : node.members)
	{
		if (name == key)
			return value;
	}
	node.members.push_back({ key, json_t() });
	return node.members.back().second;
}

// the folder at path under the root list, made as needed
json_t &Folder (json_t &root, const std::string &group)
{
	json_t *list = &root;
	size_t start = 0;
	while (start < group.size())
	{
		size_t slash = group.find(" / ", start);
		std::string name = group.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
		start = slash == std::string::npos ? group.size() : slash + 3;
		if (name.empty())
			continue;
		json_t *found = nullptr;
		for (json_t &node : list->items)
		{
			if (node.Get("Name").Str() == name && node.Get("TriggerData").type == JSON_NULL)
				found = &node;
		}
		if (!found)
		{
			list->items.push_back(Node(name, (int)list->items.size()));
			found = &list->items.back();
		}
		list = &Member(*found, "Nodes");
	}
	return *list;
}
}

bool Trig_ExportEqlp (const std::vector<trigger_t> &triggers, const std::string &path, std::string *error, int *ends_dropped)
{
	if (ends_dropped)
		*ends_dropped = 0;
	json_t root = Array();
	for (const trigger_t &trigger : triggers)
	{
		if (ends_dropped && trigger.end_early.size() > 3)
			(*ends_dropped)++;  // EQLogParser keeps three "ends early" lines
		json_t &folder = Folder(root, trigger.group);
		json_t node = Node(trigger.name, (int)folder.items.size());
		Member(node, "TriggerData") = Data(trigger);
		folder.items.push_back(node);
	}
	std::string text = Json_Write(root);
	gzFile file = gzopen(path.c_str(), "wb9");
	if (!file)
	{
		*error = "can't write " + path;
		return false;
	}
	bool ok = gzwrite(file, text.data(), (unsigned)text.size()) == (int)text.size();
	ok = gzclose(file) == Z_OK && ok;
	if (!ok)
		*error = "writing " + path + " failed";
	return ok;
}
