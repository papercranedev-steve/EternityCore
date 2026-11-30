/*
 * PartyBot Commander layer 1 (eyes): the periodic heals (HoTs) on a unit, anyone's, and how much
 * of its missing health they still fill (user 2026-11-30: a priest out of combat put Renew on
 * itself and then read a Heal for the same gap, the Renew's ticks never counted).
 *
 * Every SPELL_AURA_PERIODIC_HEAL aura counts: Renew, Rejuvenation, Regrowth's HoT, a healer's
 * HoT on a raid member, whoever cast it, so any number of healers adds up by itself.
 *
 *   On       the HoTs on the unit now, from its auras (live, not the snapshot: a HoT cast a moment
 *            ago is in it)
 *   Surplus  the health the HoTs still give beyond the damage the unit takes while they last:
 *            what they fill of its gap. 0 when the damage eats them.
 */

#ifndef MANGOS_COMMANDER_HOT_COVER_H
#define MANGOS_COMMANDER_HOT_COVER_H

#include "Common.h"
#include "Commander/Perception/WorldModel.h"
#include <vector>

class Unit;

namespace Commander
{
namespace HotCover
{
    std::vector<PartyHot> On(Unit const* unit);

    // `takenDps`: the damage per second the unit takes (Value::TakenDps), 0 out of combat.
    float Surplus(std::vector<PartyHot> const& hots, float takenDps);
}
}

#endif
