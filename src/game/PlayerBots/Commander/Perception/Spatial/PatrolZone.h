/*
 * PartyBot Commander layer 1 (eyes): the one rule for "an idle patrol comes here" (user
 * 2026-11-11, doc .kiro/docs/2026-11-10-position-field.md 17). Every check on WorldModel::patrols
 * asks this: the position field's patrol layer, the patrol move and guard (PatrolAssigner,
 * PatrolPlanner), the route guard and its walk off (RouteGuard, OffRouteBehavior), following
 * (FollowSpot), the line of sight pull point (PullLosSearch), melee chase angles
 * (MeleeStanceBehavior), the area spell spot (AreaDamageBehavior) and waking a control
 * (ControlledEnd).
 *
 * Before, the field marked cells by their centre and subtracted the age of the tracks, the
 * others measured the exact point from track[0] (up to a second late) with their own filters
 * and margins: a melee spot near the edge of a zone could be "on the route" for one module and
 * "clear" for another, and the bot went back and forth.
 *
 * Rule:
 *   counts    an aggressive patrol (not neutral, not CREATURE_FLAG_EXTRA_NO_AGGRO, not tapped
 *             by someone else) with a predicted track (PatrolFacts::track);
 *   zone      its aggro reach (PatrolFacts::reach) + MARGIN around each track point, 3D, and
 *             like the proximity aggro (AggroRange.h) no more than CREATURE_Z_ATTACK_RANGE +
 *             HEIGHT_MARGIN above or below it unless it flies (user 2026-12-01,
 *             fight-20261201-225050: a Kobold Miner walking the Fargodeep Mine tunnel 14 yd
 *             under the hill counted as joining a fight on top; the tank backed 35 yd away);
 *             and in its line of sight from that track point (user 2026-12-02: no aggro
 *             through a wall): SightCache::Aggro from PatrolFacts::eyeHeight, kept per pair of
 *             cells. Only with a position field of this refresh (its `sight`); without one,
 *             or when the check is over its budget (Unknown), the point counts as seen (the
 *             safe side). The field's stamps use the builder's own budget, other readers
 *             SightCache::AGGRO_QUERY_BUDGET per build;
 *   where     the centre of the field cell of the point (PositionField::CELL_YD grid, also
 *             outside the field), at the cell's ground height when the field has it standable,
 *             else the point's height: every module asking about the same cell gets the same
 *             answer, and the field's FieldCell::patrolSec is this rule's value at that cell
 *             (a cache, read directly by FieldSpots);
 *   when      seconds from the world refresh (WorldModel::refreshedAtMs) to the first track
 *             point whose zone covers it; the tracks start at the pack refresh
 *             (packsRefreshedAtMs), so their age is subtracted; never below 0;
 *   comes     when >= 0 and when < withinSec (the caller's horizon: how long we stay).
 *
 * Not here (other questions, they read live creatures on the world thread): the pull's patrol
 * timing (PullPatrolCheck: joins the fight within max(PATROL_MIN_CLEARANCE, attack distance)
 * of the pull, with Reaches for the height), the shot and Sap spots (ShotSpot, SapSpot: own live tracks), a walk passing a
 * patrol where it stands now (RouteRisk).
 * Facts only, but for the line of sight through the field's SightCache (the map of the field's
 * build, map thread of the party).
 */

#ifndef MANGOS_COMMANDER_PATROL_ZONE_H
#define MANGOS_COMMANDER_PATROL_ZONE_H

#include "Commander/Perception/WorldModel.h"

namespace Commander
{
    class SightCache;

    namespace PatrolZone
    {
        // Half a track step at walking speed (~2.5 yd per PATROL_TRACK_STEP_SEC) plus the probe's
        // move to its cell centre (up to ~1.4 yd). Until 2026-12-02 5 yd: the zone was 5-6 yd
        // wider than the real aggro (user: "a bit far").
        float const MARGIN = 2.5f;
        // Track heights are interpolated between waypoints, the probe is a cell's ground.
        float const HEIGHT_MARGIN = 3.0f;

        bool Counts(PatrolFacts const& p);
        float Radius(PatrolFacts const& p);
        // The patrol at track point `point` is within `yd` of `at` (3D) and within its aggro
        // height (header: zone). `flies`: PackCreature::flies.
        bool Reaches(bool flies, Position3 const& point, Position3 const& at, float yd);
        // Seconds since the tracks were predicted, at the world refresh.
        float TrackAgeSec(WorldModel const& world);
        // The point the rule measures for `at` (header: where).
        Position3 Probe(WorldModel const& world, Position3 const& at);
        // Seconds from the refresh for track point `index` (header: when).
        float SecOf(PatrolFacts const& p, size_t index, float ageSec);
        // Where the patrol is `sec` seconds after the refresh (its last track point past the end).
        Position3 PositionAt(WorldModel const& world, PatrolFacts const& p, float sec);

        // When this patrol comes to `at`, -1 = not within its track (or it does not count).
        float ArriveSec(WorldModel const& world, PatrolFacts const& p, Position3 const& at);
        // The first patrol to come to `at`: when, -1 = none; `which` gets it when asked.
        float ArriveSec(WorldModel const& world, Position3 const& at, PatrolFacts const** which = nullptr);

        bool Comes(WorldModel const& world, PatrolFacts const& p, Position3 const& at, float withinSec);
        bool Comes(WorldModel const& world, Position3 const& at, float withinSec);

        // The sight part of the zone (header: zone): the patrol at track point `point` may see
        // `probe` (false only for a known No). With the caller's budget (the field builder),
        // or the cache's query budget.
        bool SeesProbe(SightCache& sight, PatrolFacts const& p, Position3 const& point, Position3 const& probe, uint32& budget);
        bool SeesProbe(SightCache& sight, PatrolFacts const& p, Position3 const& point, Position3 const& probe);

        // When the patrol itself (its track point, not its aggro zone) first gets within `yd`
        // of `at` (Reaches): the latest a control that must land outside that distance can wait
        // (battlefield groups doc .kiro/docs/2026-11-09-doctrine/2026-11-13-battlefield-groups.md
        // 7.1: `at` the fight spot, `yd` ControlValue::ClearOfPileYd). Seconds from the
        // refresh as in the rule above; `index` the track point; sec -1 = never on its track
        // (or it does not count). index 0: it is that close now.
        struct Approach
        {
            float sec = -1.0f;
            size_t index = 0;
            Position3 point;
        };
        Approach FirstWithin(WorldModel const& world, PatrolFacts const& p, Position3 const& at, float yd);
    }
}

#endif
