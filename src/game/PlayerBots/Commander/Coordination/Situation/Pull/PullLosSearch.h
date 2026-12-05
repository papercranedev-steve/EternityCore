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
        // crowd controlled, is hit by someone other than the tank: a recent direct hit
        // (EnemyFacts::dealtBy), a periodic effect (partyDots) or a cast on its way
        // (PartyMemberFacts::pendingHit), the player's or a bot's (in combat bots are not held,
        // one that wins alone has no threat rule: SoloFight.h). Bringing it back or hiding from
        // it then gains nothing: the tank out of melee adds no threat, it stays and turns to
        // the hitter (fight-20261205-141349: the priest's Smite while the tank walked back).
        // `hitter` says who. A melee enemy hit on its way still comes (to the hitter, who
        // stands at the fight spot): not counted.
        bool StandBackHitByOthers(WorldModel const& world, PullPlan const& pull, ObjectGuid& hitter);
    }
}

#endif
