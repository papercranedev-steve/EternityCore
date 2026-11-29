/*
 * PartyBot Commander layer 1 (eyes): where a knockback puts a member standing at a spot (tank
 * knockback, doc .kiro/docs/2026-11-14-tank-fight-spot.md 18). The flight itself is the hands'
 * (Behaviors/Movement/Knockback: a ballistic arc every frame, a wall stops the horizontal part,
 * down on the ground or the water surface); its constants and LandingZ live here so the hands
 * and the estimate share them.
 *
 * Estimate(field, from, angle, speedXY, speedZ, halfHeight, budget): on the position field
 * (user 2026-11-13: spots are chosen on the field like every other movement):
 *   the flight on flat ground (FlatFlight: up and down again, 2 vz / g in the air, vxy times
 *   that far) walked along `angle` from `from` in STEP_YD steps;
 *   into a neighbour cell the field links (the navmesh walks there): on, at its height;
 *   across an edge it does not link (a wall, a rail, a drop): SightCache::Knock, the hands' own
 *   wall line `halfHeight` up (vmaps and dynamic objects): a wall stops it there
 *   (WALL_BACKOFF_YD short, it falls where it is); open, the ground beyond within
 *   MAX_GROUND_STEP_YD goes on; lower: over the edge (`ledge`), it comes down there, the rest
 *   of the flight on the lower ground is not followed (the field does not reach it), no ground
 *   at all: a drop into nothing;
 *   out of the field, or SightCache's budget spent: stops there (`unknown`).
 * Falls: from the top of the arc (FlatFlight::peakYd above the start) to the landing height;
 * FALL_DAMAGE_MIN_YD or more hurts (Player::HandleFall).
 *
 * Map thread of the party (SightCache's map queries); the field part is pure.
 */

#ifndef MANGOS_COMMANDER_KNOCKBACK_LANDING_H
#define MANGOS_COMMANDER_KNOCKBACK_LANDING_H

#include "Commander/Perception/WorldModel.h"

class Map;

namespace Commander
{
    class PositionField;

namespace KnockbackLanding
{
    constexpr float GRAVITY = 19.29110527f;
    constexpr float MIN_AIR_SEC = 0.1f;
    constexpr float MAX_AIR_SEC = 6.0f;
    constexpr float MAX_GROUND_STEP_YD = 3.0f;
    constexpr float WALL_BACKOFF_YD = 0.5f;
    constexpr float FALL_DAMAGE_MIN_YD = 14.57f;   // Player::HandleFall
    // Estimate's step along the flight.
    constexpr float STEP_YD = 0.5f;
    // A drop with no ground under it (into nothing): counted as this far down.
    constexpr float NO_GROUND_DROP_YD = 100.0f;

    // The height it comes down to at (x, y): the ground, or the water surface above it.
    float LandingZ(Map const* map, float x, float y, float searchFromZ);

    // Fall damage share of the maximum health for a fall of `fallYd` (Player::HandleFall without
    // Safe Fall and the server's fall rate), 0 below FALL_DAMAGE_MIN_YD.
    float FallDamageShare(float fallYd);

    struct Flat
    {
        float airSec = 0.0f;
        float yd = 0.0f;                // horizontal
        float peakYd = 0.0f;            // the top of the arc above the start
    };
    Flat FlatFlight(float speedXY, float speedZ);

    struct Landing
    {
        bool valid = false;             // `from` is on the field
        Position3 at;                   // where it comes down
        float flownYd = 0.0f;           // horizontal
        float fallYd = 0.0f;            // from the top of the arc to `at` (fall damage)
        bool wall = false;              // a wall stopped it
        bool ledge = false;             // over an edge the field does not walk: it comes down lower
        bool unknown = false;           // left the field, or the budget ran out: it stops here
        uint64 idle = 0;                // FieldCell::idle of the cells it passed and came down in
    };

    // Each edge not known yet costs one of `budget` (SightCache::Knock).
    Landing Estimate(PositionField const& field, Position3 const& from, float angle, float speedXY, float speedZ,
                     float halfHeight, uint32& budget);
}
}

#endif
