/*
 * PartyBot Commander layer 1 (eyes): what a healer or a ranged damage dealer loses standing at
 * a cell, and its best cell around a pile (tank fight spot doc
 * .kiro/docs/2026-11-14-tank-fight-spot.md 3.6, step 6). The healer's terms were
 * HealerStanceBehavior's (StayLoss, Weights, 2026-11-11 spot scoring step 3); the stance
 * modules and the fight spot ("how well the party can stand around S") use the same ones.
 *
 * Healer at p, anchor A (the tank):
 *   shares  every other living member but A: its share of Value::TakenDps (even when nobody
 *           takes damage);
 *   stay    sum over them of share x SpotCost::TargetReach(p -> member, HEAL_RANGE, in sight by
 *           PositionField::SeesEstimate (since 2026-11-15), walk at speed / HEALER_PATH_FACTOR,
 *           horizon) + Exposure::LossAt(enemies, p) + LockoutLoss(p, horizon);
 *   cell    walkFactor x SpotCost::Walk(grid walk x HEALER_PATH_FACTOR / speed) + stay;
 *           walkFactor IDLE_COST_FACTOR while nobody is injured (below INJURED_PCT).
 * Ranged at p: SpotCost::Walk(grid walk x RANGED_PATH_FACTOR / speed) + Exposure::LossAt +
 * LockoutLoss(p, RangedHorizonSec).
 * Best*: the lowest over the position field's cells (FieldSpots::Collect, `patrolBeforeSec`)
 * within HEALER_MAX_YD of A / RANGED_MAX_YD of the pile, out of the role's hazard areas; -1 =
 * none. No line of sight or path check (the stance modules do those on their choice).
 *
 * Lasting aura (user 2026-11-29, Baron Rivendare's Unholy Aura: 30 yd around him every 2 s,
 * boss doc 2.4): the fixed ranges above are within any such aura, so the healers and ranged
 * never got out of it. While a Pulse zone around an enemy (it moves with the enemy) dangerous
 * to the role is at least as wide as the role's cell limit (LastingAura), the member stands as
 * far as its real range allows: HealRange = PartyMemberFacts::healRangeYd (centre to the one
 * healed; the server allows its combat distance + leeway, ~4 yd more), HealerMaxYd that -
 * WIDE_CELL_SLACK_YD; CastRange = attackRangeYd (to the victim's edge), RangedMaxYd that -
 * WIDE_CELL_SLACK_YD. Never below the fixed ones. Other fights are unchanged.
 * A 30 yd caster still gets no cell out of a 30 yd aura (cells up to ~31 yd from its centre).
 * The same while an enemy's interrupt at a random member reaches that far (LockoutCovers,
 * tortheldrin-20261129-194859: Counterspell 30 yd, the priest stood 23 yd from the prince):
 * the cells out of it are then priced against the rest by LockoutLoss, not required.
 * Pure (facts).
 */

#ifndef MANGOS_COMMANDER_STAND_LOSS_H
#define MANGOS_COMMANDER_STAND_LOSS_H

#include "Commander/Perception/WorldModel.h"
#include "Commander/Perception/Spatial/HazardZones.h"
#include <utility>
#include <vector>

namespace Commander
{
namespace StandLoss
{
    float const HEAL_RANGE = 28.0f;
    float const HEALER_MAX_YD = 24.0f;
    float const HEALER_PATH_FACTOR = 1.2f;
    float const IDLE_COST_FACTOR = 0.25f;
    float const INJURED_PCT = 80.0f;
    float const HORIZON_SEC = 8.0f;
    float const RANGED_MAX_YD = 26.0f;
    float const RANGED_PATH_FACTOR = 1.2f;
    // Ranged: the victim's edge within this (spells and wands reach 30).
    float const RANGED_CAST_RANGE = 29.0f;
    float const WIDE_CELL_SLACK_YD = 2.0f;

    // `z` is a lasting aura (header) dangerous to `roleBit` (HAZARD_HEALER / HAZARD_RANGED);
    // one of `zones` is.
    bool IsLastingAura(HazardZone const& z, uint8 roleBit);
    // A cell for a member of `roleBit` must be this much farther than a lasting aura's radius
    // (the zone's radius has RADIUS_MARGIN already): the pile shifts a little while it is
    // fought, and an edge cell is in again (rivendare-20261129-131621: the only cells out of
    // the aura were 31-32 yd away on the north wall, the fight spot counted them as room).
    float const LASTING_AURA_CLEAR_YD = 1.5f;
    // `p` is no place for `roleBit`: inside a zone dangerous to it (HazardZones::IsInside), or
    // within LASTING_AURA_CLEAR_YD outside a lasting aura.
    bool Blocked(std::vector<HazardZone> const& zones, uint8 roleBit, Position3 const& p);
    bool LastingAura(std::vector<HazardZone> const& zones, uint8 roleBit);
    float HealRange(WorldModel const& world, PartyMemberFacts const& healer);
    float HealerMaxYd(WorldModel const& world, PartyMemberFacts const& healer);
    float CastRange(WorldModel const& world, PartyMemberFacts const& ranged);
    float RangedMaxYd(WorldModel const& world, PartyMemberFacts const& ranged);

