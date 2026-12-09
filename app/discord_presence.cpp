// discord_presence.cpp -- Discord Rich Presence: your Discord profile shows
// what you're doing in EverQuest.
//
// "Playing <your app's name>", then "Rizilla, Monk" and the line picked in
// Settings: your average DPS or heals over your last 30 fights ("12.3k avg
// DPS, last 30 fights"), the zone, this fight's DPS, or your own text with
// codes; "Fighting Emperor Ssraeshza, ..." in front while you fight. Shown
// with the time since EQ-Linux-Parse started. Discord only shows a game it
// knows by an Application ID, so this needs a free app of your own from the
// Discord Developer Portal (its name is the "Playing ..." line, its icon the
// picture); paste its ID in Settings. No sign-in: presence needs none.
//
// Its own socket to the desktop app (discord_ipc.cpp), apart from the voice
// window's. Discord takes at most 5 updates in 20 s, so a change goes out at
// most every 15 s; it's sent again each minute anyway, so it comes back if
// something replaced it. Turned off, or on quit, the presence is cleared.

#include "app.h"
#include "discord_ipc.h"
#include "json.h"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <unistd.h>

namespace
{
const uint64_t RETRY_MS = 10000;
const uint64_t UPDATE_MS = 15000;  // Discord's limit is 5 in 20 s
const uint64_t REFRESH_MS = 60000;  // sent again unchanged: back after anything replaced it
const time_t LIVE_FIGHT_SECONDS = 15;  // a fight with no lines this long isn't "now"

discord_ipc_t ipc;
bool ready;  // Discord answered the handshake
uint64_t next_try_ms;
uint64_t sent_at_ms;
std::string sent;  // the activity last sent ("" = none yet)
std::string status = "Off";
time_t started = time(nullptr);  // the "elapsed" clock: since EQ-Linux-Parse started

bool ValidId (const std::string &id)
{
	return id.size() >= 15 && id.size() <= 25 && std::all_of(id.begin(), id.end(), [] (unsigned char ch)
													 { return isdigit(ch); });
}

void Disconnect (const char *why)
{
	Ipc_Close(&ipc);
	ready = false;
	sent.clear();
	status = why;
}

// eqlp: the averages only change when a fight closes, so they're worked out then, not each frame
struct averages_t
{
	size_t fights_closed = (size_t)-1;
	uint32_t last_serial = 0;  // the newest closed fight: a reopened log can refill to the same count
	int opens = -1;  // session_t::opens
	size_t pets = 0;  // pets learned later change whose damage is whose
	std::string who;
	int count = 0;
	double dps = 0, hps = 0;
	int dps_fights = 0, hps_fights = 0;
} averages;

void UpdateAverages (const session_t *session, const std::string &you)
{
	const fight_log_t &log = session->log;
	int count = std::clamp(cfg.presence_fights, 1, 1000);
	uint32_t last_serial = log.done.empty() ? 0 : log.done.back().serial;
	if (averages.fights_closed == log.done.size() && averages.last_serial == last_serial && averages.opens == session->opens && averages.pets == log.pets.size() && averages.who == you && averages.count == count)
		return;
	averages.fights_closed = log.done.size();
	averages.last_serial = last_serial;
	averages.opens = session->opens;
	averages.pets = log.pets.size();
	averages.who = you;
	averages.count = count;
	averages.dps = Fight_RecentAverage(log, you, count, false, &averages.dps_fights);
	averages.hps = Fight_RecentAverage(log, you, count, true, &averages.hps_fights);
}

std::string Average (double value, int fights, const char *what)
{
	if (fights <= 0)
		return "";
	return std::string(Fmt_Num(value)) + " avg " + what + ", last " + std::to_string(fights) + (fights == 1 ? " fight" : " fights");
}

// the custom line: {dps} {hps} {zone} {fights} filled in
std::string Custom (const std::string &zone)
{
	std::string out;
	const std::string &text = cfg.presence_custom;
	for (size_t at = 0; at < text.size();)
	{
		size_t close = text[at] == '{' ? text.find('}', at) : std::string::npos;
		std::string code = close != std::string::npos ? text.substr(at + 1, close - at - 1) : "";
		if (code == "dps")
			out += Fmt_Num(averages.dps);
		else if (code == "hps")
			out += Fmt_Num(averages.hps);
		else if (code == "zone")
			out += zone;
		else if (code == "fights")
			out += std::to_string(averages.dps_fights);
		else
		{
			out += text[at++];
			continue;
		}
		at = close + 1;
	}
	return out;
}

// what the profile should say now
std::string Activity (const session_t *session)
{
	std::string you = Log_Player();
	std::string details = you.empty() ? std::string("EverQuest") : you;
	int cls = you.empty() ? -1 : Class_Of(you);
	if (cls >= 0)
		details += std::string(", ") + Class_Long(cls);

	const fight_log_t &log = session->log;
	UpdateAverages(session, you);
	std::string zone = Zone_At(session->last_log_time);

	// the fight going on now, if any
	const fight_t *fight = nullptr;
	if (log.last_active >= 0 && log.last_active < (int)log.open.size() && session->last_log_time - log.open[log.last_active].end <= LIVE_FIGHT_SECONDS)
		fight = &log.open[log.last_active];

	std::string line;  // the picked line
	switch (cfg.presence_line)
	{
	case PRESENCE_AVG_DPS:
		line = Average(averages.dps, averages.dps_fights, "DPS");
		break;
	case PRESENCE_AVG_HEALS:
		line = Average(averages.hps, averages.hps_fights, "HPS");
		break;
	case PRESENCE_FIGHT_DPS:
		if (fight)
		{
			auto me = fight->people.find(you);
			if (me != fight->people.end())
				line = std::string(Fmt_Num((double)fight_t::DamageOut(me->second) / std::max(1, fight->Seconds()))) + " DPS";
		}
		break;
	case PRESENCE_CUSTOM:
		line = Custom(zone);
		break;
	default:
		break;
	}

	std::string state;
	bool fighting = fight && (cfg.presence_fight || cfg.presence_line == PRESENCE_FIGHT_DPS);
	if (fighting)
	{
		state = "Fighting " + fight->name;
		if (!line.empty())
			state += ", " + line;
		else if (!zone.empty())
			state += " in " + zone;
	}
	else if (!line.empty())
		state = line;
	else if (!zone.empty())
		state = "In " + zone;  // zone picked, or nothing to show yet

	std::string activity = "{\"details\":" + Ipc_Quote(details.substr(0, 128));
	if (!state.empty())
		activity += ",\"state\":" + Ipc_Quote(state.substr(0, 128));
	activity += ",\"timestamps\":{\"start\":" + std::to_string((long long)started) + "}}";
	return activity;
}

void SetActivity (const std::string &activity)
{
	std::string args = "{\"pid\":" + std::to_string(getpid());
	if (!activity.empty())
		args += ",\"activity\":" + activity;
	if (!Ipc_Command(&ipc, "SET_ACTIVITY", args + "}"))
		Disconnect("Lost Discord");
}

void HandleMessage (const json_t &message)
{
	const std::string &evt = message.Get("evt").Str();
	if (message.Get("cmd").Str() == "DISPATCH" && evt == "READY")
	{
		ready = true;
		status = "Showing on your Discord profile";
	}
	else if (evt == "ERROR")
		status = "Discord: " + message.Get("data").Get("message").Str();
}
}

