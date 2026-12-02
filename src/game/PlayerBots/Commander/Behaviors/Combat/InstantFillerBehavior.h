/*
 * PartyBot Commander layer 3 (cerebellum): an instant damage spell when the cast-time filler
 * cannot do anything ("instantfiller" module, user 2026-12-02, doc
 * .kiro/docs/2026-12-02-leveling-ranged.md D: in the open world the mage walked and waited
 * through whole fights without a cast). Bots whose kit has ClassKit::InstantFiller (mage: Fire
 * Blast).
 *
 * Every tick while the party fights and the bot is free, on its victim (an enemy of the fight,
 * acting, not one it fights only for an ally), when either
 *   walking   a walk of a module is under way (TeamBotAI::IsMovementHeld and moving): the
 *             filler would stop it, the instant goes with it (Arbiter "Two channels");
 *   too late  its filler would land after the others killed it (FinishForecast::Finished with
 *             FinishForecast::FillerLandMs; Constraints::WastedCast refuses it), the instant
 *             would not.
 * Not when: the area phase counts on the bot (TeamPlan::area: a caster, its prep, a
 * reservation, its own room: the global cooldown is Frost Nova's / the area spell's, strat-
 * 20261114-180150); an enemy hits the bot (the escape module's global cooldown); the hit would
 * pull the enemy off its holder (ThreatBehavior::DamageNearAggro); out of sight or not castable
 * (TeamBotAI::CanTryToCastSpell: range, cooldown, mana, the plan's constraints).
 * benefit = DamageSpellValue::Rate points (the damage landed less the mana), cost 0: the filler
 * could not be cast or would land on nothing. Tier Routine; KillShotBehavior's proposal of the
 * same spell is worth more when it kills.
 */

#ifndef MANGOS_COMMANDER_INSTANT_FILLER_BEHAVIOR_H
#define MANGOS_COMMANDER_INSTANT_FILLER_BEHAVIOR_H

#include "Commander/Behaviors/IBehavior.h"

namespace Commander
{
    class InstantFillerBehavior : public IBehavior
    {
    public:
        char const* GetId() const override { return "instantfiller"; }
        bool AppliesTo(TeamBotAI const* bot) const override;
        void Propose(TeamBotAI const* bot, WorldModel const& world,
                     TeamPlan const& plan, std::vector<Proposal>& out) const override;
    };
}

#endif