    // Ranged with the healer (user 2026-11-29, rivendare-20261129-151545: out of Unholy Aura the
    // mage stood 36 yd from the priest, the skeletons that ran at the priest cost it a 4 s walk
    // before its area spell). While a lasting aura dangerous to ranged is up, a ranged member
    // pays for every cell the walk from there to within GUARD_YD of the healer (adds the aura
    // keeps off the pile go for whoever heals, or stand where the ranged and healers stand):
    // SpotCost::Walk(GuardWalkYd x RANGED_PATH_FACTOR / speed). GUARD_YD: an Arcane Explosion
    // or Frost Nova (10 yd) around the healer reaches what hits it. No aura, no healer: 0.
    float const GUARD_YD = 8.0f;
    // The healer `ranged` stands with: the living member nearest to it that heals the team
    // (PartyMemberFacts::HealsTeam), not itself; null while no lasting aura dangerous to
    // ranged is up, or none.
    PartyMemberFacts const* GuardedHealer(WorldModel const& world, PartyMemberFacts const& ranged);
    // Yards from `p` to within GUARD_YD of `healer` (0 inside).
    float GuardWalkYd(PartyMemberFacts const& healer, Position3 const& p);

    // A chained melee hit (EnemyFacts::meleeChainYd, Cleave) lands on whoever stands within its
    // reach of the victim, edge to edge; centre to centre this much more (both bounding radii
    // and a margin: hit up to 5.5 yd from the tank's centre, never from 5.8, 11 Rivendare fights).
    float const CHAIN_REACH_PAD_YD = 1.0f;
    // Points `member` loses standing at `p` for `horizonSec` to the chained melee hits of the
    // acting enemies whose victim is another member within meleeChainYd + CHAIN_REACH_PAD_YD
    // of `p` (2D): hits = horizon / meleeChainEverySec, SpellProfiles::Estimate before armor,
    // every hit counted (the server takes the nearest first, up to its target count); plus
    // Value::DeathPenalty when they reach its health. 0 = out of every such reach.
    float ChainLoss(WorldModel const& world, PartyMemberFacts const& member, Position3 const& p, float horizonSec);

    // An enemy's interrupt aimed at a random member (tortheldrin-20261129-194859: Counterspell
    // locked the priest's Holy for 15 s, nobody was healed meanwhile). A spell of an acting,
    // uncontrolled, unsilenced enemy's profile with a school lockout (SpellTags::LockoutMs), a
    // spread cast target (random, random not top, second, last, farthest; a sheet row of the
    // spell wins over its spell list row: a C++ script ignores the list) and its health
    // condition met reaches `p` within its range + the enemy's bounding radius +
    // LOCKOUT_REACH_PAD_YD (2D). Points `member` (a mana user) loses standing there for
    // `horizonSec`: chance it comes in the horizon (horizon / mean repeat delay, at most 1) /
    // mana users it can pick (`member` and the others within that reach; the victim not for
    // random-not-top) x Value::LostAction(member, lockout, at most the fight left). The whole
    // action counts as lost (a priest's heals are all Holy; a mage switching school is not
    // modelled). 0 out of every such reach.
    float const LOCKOUT_REACH_PAD_YD = 2.0f;
    float LockoutLoss(WorldModel const& world, PartyMemberFacts const& member, Position3 const& p, float horizonSec);
    // Such an interrupt reaches at least `limitYd` from its enemy (`member` a mana user): the
    // fixed cell limits (HEALER_MAX_YD, RANGED_MAX_YD) cannot get out of it, the member stands
    // as far as its real range allows, as for a lasting aura (header).
    bool LockoutCovers(WorldModel const& world, PartyMemberFacts const& member, float limitYd);
    // The ranged's stay horizon for LockoutLoss: HORIZON_SEC, at most the fight left (at least 1 s),
    // as the healer's HealerWeights::horizon.
    float RangedHorizonSec(WorldModel const& world);

    // The caster of a planned interrupt duty of a member (user 2026-11-30: the primary stood
    // too far to stop the cast once it came): its position, the interrupt's reach (yards,
    // 2D), how long the cast runs once it starts and what stopping it is worth.
    struct InterruptReach
    {
        Position3 at;
        float reachYd = 0.0f;
        float castSec = 0.0f;
        float points = 0.0f;
    };
    // Points `member` loses standing at `p`: 0 within reachYd; beyond it the walk in once the
    // cast starts (yards out / CastValues::RUN_YARDS_PER_SEC + INTERRUPT_REACTION_SEC, the
    // assigner's InterruptAssigner::REACTION_SEC; Value::LostAction, at most `points`), or
    // the whole `points` when that walk ends after the cast (castSec 0 = unknown: the walk).
    float const INTERRUPT_REACTION_SEC = 0.5f;
    float InterruptReachLoss(WorldModel const& world, PartyMemberFacts const& member, InterruptReach const& r, Position3 const& p);

    struct HealerWeights
    {
        float speed = 7.0f;
        float walkFactor = 1.0f;
        float horizon = 1.0f;
        std::vector<std::pair<PartyMemberFacts const*, float>> shares;
    };

    HealerWeights HealerWeightsOf(WorldModel const& world, PartyMemberFacts const& healer, ObjectGuid anchor,
                                  float speed, bool anyInjured);
    // Some living member below INJURED_PCT.
    bool AnyInjured(WorldModel const& world);
    float HealerStay(WorldModel const& world, PartyMemberFacts const& healer, HealerWeights const& w,
                     std::vector<EnemyFacts const*> const& enemies, Position3 const& p);

    // `zones`: the hazard zones the cells must be out of (the fight spot moves the ones that
    // follow the pile, FightSpot.cpp).
    float BestHealerSpot(WorldModel const& world, PartyMemberFacts const& healer, ObjectGuid anchor,
                         Position3 const& anchorAt, std::vector<EnemyFacts const*> const& enemies,
                         float patrolBeforeSec, std::vector<HazardZone> const& zones);
    float BestRangedSpot(WorldModel const& world, PartyMemberFacts const& ranged, Position3 const& pileAt,
                         std::vector<EnemyFacts const*> const& enemies, float patrolBeforeSec,
                         std::vector<HazardZone> const& zones);
}
}

#endif