void Presence_Frame (const session_t *session, uint64_t now_ms)
{
	if (!cfg.presence_on || !ValidId(cfg.presence_app_id))
	{
		if (ipc.fd >= 0)
		{
			if (ready)
				SetActivity("");  // clear it from the profile
			Disconnect("Off");
		}
		status = cfg.presence_on ? "Needs your Application ID (below)" : "Off";
		next_try_ms = 0;
		return;
	}
	if (ipc.fd < 0)
	{
		if (now_ms < next_try_ms)
			return;
		next_try_ms = now_ms + RETRY_MS;
		if (!Ipc_Connect(&ipc, cfg.presence_app_id.c_str()))
		{
			status = "Discord isn't running";
			return;
		}
		status = "Connecting to Discord";
	}
	std::vector<std::string> payloads;
	bool open = Ipc_Read(&ipc, &payloads);
	for (const std::string &payload : payloads)
	{
		json_t message;
		std::string error;
		if (Json_Parse(payload.data(), payload.size(), &message, &error))
			HandleMessage(message);
	}
	if (!open)
	{
		// eqlp: a wrong ID gets the socket closed right after the handshake
		Disconnect(ready ? "Discord closed" : "Discord said no: check the Application ID");
		return;
	}
	if (!ready)
		return;
	std::string activity = Activity(session);
	bool due = activity != sent ? now_ms - sent_at_ms >= UPDATE_MS : now_ms - sent_at_ms >= REFRESH_MS;
	if (sent.empty() || due)
	{
		SetActivity(activity);
		sent = activity;
		sent_at_ms = now_ms;
	}
}

void Presence_Shutdown ()
{
	if (ipc.fd >= 0 && ready)
		SetActivity("");
	Disconnect("Off");
}

const std::string &Presence_Status ()
{
	return status;
}
