/*
 * PartyBot Commander layer 2 (brain), situation: the player moves on, the party runs with him
 * (user 2026-12-02, move-on doc .kiro/docs/2026-12-02-move-on.md). In the open world a fight a
 * bot pulled on the way, or a creature that came at the player while he passed, kept the bots
 * standing there until it was over, and the player had to come back and fight it.
 *
 * Open world only (creatures in dungeons never give up), with a player in the team, while the
 * party fights a fight the leader did not start himself (LeaderActivityFacts::engaged: those
 * keep the old rules, RunAwayAssigner):
 *   leave     LeaderLeaveFacts::leaving for LEAVE_MS (+ CANCEL_EXTRA_MS per run he called off
 *             this fight, so a player who goes back and forth does not make the bots flip).
 *   finish    the enemies' health at the party's measured damage dies within FINISH_SEC: the
 *             bots finish it (it is over before a run would be), for at most FINISH_SEC +
 *             FINISH_SLACK_MS, then they run anyway. Not measured yet: run.
 *   run       a retreat with the leader (RetreatPlan::withLeader): RetreatPlanner::Step starts
 *             it (refused for a creature that never gives up the chase: they fight on).
 *   call off  while it runs: he fights (LeaderLeaveFacts::fights) or turns back
 *             (turnedBack): the retreat ends, the bots fight again.
 * A retreat of ours that times out (RetreatAssigner::TIMEOUT_MS) is not asked for again this
 * fight. Pure.
 */

#ifndef MANGOS_COMMANDER_MOVE_ON_ASSIGNER_H
#define MANGOS_COMMANDER_MOVE_ON_ASSIGNER_H

#include "Commander/Coordination/IAssigner.h"

namespace Commander
{
    class MoveOnAssigner : public IAssigner
    {
    public:
        static constexpr uint32 LEAVE_MS = 2000;
        static constexpr uint32 CANCEL_EXTRA_MS = 2000;
        static constexpr float FINISH_SEC = 3.0f;
        static constexpr uint32 FINISH_SLACK_MS = 1000;
        static constexpr uint32 RETRY_MS = 5000;     // after a request that could not start

        char const* GetId() const override { return "moveon"; }
        void Assign(WorldModel const& world, TeamPlan& plan) const override;
        void Clear(TeamPlan& plan) const override;
    };
}

#endif
