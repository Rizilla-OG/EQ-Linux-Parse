// class_icons.cpp -- class icons, read from the player's own EverQuest install.
//
// EQ draws its class pictures from uifiles/default/<class>NN.tga ("monk01.tga",
// "monk02.tga"...): uncompressed 32-bit TGA sheets cut into 64x128 frames that
// play as a short loop, with a bright "selected" frame at the very end. The art
// is Daybreak's, so none of it ships with EQ-Linux-Parse: it is read at run
// time from the EQ folder next to the log, and with no EQ folder (or a class
// with no files) the meters fall back to text tags ("MNK").
//
// Each class becomes one strip of frames, trimmed to the smallest box that
// holds every frame, made into a texture per SDL renderer (the main window and
// the overlay each have their own).

#include "app.h"
#include "imgui.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <map>
#include <string>
#include <vector>

namespace
{
const int FRAME_W = 64;
const int FRAME_H = 128;
const float FRAMES_PER_SECOND = 12.0f;

// file name start for each CLASS_* (app.h order)
const char *const class_files[NUM_CLASSES] = {
	"warrior",
	"cleric",
	"paladin",
	"ranger",
	"shadowknight",
	"druid",
	"monk",
	"bard",
	"rogue",
	"shaman",
	"necromancer",
	"wizard",
	"magician",
	"enchanter",
	"beastlord",
	"berserker",
};

// eqlp: the frame shown when an icon stands still: the clearest one (lit fist, lit candle, open eye)
const int still_frames[NUM_CLASSES] = { 0, 0, 0, 0, 0, 0, 7, 0, 0, 0, 2, 5, 5, 6, 0, 0 };

struct class_strip_t
{
	int frames = 0;  // 0 = no icon for this class
	int width = 0, height = 0;  // one trimmed frame
	std::vector<uint8_t> rgba;  // frames side by side: (width * frames) x height
};

struct frame_t
{
	std::vector<uint8_t> rgba;  // FRAME_W x FRAME_H
	double brightness = 0;
};

std::string loaded_dir;
bool tried = false;
class_strip_t strips[NUM_CLASSES];
std::map<SDL_Renderer *, std::vector<SDL_Texture *>> textures;
SDL_Renderer *current_renderer;

std::string Lower (std::string text)
{
	std::transform(text.begin(), text.end(), text.begin(), [] (unsigned char c)
		{ return (char)tolower(c); });
	return text;
}

// an uncompressed 32-bit TGA as top-down RGBA
bool LoadTga (const std::string &path, int *width, int *height, std::vector<uint8_t> *rgba)
{
	FILE *file = fopen(path.c_str(), "rb");
	if (!file)
		return false;
	uint8_t header[18];
	bool ok = fread(header, 1, sizeof(header), file) == sizeof(header);
	int w = header[12] | (header[13] << 8);
	int h = header[14] | (header[15] << 8);
	ok = ok && header[1] == 0 && header[2] == 2 && header[16] == 32 && w > 0 && h > 0 && w <= 4096 && h <= 4096;
	ok = ok && fseek(file, 18 + header[0], SEEK_SET) == 0;
	std::vector<uint8_t> bgra;
	if (ok)
	{
		bgra.resize((size_t)w * h * 4);
		ok = fread(bgra.data(), 1, bgra.size(), file) == bgra.size();
	}
	fclose(file);
	if (!ok)
		return false;

	bool top_down = (header[17] & 0x20) != 0;
	rgba->resize(bgra.size());
	for (int y = 0; y < h; y++)
	{
		const uint8_t *from = &bgra[(size_t)(top_down ? y : h - 1 - y) * w * 4];
		uint8_t *to = &(*rgba)[(size_t)y * w * 4];
		for (int x = 0; x < w; x++, from += 4, to += 4)
		{
			to[0] = from[2];
			to[1] = from[1];
			to[2] = from[0];
			to[3] = from[3];
		}
	}
	*width = w;
	*height = h;
	return true;
}

// the frames of one class, in play order, empty cells skipped
std::vector<frame_t> ReadFrames (const std::string &dir, const char *name)
{
	std::vector<std::string> files;
	std::error_code error;
	for (const auto &entry : std::filesystem::directory_iterator(dir, error))
	{
		// "<class>NN.tga", any case ("Berserker01.tga")
		std::string file = Lower(entry.path().filename().string());
		size_t len = strlen(name);
		if (file.size() == len + 6 && file.compare(0, len, name) == 0 && isdigit((unsigned char)file[len]) &&
			isdigit((unsigned char)file[len + 1]) && file.compare(len + 2, 4, ".tga") == 0)
			files.push_back(entry.path().string());
	}
	std::sort(files.begin(), files.end(), [] (const std::string &a, const std::string &b)
		{ return Lower(a) < Lower(b); });

	std::vector<frame_t> frames;
	for (const std::string &path : files)
	{
		int w, h;
		std::vector<uint8_t> sheet;
		if (!LoadTga(path, &w, &h, &sheet))
			continue;
		for (int cell_y = 0; cell_y + FRAME_H <= h; cell_y += FRAME_H)
		{
			for (int cell_x = 0; cell_x + FRAME_W <= w; cell_x += FRAME_W)
			{
				frame_t frame;
				frame.rgba.resize(FRAME_W * FRAME_H * 4);
				int solid = 0;
				double light = 0;
				for (int y = 0; y < FRAME_H; y++)
				{
					const uint8_t *from = &sheet[((size_t)(cell_y + y) * w + cell_x) * 4];
					std::copy(from, from + FRAME_W * 4, &frame.rgba[(size_t)y * FRAME_W * 4]);
					for (int x = 0; x < FRAME_W; x++, from += 4)
					{
						if (from[3] > 20)
						{
							solid++;
							light += (from[0] + from[1] + from[2]) / 3.0;
						}
					}
				}
				if (solid < 60)
					continue;  // an empty cell at the end of a sheet
				frame.brightness = light / solid;
				frames.push_back(std::move(frame));
			}
		}
	}

	// eqlp: the last frame is the bright "selected" glow (every class but berserker): not part of the loop
	if (frames.size() > 2)
	{
		std::vector<double> light(frames.size());
		std::transform(frames.begin(), frames.end(), light.begin(), [] (const frame_t &frame)
			{ return frame.brightness; });
		std::nth_element(light.begin(), light.begin() + light.size() / 2, light.end());
		if (frames.back().brightness > light[light.size() / 2] * 1.12)
			frames.pop_back();
	}
	return frames;
}

// trims the frames to one shared box and lays them side by side
void BuildStrip (const std::vector<frame_t> &frames, class_strip_t *strip)
{
	*strip = class_strip_t();
	int left = FRAME_W, top = FRAME_H, right = 0, bottom = 0;
	for (const frame_t &frame : frames)
	{
		for (int y = 0; y < FRAME_H; y++)
		{
			for (int x = 0; x < FRAME_W; x++)
			{
				if (frame.rgba[((size_t)y * FRAME_W + x) * 4 + 3] <= 20)
					continue;
				left = std::min(left, x);
				right = std::max(right, x + 1);
				top = std::min(top, y);
				bottom = std::max(bottom, y + 1);
			}
		}
	}
	if (frames.empty() || right <= left || bottom <= top)
		return;

	strip->frames = (int)frames.size();
	strip->width = right - left;
	strip->height = bottom - top;
	int row_bytes = strip->width * strip->frames * 4;
	strip->rgba.assign((size_t)row_bytes * strip->height, 0);
	for (int i = 0; i < strip->frames; i++)
	{
		for (int y = 0; y < strip->height; y++)
		{
			const uint8_t *from = &frames[i].rgba[((size_t)(top + y) * FRAME_W + left) * 4];
			std::copy(from, from + strip->width * 4, &strip->rgba[(size_t)y * row_bytes + (size_t)i * strip->width * 4]);
		}
	}
}

void DropTextures ()
{
	for (auto &[renderer, list] : textures)
	{
		for (SDL_Texture *texture : list)
		{
			if (texture)
				SDL_DestroyTexture(texture);
		}
	}
	textures.clear();
}

void LoadAll ()
{
	tried = true;
	std::string dir = loaded_dir + "/uifiles/default";
	int found = 0;
	for (int cls = 0; cls < NUM_CLASSES; cls++)
	{
		BuildStrip(ReadFrames(dir, class_files[cls]), &strips[cls]);
		found += strips[cls].frames > 0;
	}
	if (!found)
		fprintf(stderr, "class icons: none in %s (text tags instead)\n", dir.c_str());
}

SDL_Texture *Texture (int cls)
{
	if (!current_renderer || cls < 0 || cls >= NUM_CLASSES)
		return nullptr;
	if (!tried)
		LoadAll();
	const class_strip_t &strip = strips[cls];
	if (!strip.frames)
		return nullptr;
	std::vector<SDL_Texture *> &list = textures[current_renderer];
	if (list.empty())
		list.assign(NUM_CLASSES, nullptr);
	if (!list[cls])
	{
		list[cls] = SDL_CreateTexture(current_renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, strip.width * strip.frames, strip.height);
		if (list[cls])
		{
			SDL_UpdateTexture(list[cls], nullptr, strip.rgba.data(), strip.width * strip.frames * 4);
			SDL_SetTextureBlendMode(list[cls], SDL_BLENDMODE_BLEND);
			SDL_SetTextureScaleMode(list[cls], SDL_SCALEMODE_LINEAR);
		}
	}
	return list[cls];
}
}

