/*
 * PartyBot Commander layer 1 (eyes): can a melee or tank bot walk to an enemy without pulling
 * another pack, along the path it would really walk (WorldModel::routes).
 *
 * Before 2026-11-07 the brain only drew a straight line (RouteRisk::CrossesIdle): a walk the
 * navmesh takes around a pack was refused, and a straight line clear of packs whose real path
 * passes one was allowed. With JOIN_FIGHT_YD at 100 yd far melee bots more often stood still
 * (movement handoff doc, section 3).
 *
 * Pairs: every alive melee damage or tank bot with every enemy of WorldModel::enemies and
 * ::targeted within RANGE_YD, farther than REACH_YD from its edge (in reach nothing is walked).
 * A route is safe when SafeRoute::PathIsSafe passes (path found and reaching the enemy, every
 * sample outside every idle creature's aggro range + margin, wander circles included). The
 * enemy and the creatures of its pack are left out: they come anyway (an enemy the player just
 * attacked is still idle). Idle creatures are scanned once per bot around it, out to the
 * farthest enemy checked + SCAN_EXTRA_YD.
 * Detour (since 2026-11-29, wyrmthalak-20261129-213019): no cap on the path against the
 * straight line. The old 3x cap kept the path inside that scan; it also refused the only way
 * back: a rogue knocked off Wyrmthalak's platform had an 82 yd ramp walk for 19 yd straight
 * and stood 10 s below. A path the scan does not hold (IdleCreatures::Covers) is checked again
 * with a scan as wide as the path needs (SafeRoute::ScanRadiusFor), up to MAX_SCAN_YD; longer
 * is not safe ("too long to check"). Whether a long walk is worth it is the brain's: the walk
 * is priced by its path length (RouteFact::pathYd, RouteRisk::WalkYd, SwitchCost).
 * Known limit: patrols are not checked along the walk (only idle creatures where they are).
 * Ends inside a circle (since 2026-11-08, strat-20261108-232105: a fight held 20-30 yd from
 * other packs is inside their margin + wander circles, so no melee bot ever walked in): a
 * creature whose circle covers the bot's spot (it stands there, nothing came) or the spot of
 * an enemy fighting the party (the fight is there, nothing came) counts only at points closer
 * to its home than that end (SafeRoute::IdleCreatures::LeavingFrom / ArrivingAt). Not for an
 * enemy only targeted: it is not fighting at its spot yet.
 * Each check records why it is not safe (RouteFact::why / blocker, trace "route").
 * An enemy only targeted (not fighting yet): the walk to it is a pull, also checked by the pull
 * walk's rule (PullWalk.h: patrols left out, only until the pack's own aggro range, hard line;
 * RouteFact::pullBlocker), the one the pull planner chose by. The walk guard reads that; these
 * rules here stay for the walks of melee bots into a fight.
 * A walk an idle creature's margin blocks is checked again on the hard line
 * (SafeRoute::TIGHT_MARGIN, RouteFact::safeTight, since 2026-11-14): the brain takes it when no
 * other enemy is open to the bot (DamageTargets).
 *
 * Cost: one navmesh query per pair. Results are kept until the bot or the enemy moved
 * MOVED_YD or MAX_AGE_MS passed (idle creatures wander); at most MAX_CHECKS_PER_REFRESH new
 * queries per refresh, unchecked pairs first, nearest first. A pair over the budget keeps its
 * old result (still reported); a pair never checked is missing from WorldModel::routes (the
 * brain falls back to the straight line, RouteRisk::Blocked).
 *
 * Map thread (PartyCommander::Refresh, after the packs): reads creatures and pathfinds.
 */

#ifndef MANGOS_COMMANDER_MELEE_ROUTES_H
#define MANGOS_COMMANDER_MELEE_ROUTES_H

#include "Commander/Perception/WorldModel.h"
#include <vector>

class Map;

namespace Commander
{
    class MeleeRoutes
    {
    public:
        // Same as TargetRules.h JOIN_FIGHT_YD: no bot is sent farther.
        static constexpr float RANGE_YD = 100.0f;
        static constexpr float REACH_YD = 5.0f;         // DamageTargets / TankTargets MELEE_REACH
        static constexpr float MOVED_YD = 4.0f;
        static constexpr uint32 MAX_AGE_MS = 3000;
        static constexpr uint32 MAX_CHECKS_PER_REFRESH = 6;
        static constexpr float SCAN_EXTRA_YD = 30.0f;   // largest aggro range + margin, roughly
        static constexpr float MAX_SCAN_YD = 130.0f;

        // Fills world.routes. `map`: the map of the refreshing bot (pairs of bots on other maps
        // are not checked).
        void Annotate(Map* map, WorldModel& world, uint32 nowMs);

    private:
        struct Entry
        {
            RouteFact fact;
            Position3 from;
            Position3 to;
            uint32 atMs = 0;
        };
        std::vector<Entry> m_cache;
    };
}

#endif
