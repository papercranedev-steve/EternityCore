/*
 * PartyBot Commander layer 1 (eyes): what a damage dealer pulling an enemy off its holder costs,
 * and whether holding off pays (doc .kiro/docs/2026-12-02-leveling-ranged.md B).
 *
 * PullLoss(e, who, sec)  what `who` takes on top of the holder for `sec` once it has `e`
 *                        (Value::MoveLoss; an ally holder has no member facts: all its hits,
 *                        Value::HitLoss). Moved from ThreatBehavior (2026-12-02).
 * PullCost(e, who)       PullLoss over min(TANK_RECLAIM_SEC, the enemy's time to die): the tank
 *                        wins it back within that, an enemy about to die costs little.
 * HoldPays               holding off is worth it: PullCost > Value::LostAction(who, one tick),
 *                        starting on it (not yet hitting it) PullCost x ENTER_MARGIN > that tick.
 *                        The stop rule (ThreatBehavior::DamageNearAggro) and the brain's target
 *                        rule (DamageTargets::ThreatAllows) both, so the brain never takes a bot
 *                        off an enemy the stop rule lets it hit, and the margin keeps a bot that
 *                        started from being stopped at once. Before 2026-12-02 the target rule
 *                        was the threat room alone: a bot the stop rule let hit a caster enemy
 *                        (its spells hit the holder as hard) was given another target anyway.
 * Only once the threat room is short (ThreatRoom::Stop / Enter): the callers check that first.
 * Pure: WorldModel facts.
 */

#ifndef MANGOS_COMMANDER_AGGRO_VALUE_H
#define MANGOS_COMMANDER_AGGRO_VALUE_H

#include "Commander/Perception/WorldModel.h"

namespace Commander
{
namespace AggroValue
{
    // How long an enemy hits a damage dealer or healer who pulled it (user approved 2026-11-01).
    float const TANK_RECLAIM_SEC = 2.0f;
    // Starting on an enemy needs the pull to cost this much less than the stop rule allows.
    float const ENTER_MARGIN = 2.0f;

    float PullLoss(WorldModel const& world, EnemyFacts const& e, PartyMemberFacts const& who, float seconds);
    float PullCost(WorldModel const& world, EnemyFacts const& e, PartyMemberFacts const& who);
    // `starting`: the bot does not hit `e` yet (header). `avoidedOut` = PullCost, `lostOut` = the tick.
    bool HoldPays(WorldModel const& world, EnemyFacts const& e, PartyMemberFacts const& who, float tickSec,
                  bool starting, float* avoidedOut = nullptr, float* lostOut = nullptr);
}
}

#endif
