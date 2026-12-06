// ui_voice.cpp -- the Discord voice window: who is talking right now.
//
// One row per person talking: round avatar with a green ring, then the
// name. A row fades in when they start and out about a second after they
// stop, so a locked window over the game shows nothing while it's quiet.
// "Show everyone" lists the whole channel instead, dimmed, with the
// talkers lit. Avatars are PNGs that discord_voice.cpp downloaded; they
// become textures of this window's renderer (made once, kept by user id).
// Without a picture the circle holds the name's first letter.

#include "app.h"
#include "imgui.h"

#include <map>

namespace
{
const float	FADE_IN_MS = 120.0f;
const float	FADE_OUT_MS = 1000.0f;		// a row stays a moment after they stop
const ImU32	talking_green = IM_COL32(67, 181, 129, 255);		// Discord's speaking ring

struct avatar_texture_t
{
	std::string		path;
	SDL_Texture		*texture = nullptr;
};
std::map<std::string, avatar_texture_t>	textures;		// by user id
std::map<std::string, float>			shown;			// by user id: 0..1 how visible

SDL_Texture *Avatar (SDL_Renderer *renderer, const voice_member_t &member)
{
	if (member.avatar_path.empty())
		return nullptr;
	avatar_texture_t	&entry = textures[member.id];
	if (entry.path == member.avatar_path)
		return entry.texture;
	if (entry.texture)
		SDL_DestroyTexture(entry.texture);
	entry.texture = nullptr;
	entry.path = member.avatar_path;
	SDL_Surface	*picture = SDL_LoadPNG(member.avatar_path.c_str());
	if (picture)
	{
		entry.texture = SDL_CreateTextureFromSurface(renderer, picture);
		SDL_DestroySurface(picture);
	}
	return entry.texture;
}

ImU32 Fade (ImU32 color, float alpha)
{
	int	a = (int)(((color >> IM_COL32_A_SHIFT) & 0xFF) * alpha);
	return (color & ~IM_COL32_A_MASK) | ((ImU32)a << IM_COL32_A_SHIFT);
}
}

void UI_Voice (SDL_Renderer *renderer)
{
	const ImGuiViewport	*vp = ImGui::GetMainViewport();
	ImGui::SetNextWindowPos(vp->Pos);
	ImGui::SetNextWindowSize(vp->Size);
	// unlocked: a see-through box shows where it is, to drag and size it
	ImGui::SetNextWindowBgAlpha(cfg.overlay_locked ? 0.0f : 0.35f);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, cfg.overlay_locked ? 0.0f : 1.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4, 4));
	ImGui::Begin("##voice", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings
		| ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

	ImDrawList	*draw = ImGui::GetWindowDrawList();
	float		frame_ms = ImGui::GetIO().DeltaTime * 1000.0f;
	float		line = ImGui::GetTextLineHeight();
	float		size = std::max(24.0f, line * 1.6f);		// avatar diameter
	ImVec2		at = ImGui::GetCursorScreenPos();
	const std::vector<voice_member_t>	&members = Voice_Members();

	if (!cfg.overlay_locked)
	{
		ImGui::TextDisabled("Discord voice: %s", Voice_Status().c_str());
		at = ImGui::GetCursorScreenPos();
	}

	for (const voice_member_t &member : members)
	{
		float	&visible = shown[member.id];
		bool	wanted = member.speaking || cfg.voice_everyone;
		float	step = frame_ms / (wanted ? FADE_IN_MS : FADE_OUT_MS);
		visible = wanted ? std::min(1.0f, visible + step) : std::max(0.0f, visible - step);
		if (visible <= 0.0f)
			continue;

		// everyone shown: the quiet ones dimmed, talkers full
		float	alpha = visible * (cfg.voice_everyone && !member.speaking ? 0.45f : 1.0f);
		ImVec2	center(at.x + size * 0.5f, at.y + size * 0.5f);
		SDL_Texture	*texture = Avatar(renderer, member);
		if (texture)
			draw->AddImageRounded((ImTextureID)(intptr_t)texture, at, ImVec2(at.x + size, at.y + size), ImVec2(0, 0),
				ImVec2(1, 1), Fade(IM_COL32_WHITE, alpha), size * 0.5f);
		else
		{
			// eqlp: no picture: a Discord-blue circle with the first letter
			draw->AddCircleFilled(center, size * 0.5f, Fade(IM_COL32(88, 101, 242, 255), alpha));
			char	letter[2] = { member.name.empty() ? '?' : (char)toupper((unsigned char)member.name[0]), 0 };
			ImVec2	letter_size = ImGui::CalcTextSize(letter);
			draw->AddText(ImVec2(center.x - letter_size.x * 0.5f, center.y - letter_size.y * 0.5f),
				Fade(IM_COL32_WHITE, alpha), letter);
		}
		if (member.speaking)
			draw->AddCircle(center, size * 0.5f + 1.0f, Fade(talking_green, visible), 0, 2.5f);

		// the name, with a dark outline so it reads over any part of the game
		ImVec2	name_at(at.x + size + 6.0f, center.y - line * 0.5f);
		ImU32	shadow = Fade(IM_COL32(0, 0, 0, 200), alpha);
		for (int dx = -1; dx <= 1; dx++)
		{
			for (int dy = -1; dy <= 1; dy++)
			{
				if (dx || dy)
					draw->AddText(ImVec2(name_at.x + dx, name_at.y + dy), shadow, member.name.c_str());
			}
		}
		draw->AddText(name_at, Fade(IM_COL32_WHITE, alpha), member.name.c_str());
		// muted or deafened: a red mark after the name
		if (member.muted || member.deafened)
		{
			float	name_width = ImGui::CalcTextSize(member.name.c_str()).x;
			const char	*mark = member.deafened ? "deaf" : "muted";
			draw->AddText(ImVec2(name_at.x + name_width + 6.0f, name_at.y), Fade(IM_COL32(237, 66, 69, 255), alpha), mark);
		}
		// eqlp: rows slide together as they fade, so a new talker shows at the top
		at.y += (size + 4.0f) * std::min(1.0f, visible * 1.5f);
	}
	ImGui::End();
	ImGui::PopStyleVar(2);
}

void UI_VoiceClose ()
{
	for (auto &entry : textures)
	{
		if (entry.second.texture)
			SDL_DestroyTexture(entry.second.texture);
	}
	textures.clear();
	shown.clear();
}
