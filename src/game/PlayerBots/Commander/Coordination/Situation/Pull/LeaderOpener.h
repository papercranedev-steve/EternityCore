/*
 * PartyBot Commander layer 2 (brain, situation): the player opens a fight with a cast
 * (user 2026-12-01: "玩家是法系在读条的时候，bot其实就可以上了").
 *
 * The eyes see his single target damage cast before it hits (PartyMemberFacts::pendingHit:
 * cast time running or the bolt in the air). Until it hits the creature is on nobody's threat
 * list, so before this the bots stood until the hit.
 *   - The creature is in a pull waiting for the party (PullPhase::WaitReady): PullAssigner sends
 *     the tank at once, whatever the readiness; a cancelled cast keeps the pull going.
 *   - No pull, or a waiting pull of other creatures (user 2026-12-02, fight-20261202-203455: he
 *     opened on the boar next to the planned one and nobody moved): his target becomes the
 *     pull now (PullPlanner::Plan, PlanFor::PlayerOpened: walked in on that creature, fought
 *     where it comes; it replaces the waiting pull, a clear plans its pack again after it). The
 *     tank charges or walks in during the cast; a cancelled cast keeps the pull going, as above.
 *     Needs the pull module and a bot main tank, once per cast target.
 *   - No pull could be planned and none was waiting: TeamPlan::leaderOpener names the creature
 *     and the tank and melee walk up to just outside its aggro range without attacking
 *     (LeaderOpenerBehavior). The hit starts the fight as usual and the plan ends. He cancels
 *     the cast (no cast any more, the creature still not ours): the plan ends with
 *     LeaderOpenerPlan::cancelledUntilMs, the walks stop and the bots follow him again.
 *     (Before 2026-12-02 this was all of it: a caster opens from about the aggro edge, so the
 *     tank hardly moved, fight-20261202-205119.)
 * Nothing while the party fights or a pull is under way (it owns the tank).
 *
 * Map thread (plans the pull); PartyCommander::Update after AutoClear.
 */

#ifndef MANGOS_COMMANDER_LEADER_OPENER_H
#define MANGOS_COMMANDER_LEADER_OPENER_H

#include "Common.h"

class TeamBotAI;

namespace Commander
{
    class PartyCommander;

    namespace LeaderOpener
    {
        // How long the walks up are stopped after a cancelled cast (a few bot ticks).
        uint32 const CANCEL_STOP_MS = 2000;

        void Step(TeamBotAI* bot, PartyCommander& commander, uint32 nowMs);
    }
}

#endif
