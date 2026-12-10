// tray.cpp -- the system tray icon and its menu.
//
// SDL's tray needs the AppIndicator library (libayatana-appindicator on
// Arch); without it there's simply no tray icon, the app works the same,
// and Settings says how to get one. With it, closing the main window hides
// it to the tray (cfg.close_to_tray) instead of quitting.
//
// The menu's callbacks run on the main thread while SDL pumps events, so
// they set settings directly; the main loop does the rest each frame.

#include "app.h"
#include "speech.h"
#include "trigger.h"

namespace
{
SDL_Tray *tray;
SDL_TrayEntry *lock_entry, *meter_entry, *alerts_entry, *hidden_entry;
bool show_asked;  // "Show EQ-Linux-Parse" was clicked

void SDLCALL Show (void *, SDL_TrayEntry *)
{
	show_asked = true;
}

void SDLCALL ToggleLock (void *, SDL_TrayEntry *)
{
	cfg.overlay_locked = !cfg.overlay_locked;
}

void SDLCALL ToggleMeter (void *, SDL_TrayEntry *)
{
	cfg.overlay_on = !cfg.overlay_on;
}

void SDLCALL ToggleHidden (void *, SDL_TrayEntry *)
{
	cfg.overlays_hidden = !cfg.overlays_hidden;
}

void SDLCALL ToggleAlerts (void *, SDL_TrayEntry *)
{
	cfg.alerts_on = !cfg.alerts_on;
}

void SDLCALL Silence (void *, SDL_TrayEntry *)
{
	Speech_Silence();
	Trig_StopAll(&trigger_engine);
}

void SDLCALL Quit (void *, SDL_TrayEntry *)
{
	App_RequestQuit();
}

SDL_TrayEntry *Add (SDL_TrayMenu *menu, const char *label, SDL_TrayEntryFlags flags, SDL_TrayCallback callback)
{
	SDL_TrayEntry *entry = SDL_InsertTrayEntryAt(menu, -1, label, flags);
	if (entry && callback)
		SDL_SetTrayEntryCallback(entry, callback, nullptr);
	return entry;
}
}

bool Tray_Init ()
{
	tray = SDL_CreateTray(App_Icon(), "EQ-Linux-Parse");
	if (!tray)
		return false;
	SDL_TrayMenu *menu = SDL_CreateTrayMenu(tray);
	Add(menu, "Show EQ-Linux-Parse", SDL_TRAYENTRY_BUTTON, Show);
	Add(menu, nullptr, SDL_TRAYENTRY_BUTTON, nullptr);  // a separator
	hidden_entry = Add(menu, "Hide all overlays", SDL_TRAYENTRY_CHECKBOX, ToggleHidden);
	lock_entry = Add(menu, "Lock overlays", SDL_TRAYENTRY_CHECKBOX, ToggleLock);
	meter_entry = Add(menu, "DPS meter", SDL_TRAYENTRY_CHECKBOX, ToggleMeter);
	alerts_entry = Add(menu, "Alerts window", SDL_TRAYENTRY_CHECKBOX, ToggleAlerts);
	Add(menu, "Silence speech", SDL_TRAYENTRY_BUTTON, Silence);
	Add(menu, nullptr, SDL_TRAYENTRY_BUTTON, nullptr);
	Add(menu, "Quit", SDL_TRAYENTRY_BUTTON, Quit);
	return true;
}

bool Tray_Active ()
{
	return tray != nullptr;
}

// keeps the menu's ticks in step with the settings; true when the window was asked for
bool Tray_Frame ()
{
	if (!tray)
		return false;
	struct
	{
		SDL_TrayEntry *entry;
		bool on;
	} checks[] = { { lock_entry, cfg.overlay_locked }, { meter_entry, cfg.overlay_on }, { alerts_entry, cfg.alerts_on }, { hidden_entry, cfg.overlays_hidden } };
	for (auto &check : checks)
	{
		if (check.entry && SDL_GetTrayEntryChecked(check.entry) != check.on)
			SDL_SetTrayEntryChecked(check.entry, check.on);
	}
	bool asked = show_asked;
	show_asked = false;
	return asked;
}

void Tray_Shutdown ()
{
	if (tray)
		SDL_DestroyTray(tray);
	tray = nullptr;
}
