/*
 * PartyBot Commander layer 3 (cerebellum): carries out the wipe protection (TeamPlan::wipe,
 * Coordination/Situation/Crisis/WipeAssigner.h) while the lost fight goes on.
 *
 *   stone   the warlock bot uses its Soulstone (UseItem) on TeamPlan::wipe.stoneOn, Urgent,
 *           when in range and sight (else it fights on and tries again next tick).
 *   hider   not hidden yet: casts its Feign Death / Vanish, Urgent. Hidden (feigning death, or
 *           stealthed after Vanish): Override Hold, nothing else (no target, no heal, no
 *           movement) until the fight is over. A feigning bot does not reach the arbiter anyway
 *           (PartyBotAI::UpdateAI: it cannot react); it gets up by itself once no enemy is near.
 *           After the fight (WipePlan::aftermath, only hiders stand): still Hold while hidden,
 *           not hidden: its Stealth again when it can (Urgent), else nothing.
 */

#ifndef MANGOS_COMMANDER_WIPE_BEHAVIOR_H
#define MANGOS_COMMANDER_WIPE_BEHAVIOR_H

#include "Commander/Behaviors/IBehavior.h"

namespace Commander
{
    class WipeBehavior : public IBehavior
    {
    public:
        static constexpr float URGENT_SCORE = 50.0f;

        char const* GetId() const override { return "wipe"; }
        bool AppliesTo(TeamBotAI const* bot) const override;
        // Takeover::Stealth for a hider: Vanish ends the bot's combat and victim, and the rogue
        // rotation's out-of-combat step cancelled the Stealth it gives the same tick
        // (ClassRotation::DropUnwantedStealth, gordok-20261129-182718).
        bool TakesOver(Takeover what, TeamBotAI const* bot, WorldModel const& world, TeamPlan const& plan) const override;
        void Propose(TeamBotAI const* bot, WorldModel const& world,
                     TeamPlan const& plan, std::vector<Proposal>& out) const override;
    };
}

#endif
