/*
 * PartyBot Commander layer 1 (eyes): what being knocked back at a spot costs the member holding
 * the enemies, in points (tank knockback, doc .kiro/docs/2026-11-14-tank-fight-spot.md 18).
 * A wall behind the spot makes it about 0; that is the whole "back to the wall" (doc 10: no
 * wall rule of its own).
 *
 * At(context, spot, angle): the flight from `spot` along `angle` (KnockbackLanding::Estimate
 * with the strongest of Knockbacks::Expected), then
 *   per knockback (x Expected::count):
 *     back     Value::LostAction(holder, the way back / RETURN_YARDS_PER_SEC): it runs back or
 *              the pile runs to it, either way it does not hold or hit meanwhile. The way back:
 *              the flight's yards; over an edge (`ledge`) the grid walk from the holder's cell
 *              to the landing plus to the spot (PositionField::WalkYd, an upper bound), none
 *              over the field: LEDGE_SEC;
 *     hazard   SpotCost::Hazard of the zones dangerous to its role (Context::hazardRole; the
 *              tank's HAZARD_TANK: on the ground, at a cast's destination; a melee member's
 *              HAZARD_MELEE) at the landing, for the time back;
 *     fall     Value::Points of KnockbackLanding::FallDamageShare x its maximum health, + its
 *              death penalty when that reaches its health;
 *   once (x min(1, count)):
 *     idle     the idle creatures whose circles it flies through or lands in
 *              (Landing::idle; not those that cover the spot too, PositionField::ClearOfIdle)
 *              join with their packs (JoinRisk::Joiners): FightLoad with them arriving
 *              JOIN_ARRIVE_SEC in minus without (as the fight spot's flee term), kept per set.
 *   Before the fight the base fight is the pull's creatures (Context::pull).
 * The flight on the field only (KnockbackLanding.h); `unknown` counts as far as it got.
 *
 * Map thread of the party (SightCache's map queries through KnockbackLanding).
 */

#ifndef MANGOS_COMMANDER_KNOCKBACK_LOSS_H
#define MANGOS_COMMANDER_KNOCKBACK_LOSS_H

#include "Commander/Perception/WorldModel.h"
#include "Commander/Perception/Forecast/Knockbacks.h"
#include "Commander/Perception/Forecast/FightLoad.h"
#include "Commander/Perception/Spatial/HazardZones.h"
#include "Commander/Perception/Spatial/KnockbackLanding.h"
#include <map>
#include <vector>

namespace Commander
{
namespace KnockbackLoss
{
    // Run speed (7 yd/s): the holder runs back, or the pile runs to it.
    float const RETURN_YARDS_PER_SEC = 7.0f;
    // Over an edge with no walk back over the field (guess: the way round from below).
    float const LEDGE_SEC = 20.0f;
    // Landed among them: they come at once.
    float const JOIN_ARRIVE_SEC = 1.0f;
    // SightCache::Knock checks per context (the rest wait for the next refresh: kept per edge).
    uint32 const EDGE_BUDGET = 200;

    struct Context
    {
        WorldModel const* world = nullptr;
        PartyMemberFacts const* holder = nullptr;
        Knockbacks::Expected knocks;
        std::vector<ObjectGuid> pull;           // before the fight: the pull's creatures
        std::vector<HazardZone> zones;
        uint8 hazardRole = HAZARD_TANK;         // the zones that count at the landing
        uint32 budget = EDGE_BUDGET;
        // The idle term's fight, built on first use.
        bool baseBuilt = false;
        bool baseOk = false;
        FightLoad::Input base;
        float baseLoss = 0.0f;
        std::map<uint64, float> idlePoints;     // by Landing::idle mask (after ClearOfIdle)

        bool On() const { return world && holder && world->field && knocks.Any(); }
    };

    // In the fight: the enemies on `holder` over `horizonSec`.
    Context InFight(WorldModel const& world, PartyMemberFacts const& holder, float horizonSec);
    // Before the fight: the pull's creatures.
    Context BeforePull(WorldModel const& world, PartyMemberFacts const& holder,
                       std::vector<ObjectGuid> const& pull, float horizonSec);
    // A melee member in `enemy`'s reach (Knockbacks::Beside; the zones dangerous to melee).
    Context Beside(WorldModel const& world, PartyMemberFacts const& member, EnemyFacts const& enemy, float horizonSec);

    struct Result
    {
        float points = 0.0f;
        KnockbackLanding::Landing landing;
    };
    // `angle`: the way it flies (from the caster through the spot). 0 points when !c.On().
    Result At(Context& c, Position3 const& spot, float angle);

    // The way it flies from `caster` to a holder at `spot`.
    float AngleFrom(Position3 const& caster, Position3 const& spot);
}
}

#endif
