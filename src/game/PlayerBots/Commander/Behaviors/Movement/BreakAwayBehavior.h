/*
 * PartyBot Commander layer 3: the first moment of a run with the leader (RetreatPlan::withLeader,
 * MoveOnAssigner; user 2026-12-02, move-on doc .kiro/docs/2026-12-02-move-on.md): a bot an enemy
 * is chasing roots, stuns, slows or fears it as it turns to go.
 *
 * Why only then: an enemy gives up once nobody hit or controlled it for 12 s (RetreatPlanner.h).
 * The bot's last hit, when it stopped attacking, starts that timer anyway; a control within
 * OPENER_MS of the start costs about that much more. Later in the run every one restarts it.
 *
 * Per bot, while the run is younger than OPENER_MS, the bot can act and an enemy of ours with
 * the bot as victim is within CHASER_YD, not rooted, not controlled:
 *   holds   PartyMemberFacts::fleeStops with holdSec (Frost Nova, Hammer of Justice): best
 *   slows   fleeStops with slowPct (Hamstring, Piercing Howl, Concussive Shot, Frost Shock)
 *   fears   ControlAbility::fear (Psychic Scream, Intimidating Shout): last, a feared enemy may
 *           run into the next pack; not on an enemy the doctrine keeps from fear (STAMP_NO_MEZ)
 * Instant only (a cast keeps the bot standing), ready, the chaser not immune (ControlValue::Holds),
 * in range (an area one around the bot: the chaser within its radius). More chasers taken first.
 * Override tier above the Retreat action (it runs again in the same tick when the cast fails).
 */

#ifndef MANGOS_COMMANDER_BREAK_AWAY_BEHAVIOR_H
#define MANGOS_COMMANDER_BREAK_AWAY_BEHAVIOR_H

#include "Commander/Behaviors/IBehavior.h"

namespace Commander
{
    class BreakAwayBehavior : public IBehavior
    {
    public:
        static constexpr uint32 OPENER_MS = 1500;
        static constexpr float CHASER_YD = 30.0f;
        // Retreat action 1, its heals 2 (RetreatBehavior::HEAL_SCORE).
        static constexpr float BASE_SCORE = 1.5f;

        char const* GetId() const override { return "breakaway"; }
        bool AppliesTo(TeamBotAI const* bot) const override;
        void Propose(TeamBotAI const* bot, WorldModel const& world,
                     TeamPlan const& plan, std::vector<Proposal>& out) const override;
    };
}

#endif
