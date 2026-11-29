/*
 * PartyBot Commander layer 3 (cerebellum): a cast that will land on a dead enemy is worth
 * nothing (user 2026-11-15). The cast in progress (a single target damage spell with a cast
 * time) is wasted when the others kill its target before it lands
 * (Perception/Forecast/FinishForecast.h, live: time since the refresh + cast left + flight).
 *
 *   ContinueValue     0 for such a cast (CurrentAction::keep: stopping it loses nothing), else
 *                     not this module's (-1).
 *   CastBreakBenefit  such a cast: the time left of it, which the bot would spend for nothing
 *                     (Value::LostAction). Then the arbiter acts at once: the enemy the brain
 *                     gave it instead (TargetDuty, DamageTargets "finishing"), else the
 *                     rotation on the same enemy, where Constraints::WastedCast refuses the cast
 *                     again: an Aimed Shot gives way to an Arcane Shot (auto shot goes on), a
 *                     Frostbolt with nothing else to do to waiting (mana kept), or a Fire
 *                     Blast when it kills (KillShotBehavior).
 * Starting such a cast is refused by Constraints::WastedCast. Proposes nothing.
 */

#ifndef MANGOS_COMMANDER_FINISH_CAST_BEHAVIOR_H
#define MANGOS_COMMANDER_FINISH_CAST_BEHAVIOR_H

#include "Commander/Behaviors/IBehavior.h"

namespace Commander
{
    class FinishCastBehavior : public IBehavior
    {
    public:
        char const* GetId() const override { return "finishcast"; }
        bool AppliesTo(TeamBotAI const* bot) const override;
        void Propose(TeamBotAI const* /*bot*/, WorldModel const& /*world*/,
                     TeamPlan const& /*plan*/, std::vector<Proposal>& /*out*/) const override {}
        float CastBreakBenefit(TeamBotAI const* bot, WorldModel const& world, TeamPlan const& plan,
                               uint32 castLeftMs, char const*& reason) const override;
        float ContinueValue(TeamBotAI const* bot, WorldModel const& world, TeamPlan const& plan,
                            SpellEntry const* spell, char const*& reason) const override;
    };
}

#endif
