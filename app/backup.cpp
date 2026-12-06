// backup.cpp -- File > Back up settings / Restore settings (the zip work is
// src/settings_backup.cpp).
//
// Restoring happens after the app has closed normally (so nothing it still
// holds can be saved over the restored files), and the app then starts
// itself again: main() calls App_FinishRestore.

#include "app.h"
#include "imgui.h"
#include "settings_backup.h"

#include <ctime>

std::string app_restore_path;  // a backup to restore once the app has closed

namespace
{
std::string backup_message;  // what the last backup or restore did
std::string restore_asked;  // a picked backup waiting for "Restore"

std::string Stamp (const char *format)
{
	time_t now = time(nullptr);
	tm local;
	char text[32];
	localtime_r(&now, &local);
	strftime(text, sizeof(text), format, &local);
	return text;
}

}

bool App_FinishRestore (std::string *saved_to, std::string *error)
{
	return Backup_Restore(app_restore_path, Cfg_Dir(), Cfg_DataDir(), Stamp("%Y-%m-%d-%H%M%S"), saved_to, error);
}

// the File menu's two items
void Backup_MenuItems ()
{
	if (ImGui::MenuItem("Back up settings..."))
		App_ShowSaveDialog(SDL_GetKeyboardFocus(), PICK_BACKUP_SAVE, "eq-linux-parse-backup-" + Stamp("%Y-%m-%d") + ".zip");
	if (ImGui::MenuItem("Restore settings..."))
		App_ShowOpenDialog(SDL_GetKeyboardFocus(), PICK_BACKUP_OPEN);
}

// picked files, the "restore?" question, and what happened
void UI_Backup ()
{
	std::string save_to = App_TakePicked(PICK_BACKUP_SAVE);
	if (!save_to.empty())
	{
		if (save_to.size() < 4 || save_to.compare(save_to.size() - 4, 4, ".zip") != 0)
			save_to += ".zip";
		std::string error;
		backup_message = Backup_Write(save_to, Cfg_Dir(), Cfg_DataDir(), &error) ? "Backed up to " + save_to : "The backup failed: " + error;
		ImGui::OpenPopup("Backup###backupmessage");
	}
	std::string open = App_TakePicked(PICK_BACKUP_OPEN);
	if (!open.empty())
	{
		int files = 0;
		std::string error;
		if (Backup_Check(open, &files, &error))
		{
			restore_asked = open;
			ImGui::OpenPopup("Restore settings?###restoreask");
		}
		else
		{
			backup_message = "Can't restore " + open + ": " + error;
			ImGui::OpenPopup("Backup###backupmessage");
		}
	}

	if (ImGui::BeginPopupModal("Restore settings?###restoreask", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
	{
		ImGui::TextUnformatted(restore_asked.c_str());
		ImGui::Spacing();
		ImGui::TextUnformatted("This replaces your settings, triggers, timers, pets, bests and fight history\n"
							   "with the ones in this backup. What you have now is saved first, to\n"
							   "~/.local/share/eq-linux-parse/backups/.\n\n"
							   "EQ-Linux-Parse closes, restores, and starts again.");
		ImGui::Spacing();
		if (ImGui::Button("Restore"))
		{
			app_restore_path = restore_asked;
			App_RequestQuit();
			ImGui::CloseCurrentPopup();
		}
		ImGui::SameLine();
		if (ImGui::Button("Cancel"))
		{
			restore_asked.clear();
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}
	if (ImGui::BeginPopupModal("Backup###backupmessage", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
	{
		ImGui::TextUnformatted(backup_message.c_str());
		if (ImGui::Button("OK"))
			ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
	}
}
