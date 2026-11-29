/*
 * PartyBot Commander layer 3 (cerebellum): an instant hit on a cooldown kept for killing what is
 * almost dead ("killshot" module, user 2026-11-29: the mage's Fire Blast as the finish of a
 * fight and for fodder or a weak add with little health; gerstahn-20261129-220133: the mage
 * stopped a Frostbolt the others' damage made pointless and stood 2 s with Fire Blast ready).
 * Bots whose kit has ClassKit::KillShot.
 *
 * Every tick while the party fights and the bot is free (the arbiter does not run while it
 * casts: this is between its casts):
 *   candidates  the party's enemies (not the ones fighting an ally only: hitting those pulls
 *               them) the hit kills: its live health at most the spell's average direct damage
 *               (DamageSpells::EstimateDirect); in sight, castable (TeamBotAI::CanTryToCastSpell:
 *               range, cooldown, mana, the plan's constraints: a control kept, hold fire, a
 *               damage limit, neutrals).
 *   not when    the hit would pull it off its holder (ThreatBehavior::DamageNearAggro) and the
 *               kill is not sure (health above SURE_KILL_SHARE of the average: a low roll or a
 *               resist leaves it alive with the bot's threat on it).
 *   benefit     the damage landed, worth what the same damage of its filler is worth, less the
 *               mana (DamageSpellValue::Rate), plus what it would still do until it dies without
 *               the hit: its hits on its victim (Value::HitLoss) and the chase on a caster
 *               (Value::HarassLoss), over the seconds until the others and the bot's own filler
 *               kill it (DamageSpellValue::DeathMs, else EnemyTimeToDie, at most HORIZON_SEC)
 *   cost        LostAction(its busy time): the filler it does not cast meanwhile
 * The best benefit - cost wins; tier Routine (the rotation goes on otherwise).
 * Not cast by the rotation: on any other enemy it would spend the cooldown on what the filler
 * does anyway.
 */

#ifndef MANGOS_COMMANDER_KILL_SHOT_BEHAVIOR_H
#define MANGOS_COMMANDER_KILL_SHOT_BEHAVIOR_H

#include "Commander/Behaviors/IBehavior.h"

namespace Commander
{
    class KillShotBehavior : public IBehavior
    {
    public:
        // Untested guess: Fire Blast's lowest roll is about 0.85-0.9 of its average.
        static constexpr float SURE_KILL_SHARE = 0.85f;
        // How far ahead the hits it would still deal are counted.
        static constexpr float HORIZON_SEC = 30.0f;

        char const* GetId() const override { return "killshot"; }
        bool AppliesTo(TeamBotAI const* bot) const override;
        void Propose(TeamBotAI const* bot, WorldModel const& world,
                     TeamPlan const& plan, std::vector<Proposal>& out) const override;
    };
}

#endif