void ClassIcons_SetEqDir (const std::string &eq_dir)
{
	if (eq_dir == loaded_dir && tried)
		return;
	DropTextures();
	std::fill(std::begin(strips), std::end(strips), class_strip_t());
	loaded_dir = eq_dir;
	tried = false;  // read on first use, so a session that never shows icons never reads them
}

void ClassIcons_UseRenderer (SDL_Renderer *renderer)
{
	current_renderer = renderer;
}

void ClassIcons_ForgetRenderer (SDL_Renderer *renderer)
{
	auto it = textures.find(renderer);
	if (it != textures.end())
	{
		for (SDL_Texture *texture : it->second)
		{
			if (texture)
				SDL_DestroyTexture(texture);
		}
		textures.erase(it);
	}
	if (current_renderer == renderer)
		current_renderer = nullptr;
}

float ClassIcons_Width (int cls, float height)
{
	if (!Texture(cls))
		return 0;
	const class_strip_t &strip = strips[cls];
	return height * strip.width / strip.height;
}

float ClassIcons_Draw (ImDrawList *draw, int cls, float x, float y, float height, bool animate, int phase)
{
	SDL_Texture *texture = Texture(cls);
	if (!texture)
		return 0;
	const class_strip_t &strip = strips[cls];
	int frame = still_frames[cls] < strip.frames ? still_frames[cls] : 0;
	if (animate)
		frame = ((int)(ImGui::GetTime() * FRAMES_PER_SECOND) + phase) % strip.frames;
	float width = height * strip.width / strip.height;
	float u0 = (float)frame / strip.frames;
	float u1 = (float)(frame + 1) / strip.frames;
	draw->AddImage((ImTextureID)(intptr_t)texture, ImVec2(x, y), ImVec2(x + width, y + height), ImVec2(u0, 0), ImVec2(u1, 1));
	return width;
}
