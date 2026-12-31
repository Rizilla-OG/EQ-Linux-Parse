// fight_page.cpp -- File > Fight report as a web page: the shown fights, saved
// as one .html to share (src/fight_report.cpp makes the page).

#include "app.h"
#include "fight_report.h"
#include "imgui.h"

#include <algorithm>

namespace
{
std::string saved_path;  // the page just written, for the popup
std::string saved_error;
}

bool FightPage_Possible (const view_t *view)
{
	const std::vector<uint32_t> serials = view->fight.Serials();
	return view->has_fight && !serials.empty() && serials[0] != 0;  // history days keep only totals
}

bool FightPage_Write (const session_t *session, const view_t *view, const std::string &path, std::string *error)
{
	fight_report_input_t input;
	input.fight = &view->fight;
	input.parts = Fight_Parts(session->log, view->fight);
	input.store = &session->log.records;
	input.pets = &session->log.pets;
	input.you = Log_Player();
	input.zone = Zone_At(view->fight.start);
	if (!input.parts.empty() && Zone_At(input.parts.back()->start) != input.zone)
		input.zone.clear();  // fights from more than one zone
	for (const auto &[name, person] : view->fight.people)
	{
		if (!person.is_npc && Class_Of(name) >= 0)
			input.tags[name] = Class_Short(Class_Of(name));
	}
	if (view->group_count >= 2)
		input.groups = view->groups;
	input.by_group = cfg.raid_groups;
	return FightReport_ExportHtml(input, path, error);
}

void FightPage_Ask (const view_t *view)
{
	std::string name = view->fight.name;
	std::replace_if(name.begin(), name.end(), [] (unsigned char ch)
		{ return !isalnum(ch); }, '-');
	App_ShowSaveDialog(SDL_GetKeyboardFocus(), PICK_FIGHT_REPORT, "report-" + name + ".html");
}

void FightPage_Frame (const session_t *session, const view_t *view)
{
	std::string path = App_TakePicked(PICK_FIGHT_REPORT);
	if (!path.empty())
	{
		if (path.size() < 5 || path.compare(path.size() - 5, 5, ".html") != 0)
			path += ".html";
		saved_path = path;
		saved_error.clear();
		if (!FightPage_Possible(view))
			saved_error = "the fight is gone from the open log";
		else
			FightPage_Write(session, view, path, &saved_error);
		ImGui::OpenPopup("Fight report");
	}
	if (!ImGui::BeginPopupModal("Fight report", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		return;
	if (saved_error.empty())
		ImGui::Text("Saved %s\nAnyone can open it in a browser. It holds everyone's names and numbers from these fights.", saved_path.c_str());
	else
		ImGui::Text("Not saved: %s", saved_error.c_str());
	if (saved_error.empty())
	{
		if (ImGui::Button("Open it"))
		{
			SDL_OpenURL(("file://" + saved_path).c_str());
			ImGui::CloseCurrentPopup();
		}
		ImGui::SameLine();
	}
	if (ImGui::Button("Close"))
		ImGui::CloseCurrentPopup();
	ImGui::EndPopup();
}
