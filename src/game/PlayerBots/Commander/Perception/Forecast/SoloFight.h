/*
 * PartyBot Commander layer 1 (eyes): would a member win a fight with an enemy alone, the enemy
 * hitting it the whole time (user 2026-12-02, doc .kiro/docs/2026-12-02-leveling-ranged.md S)?
 * "If it needs no tank: one standing there kills it, its own shields counted."
 *
 *   kill     the member's own damage only (nobody else's, other duties may fail):
 *            PartyMemberFacts::soloDps, x PUSHBACK_FACTOR for a cast-time filler (hits push the
 *            cast back), while its mana lasts (mana / fillerManaPerSec), then freeDps (wand,
 *            melee). killSec = seconds until that reaches the enemy's health.
 *   survive  its health + the absorbs up (PartyMemberFacts::absorb) + its own ready shields and
 *            heals not up yet (SelfShieldFacts, SurvivalAbility Absorb / Heal / ExtraHealth it can
 *            put on itself, once each), against everything hitting it now plus this enemy
 *            (Value::IncomingOn, Value::HitDps after armor). No heals of others.
 *   wins     survive >= killSec x margin. Not a boss, the enemy acting, the member alive and
 *            able to act with a damage estimate (players' soloDps is 0: never).
 * Margins: ENTER_MARGIN to start on it, KEEP_MARGIN to go on (the verdict does not flip while
 * both lose health at a like pace).
 * Readers: DamageTargets::ThreatAllows and ThreatBehavior::DamageNearAggro (no threat rule for
 * an enemy the bot wins alone), RescueAssigner (no rescue of a bot that wins it alone), the
 * pull's ranged opener (PullBehavior: the tank does not charge it) and the ranged stance before
 * the fight (OfAll: the planned pull's aggro range does not count for a bot that wins it alone).
 * Pure: WorldModel facts.
 */

#ifndef MANGOS_COMMANDER_SOLO_FIGHT_H
#define MANGOS_COMMANDER_SOLO_FIGHT_H

#include "Commander/Perception/WorldModel.h"

namespace Commander
{
namespace SoloFight
{
    // Untested guesses.
    float const PUSHBACK_FACTOR = 0.8f;
    float const ENTER_MARGIN = 1.5f;
    float const KEEP_MARGIN = 1.2f;

    struct Result
    {
        float killSec = 0.0f;       // 0 = it deals no damage
        float surviveSec = 0.0f;
        bool wins = false;
    };

    Result Of(WorldModel const& world, PartyMemberFacts const& member, EnemyFacts const& enemy, float margin);
    bool Wins(WorldModel const& world, PartyMemberFacts const& member, EnemyFacts const& enemy, float margin);

    // The same against several enemies at once, fighting or not yet (a planned pull's
    // PullPlan::expected): all of them hit it the whole time (their health summed, their hits
    // summed; a creature not fighting yet by its PackCreature estimate, physical melee after
    // MeleeTaken, plus its ranged spell). Not when one of them is a boss or is not known.
    Result OfAll(WorldModel const& world, PartyMemberFacts const& member, std::vector<ObjectGuid> const& enemies,
                 float margin);
}
}

#endif
