// piper_voice.cpp -- makes newer Piper voices work with the 2023 Piper
// program. See piper_voice.h.

#include "piper_voice.h"
#include "files.h"
#include "json.h"

#include <algorithm>
#include <cstdio>

namespace
{
// characters, not bytes: UTF-8 continuation bytes don't start one
int Codepoints (const std::string &text)
{
	return (int)std::count_if(text.begin(), text.end(), [] (unsigned char ch)
		{ return (ch & 0xC0) != 0x80; });
}
}

bool PiperVoice_Fix (const std::string &json_path, int *removed, std::string *error)
{
	*removed = 0;
	FILE *file = fopen(json_path.c_str(), "rb");
	if (!file)
	{
		*error = "can't open " + json_path;
		return false;
	}
	std::string text;
	char buffer[65536];
	size_t got;
	while ((got = fread(buffer, 1, sizeof(buffer), file)) > 0)
		text.append(buffer, got);
	fclose(file);

	json_t root;
	if (!Json_Parse(text.data(), text.size(), &root, error))
		return false;
	for (auto &[key, value] : root.members)
	{
		if (key != "phoneme_id_map" || value.type != JSON_OBJECT)
			continue;
		auto &phonemes = value.members;
		size_t before = phonemes.size();
		phonemes.erase(std::remove_if(phonemes.begin(), phonemes.end(),
						   [] (const std::pair<std::string, json_t> &entry)
						   { return Codepoints(entry.first) > 1; }),
			phonemes.end());
		*removed = (int)(before - phonemes.size());
	}
	if (!*removed)
		return true;
	std::string fixed = Json_Write(root);
	if (!File_WriteAtomic(json_path, [&] (FILE *out)
			{ fwrite(fixed.data(), 1, fixed.size(), out); }))
	{
		*error = "can't write " + json_path;
		return false;
	}
	return true;
}
