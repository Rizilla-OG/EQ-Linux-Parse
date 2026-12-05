// fight_io.h -- fights to and from text, for the per-day history files.
//
// One fight is a block of tab separated lines:
//   F  start  end  killed  name
//   P  name  is_npc  first  last  <the combatant's numbers ...>
//   D  name  ability  total  count  crits  max      (damage_by; newer files: ability is "name|kind")
//   H  name  ability  total  count  crits  max      (heals_by)
//   E                                                (end of fight)
// Names never hold tabs, so no escaping is needed. A block cut short by a
// crash is skipped on reading; the fights around it still read.

#pragma once

#include "fight.h"

#include <cstdio>

void	Fight_Write (FILE *file, const fight_t &fight);

// reads the next fight; false at end of file (or a damaged block)
bool	Fight_Read (FILE *file, fight_t *fight);
