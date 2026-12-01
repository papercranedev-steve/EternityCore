/*
 * PartyBot Commander layer 3 (cerebellum): the tank and melee walk up while the player casts
 * his opener (TeamPlan::leaderOpener, Coordination/Situation/Pull/LeaderOpener.h; user
 * 2026-12-01).
 *
 * Out of combat, not resting: a MoveTo along the navmesh towards the creature that stops
 * before the first point an idle creature would attack from (Perception/Spatial/AdvanceRoute:
 * the opened one's aggro range, or another's on the way), at most MAX_WALK_YD. No attack: the
 * player's hit starts the fight. Standing there: the hold is renewed so the follow does not
 * take it back. A creature without an aggro range against it (neutral): up to MELEE_STAND_YD.
 * The walk is proposed again when its hold has less than RENEW_MS left (HOLD_MS each), so it
 * follows the creature and ends soon after the plan does.
 * The plan ended (hit, cancelled, a pull took over) and the walk is still this module's:
 * StopMove (Urgent, one tick: in a fight the melee stance chase must not wait for the hold).
 * Another module's walk is left alone.
 */

#ifndef MANGOS_COMMANDER_LEADER_OPENER_BEHAVIOR_H
#define MANGOS_COMMANDER_LEADER_OPENER_BEHAVIOR_H

#include "Commander/Behaviors/IBehavior.h"

namespace Commander
{
    class LeaderOpenerBehavior : public IBehavior
    {
    public:
        static constexpr float MAX_WALK_YD = 50.0f;
        static constexpr float MELEE_STAND_YD = 5.0f;
        static constexpr float ARRIVED_YD = 1.5f;
        static constexpr uint32 HOLD_MS = 1500;
        static constexpr uint32 RENEW_MS = 600;

        char const* GetId() const override { return "opener"; }
        bool AppliesTo(TeamBotAI const* bot) const override;
        void Propose(TeamBotAI const* bot, WorldModel const& world,
                     TeamPlan const& plan, std::vector<Proposal>& out) const override;
    };
}

#endif
