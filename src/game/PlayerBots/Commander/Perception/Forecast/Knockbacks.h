/*
 * PartyBot Commander layer 1 (eyes): how often the enemies on a member knock it back (tank
 * knockback, doc .kiro/docs/2026-11-14-tank-fight-spot.md 18; user 2026-11-29: the tank first,
 * trash too, no casting around a coming knockback yet).
 *
 * The spells: SpellTags::KnockbackOf on the profile's spells (Tags TAG_KNOCKBACK; not the
 * on-hit procs). Who takes it:
 *   cast on the victim (castTarget TARGET_T_HOSTILE, unknown 0xFF for EventAI, the provided
 *   target) or an area around the caster (SpellTags::Knockback::area): the holder in melee,
 *   every time;
 *   at a random member of the threat list (TARGET_T_HOSTILE_RANDOM, _NEAREST): 1 / the alive
 *   members;
 *   at the others (second aggro, not the top, the last, the farthest): not counted.
 * A member in the melee beside the victim (Beside): the area and random ones only.
 * How many in `horizonSec`: not cast yet (EnemyFacts::LastCastStartMs; before the pull never)
 * the first in the middle of its initial delay, then one per middle of its repeat delay; cast
 * already, one per middle of its repeat delay from the last; no repeat delay: once a fight.
 * Expected values (fractions), not a timeline: the fight spot weighs where the tank lands.
 *
 * Pure: WorldModel facts and the static profile.
 */

#ifndef MANGOS_COMMANDER_KNOCKBACKS_H
#define MANGOS_COMMANDER_KNOCKBACKS_H

#include "Commander/Perception/WorldModel.h"
#include "Commander/Perception/Profiles/SpellTags.h"
#include <vector>

namespace Commander
{
namespace Knockbacks
{
    struct Expected
    {
        float count = 0.0f;             // knockbacks on the holder in the horizon
        SpellTags::Knockback strongest; // the farthest of them (the flight the fight spot judges)
        uint32 spellId = 0;
        // Where they come from (Unit::KnockBackFrom: away from the caster): the caster with the
        // most of them; before the pull the mean of the pull's knockback creatures.
        Position3 from;
        bool Any() const { return count > 0.0f; }
    };

    // The enemies on `holder` now (its victim, acting, not controlled).
    Expected OnHolder(WorldModel const& world, PartyMemberFacts const& holder, float horizonSec);

    // The creatures of a planned pull (WorldModel::packs by guid), none of them cast yet.
    Expected OfPull(WorldModel const& world, std::vector<ObjectGuid> const& creatures, float horizonSec);

    // `enemy`'s on a member in its melee reach (user 2026-11-29: the melee pick behind or a side
    // by it). Its victim: as OnHolder; anyone else: only the area ones (every time) and the
    // random ones (1 / the alive members), not those cast on the victim.
    Expected Beside(WorldModel const& world, EnemyFacts const& enemy, PartyMemberFacts const& member, float horizonSec);
}
}

#endif
