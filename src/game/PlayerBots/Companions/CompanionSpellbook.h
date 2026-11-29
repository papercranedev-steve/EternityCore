/*
 * Companions: the spellbook page of a companion's sheet (`.partybot companion <guid> spell`,
 * CompanionSheet.cpp; the addon's CompanionSpellbook.lua). What he knows, one entry per spell at
 * its highest rank, by spellbook tab, and the class trainer ranks of his level he has not learned
 * (online only: the trainer rules need the player object).
 *
 *   PBCMV;<guid>;T;<skill>;<name (server DBC)>      a class tab, in the talent trees' order
 *   PBCMV;<guid>;S;<tab skill, 0 = general>;<known spell, 0 = none>;<known rank>;
 *         <unlearned spell, 0 = none>;<its rank>;<its level>;<ranks unlearned>;<their cost, copper>
 *         one per spell, in the order of the level it starts at; the unlearned spell is the
 *         highest rank of his level he lacks
 */

#ifndef MANGOS_COMPANIONS_COMPANION_SPELLBOOK_H
#define MANGOS_COMPANIONS_COMPANION_SPELLBOOK_H

#include "Common.h"
#include <string>
#include <vector>

class Player;

namespace CompanionSpellbook
{
    // bot: the companion when online, nullptr to read him from the database
    void Lines(Player const* bot, uint32 guid, LocaleConstant locale, std::vector<std::string>& out);
}

#endif
