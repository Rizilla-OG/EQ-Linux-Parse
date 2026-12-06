// discord_presence.cpp -- Discord Rich Presence: your Discord profile shows
// what you're doing in EverQuest.
//
// "Playing <your app's name>", then "Rizilla, Monk" and either the fight
// ("Fighting Emperor Ssraeshza, 12.3k DPS") or the zone ("In Vex Thal"),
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

// what the profile should say now
std::string Activity (const session_t *session)
{
	std::string you = Log_Player();
	std::string details = you.empty() ? std::string("EverQuest") : you;
	int cls = you.empty() ? -1 : Class_Of(you);
	if (cls >= 0)
		details += std::string(", ") + Class_Long(cls);

	std::string state;
	const fight_log_t &log = session->log;
	if (cfg.presence_fight && log.last_active >= 0 && log.last_active < (int)log.open.size())
	{
		const fight_t &fight = log.open[log.last_active];
		auto me = fight.people.find(you);
		if (session->last_log_time - fight.end <= LIVE_FIGHT_SECONDS)
		{
			state = "Fighting " + fight.name;
			if (me != fight.people.end())
				state += std::string(", ") + Fmt_Num((double)fight_t::DamageOut(me->second) / std::max(1, fight.Seconds())) + " DPS";
		}
	}
	if (state.empty() && cfg.presence_zone)
	{
		std::string zone = Zone_At(session->last_log_time);
		if (!zone.empty())
			state = "In " + zone;
	}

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
