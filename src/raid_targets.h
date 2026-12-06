// raid_targets.h -- the known raid targets (see raid_targets.cpp).

#pragma once

#include <string>

struct raid_target_t
{
	const char *expansion = nullptr;  // short name: Classic, Kunark, Velious, Luclin, PoP, LoY, LDoN, GoD, OoW, DoN, SoD
	const char *zone = nullptr;
	const char *name = nullptr;
};

// the raid target with this name (case and ' vs ` ignored), or nullptr
const raid_target_t *RaidTarget_Find (const std::string &name);
int RaidTarget_Count ();
