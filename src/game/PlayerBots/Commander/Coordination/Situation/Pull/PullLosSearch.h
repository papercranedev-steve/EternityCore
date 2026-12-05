/*
 * PartyBot Commander layer 2 (brain): line of sight pull and corner fights. The point search is
 * PullPlanner::SearchLosBreak (map thread, declared and described in PullPlanner.h, defined in
 * PullLosSearch.cpp); when the break ends is LosBreakOver below (pure, PullAssigner).
 * Split out of PullPlanner.cpp (todo item 14), behaviour unchanged.
 */

#ifndef MANGOS_COMMANDER_PULL_LOS_SEARCH_H
#define MANGOS_COMMANDER_PULL_LOS_SEARCH_H

#include "Commander/Coordination/TeamPlan.h"

namespace Commander
{
    namespace PullDetail
    {
        // The break ends when every caster came within PullAssigner::LOS_CASTER_ARRIVED of the
        // tank or cannot come (dead, out of the fight, crowd controlled), turned to someone
        // else, the fight is over, or after PullAssigner::LOS_BREAK_TIMEOUT_MS (`timedOut`).
        bool LosBreakOver(WorldModel const& world, PullPlan const& pull, Position3 const& tankAt, uint32 nowMs,
                          bool& timedOut);

        // Pure: a pulled enemy that stands back and casts (Tags::EngageOf), acting and not
        // crowd controlled, is on someone other than the tank and the ranged opener (its
        // victim, by threat). Bringing it back or hiding from it then gains nothing: it stands
        // and casts at that one, who is in its sight (fight-20261205-141349: the priest's Smite
        // while the tank walked back; fight-20261205-152300: the player opened). Judged by its
        // victim, not by who hits it (user 2026-12-05): a hit the tank's threat covers, an
        // interrupt, change nothing. `who` says who it is on. A melee enemy on someone else
        // still comes to the fight spot: not counted.
        bool StandBackOnOthers(WorldModel const& world, PullPlan const& pull, ObjectGuid& who);
    }
}

#endif
