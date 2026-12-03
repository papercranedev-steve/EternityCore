/*
 * PartyBot Commander layer 2 (brain), situation: a ranged damage dealer bot opens a pull from
 * range instead of the tank (user 2026-12-02, doc .kiro/docs/2026-12-02-leveling-ranged.md E:
 * levelling in the open world the mage stood behind the tank, waited for its threat, and the
 * enemy died before its first cast). PullPlanner::Plan asks it; PullPlan::opener.
 *
 * Fits: the open world (WorldModel::mapKind; a dungeon pack all running at the caster is the
 * tank's), at most MAX_ENEMIES expected, none elite, and the pull itself a plain one: not the
 * player's own opening (PlanFor::PlayerOpened), no ambush, no bring back, no corner, no sealed
 * room or boss layout (the planner checks those, they are its own choices).
 * Who: a bot, not the tank, not a pet, able to act, role ranged damage, its main attack reaching
 * MIN_RANGE_YD or more (PartyMemberFacts::attackRangeYd), a damage estimate (soloDps) and at
 * least MIN_MANA_PCT mana (a mana user); the one with the most soloDps.
 * What then (PullBehavior): the opener takes its place for the planned fight (the ranged stance,
 * PullPlan::PullFightSpot) and attacks once the target is in its filler's range and sight, after
 * the tank, walking in to the target, is no more than TANK_NEAR_YD farther from it than the
 * opener. The tank walks in as for its own pull and meets the enemy on its way (user 2026-12-03:
 * waiting next to the opener took the fight to the caster, and the tank ran back and forth
 * when the player opened instead); it charges the enemy running at someone else
 * (ClassKit::OpenerCharge) unless that member wins it alone (SoloFight.h: the tank need not
 * take it, RescueAssigner leaves it too). Not opened within PullAssigner::OPENER_FALLBACK_MS:
 * the opener is dropped, the tank's walk-in opens.
 * Pure: WorldModel facts.
 */

#ifndef MANGOS_COMMANDER_RANGED_OPENER_H
#define MANGOS_COMMANDER_RANGED_OPENER_H

#include "Commander/Perception/WorldModel.h"
#include <vector>

namespace Commander
{
namespace RangedOpener
{
    uint32 const MAX_ENEMIES = 2;
    float const MIN_RANGE_YD = 20.0f;
    float const MIN_MANA_PCT = 30.0f;
    // The opener waits until the tank is at most this much farther from the target than itself.
    float const TANK_NEAR_YD = 15.0f;

    // The pull of `expected` (`elites` of them elite) may be opened from range (header "Fits",
    // the world's part).
    bool Fits(WorldModel const& world, std::vector<ObjectGuid> const& expected, uint32 elites);
    // The bot that opens it (header "Who"), or null.
    PartyMemberFacts const* Choose(WorldModel const& world, ObjectGuid tank);
}
}

#endif
