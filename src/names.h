// names.h -- telling players, pets and one-word mobs apart.
//
// A log line says only "Bronus hits Kebaner": either can be a player, a pet or
// a mob with a one-word name. Some lines settle it. Only players join raids
// and groups, show in /who, loot, eat and drink; only summoned pets cast the
// pets' own spells. What the log can't settle is fixed by hand (names.txt).
// The names themselves are kept with the fights (Fight_ProvePlayer,
// Fight_MarkPet, Fight_FixName in fight.h).

#pragma once

#include "fight.h"

#include <string>
#include <string_view>

// a line of /who, /who all or /who raid: "[60 Grandmaster (Monk)] Fennick (Iksar) <Guild>",
// " AFK [ANONYMOUS] Fennick". title: what's in the brackets
bool Names_WhoLine (std::string_view body, std::string *title, std::string *name);

// does this line (without its time) prove someone is a player? raid and group joins, leaves and leaders,
// /who, a guildmate's achievement, eating, drinking, looting, an invitation from them
bool Names_ProvesPlayer (std::string_view body, std::string *name);

// a spell only summoned pets cast: "Elemental Mastery Strike", "Specter Lifetap"
bool Names_IsPetSpell (std::string_view spell);

// names.txt: "name<TAB>player", "...pet" or "...mob" a line, for Fight_FixName
bool Names_LoadFixes (const char *path);
bool Names_SaveFixes (const char *path);
