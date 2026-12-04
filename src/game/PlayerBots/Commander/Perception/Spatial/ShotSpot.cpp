#include "Commander/Perception/Spatial/ShotSpot.h"
#include "Commander/Perception/Spatial/AggroRange.h"
#include "Commander/Perception/Spatial/PatrolTracker.h"
// SafeRoute (walk checks against idle creatures) lives with the behaviours that use it most;
// it only reads facts, so the eye uses it too.
#include "Commander/Perception/Spatial/SafeRoute.h"
#include "Creature.h"
#include "Map.h"
#include "Player.h"
#include "GridNotifiers.h"
#include "GridNotifiersImpl.h"
#include "CellImpl.h"
#include <algorithm>
#include <cmath>
#include <list>

namespace Commander
{
namespace ShotSpot
{
    namespace
    {
        class IdleCheck
        {
        public:
            explicit IdleCheck(Unit const* who) : m_who(who) {}
            bool operator()(Creature* c) { return AggroRange::IsIdleAggressor(c, m_who); }

        private:
            Unit const* m_who;
        };

        // An idle creature as the spot check sees it: where it is, where it wanders around.
        struct Idle
        {
            Position3 pos;
            Position3 home;
            float reach = 0.0f;     // aggro range + AGGRO_MARGIN (AggroRange::Reach caps it for still ones and wanderers)
            AggroRange::Roam roam;  // where it may walk (a wanderer: AggroRange::RoamGap)
            bool flies = false;
        };

        float Distance3d(Position3 const& a, Position3 const& b)
        {
            float const dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
            return std::sqrt(dx * dx + dy * dy + dz * dz);
        }

        Position3 PositionOf(WorldObject const* obj)
        {
            Position3 p;
            p.x = obj->GetPositionX();
            p.y = obj->GetPositionY();
            p.z = obj->GetPositionZ();
            return p;
        }

        std::vector<Idle> ScanIdle(Creature const* center, Player* who, float radius,
                                   std::vector<ObjectGuid> const& ignore = std::vector<ObjectGuid>())
        {
            std::list<Creature*> found;
            IdleCheck check(who);
            MaNGOS::CreatureListSearcher<IdleCheck> searcher(found, check);
            Cell::VisitGridObjects(center, searcher, radius);

            std::vector<Idle> out;
            for (Creature* c : found)
            {
                if (std::find(ignore.begin(), ignore.end(), c->GetObjectGuid()) != ignore.end())
                    continue;
                Idle i;
                i.reach = AggroRange::Reach(c, who, AGGRO_MARGIN);
                if (i.reach <= 0.0f)
                    continue;
                i.pos = PositionOf(c);
                i.roam = AggroRange::RoamOf(c);
                i.home = i.roam.wander.home;
                i.flies = c->CanFly();
                out.push_back(i);
            }
            return out;
        }

        // How long a wanderer may walk while the shooter is there: the stand before the shot
        // and the shot's own time (AggroRange::ROAM_HORIZON_SEC); the whole circle when the
        // stand is not known.
        float RoamHorizon(float standSec)
        {
            return standSec > 0.0f ? standSec + AggroRange::ROAM_HORIZON_SEC : AggroRange::NO_HORIZON;
        }

        // Smallest (distance - reach) over the creatures; < 0 = some creature reaches `at`.
        float Clearance(std::vector<Idle> const& idle, Position3 const& at, float horizonSec)
        {
            float clearance = NO_CREATURE_CLEARANCE;
            for (Idle const& c : idle)
            {
                if (!c.flies && std::fabs(c.pos.z - at.z) > CREATURE_Z_ATTACK_RANGE &&
                    std::fabs(c.home.z - at.z) > CREATURE_Z_ATTACK_RANGE)
                    continue;
                clearance = std::min(clearance, Distance3d(c.pos, at) - c.reach);
                if (c.roam.wander.radius > 0.0f)
                    clearance = std::min(clearance, AggroRange::RoamGap(c.roam, at, horizonSec) - c.reach);
            }
            return clearance;
        }

        // A patrolling idle creature and where it walks in the next Request::standSec seconds.
        struct Walker
        {
            PatrolTracker::Track track;
            float reach = 0.0f;     // aggro range + AGGRO_MARGIN
        };

        std::vector<Walker> ScanWalkers(Creature const* center, Player* who, float radius, float standSec,
                                        std::vector<ObjectGuid> const& ignore)
        {
            std::vector<Walker> out;
            if (standSec <= 0.0f)
                return out;
            std::list<Creature*> found;
            IdleCheck check(who);
            MaNGOS::CreatureListSearcher<IdleCheck> searcher(found, check);
            Cell::VisitGridObjects(center, searcher, radius);
            for (Creature* c : found)
            {
                if (c->GetDefaultMovementType() != WAYPOINT_MOTION_TYPE ||
                    std::find(ignore.begin(), ignore.end(), c->GetObjectGuid()) != ignore.end())
                    continue;
                Walker w;
                w.reach = AggroRange::Reach(c, who, AGGRO_MARGIN);
                if (w.reach <= 0.0f)
                    continue;
                w.track = PatrolTracker::Predict(c, standSec);
                out.push_back(std::move(w));
            }
            return out;
        }

        // Idle waypoint walkers within `radius` of `center` (Request::patrolsTimed).
        std::vector<ObjectGuid> PatrolGuids(Creature const* center, Player* who, float radius)
        {
            std::list<Creature*> found;
            IdleCheck check(who);
            MaNGOS::CreatureListSearcher<IdleCheck> searcher(found, check);
            Cell::VisitGridObjects(center, searcher, radius);
            std::vector<ObjectGuid> out;
            for (Creature* c : found)
                if (c->GetDefaultMovementType() == WAYPOINT_MOTION_TYPE)
                    out.push_back(c->GetObjectGuid());
            return out;
        }

        bool OnPatrolWay(std::vector<Walker> const& walkers, Position3 const& at)
        {
            return std::any_of(walkers.begin(), walkers.end(), [&at](Walker const& w)
            {
                return PatrolTracker::ClosestApproach(w.track, at, w.reach).comesWithin;
            });
        }

        float ScanRadius(float maxRange)
        {
            // Candidates lie within maxRange (+ both combat reaches) of the target; a creature
            // can reach a candidate from at most its aggro range away.
            return maxRange + 5.0f + AggroRange::MAX_ATTACK_DISTANCE;
        }

        // One ring of candidates: `radius` from the target's centre, reported as `range`.
        struct Ring
        {
            float radius;
            float range;
        };

        // The candidate search shared by Find and FindFace: rings in order, TURNS directions
        // from the shooter's side; ground, the caller's avoid list, idle creatures (without
        // request.ignore), the target's sight, the walk.
        bool Search(Map* map, Request const& request, std::vector<Ring> const& rings, Spot& out, Failure* why)
        {
            // The furthest check any candidate got to (enum order) says why none was found.
            Failure failure = Failure::None;
            auto reached = [&failure](Failure stage) { failure = std::max(failure, stage); };
            auto fail = [&why, &failure]()
            {
                if (why)
                    *why = failure;
                return false;
            };
            Creature const* target = request.target;
            Player* shooter = request.shooter;
            Position3 const t = PositionOf(target);
            Position3 const s = PositionOf(shooter);
            float const base = std::atan2(s.y - t.y, s.x - t.x);
            float maxRadius = 0.0f;
            for (Ring const& r : rings)
                maxRadius = std::max(maxRadius, r.radius);

            // Patrols timed by the caller (Request::patrolsTimed): out of the idle and walk checks.
            std::vector<ObjectGuid> ignore = request.ignore;
            if (request.patrolsTimed)
            {
                std::vector<ObjectGuid> const patrols = PatrolGuids(target, shooter,
                    std::min(PATROL_SCAN_MAX_YD, ScanRadius(maxRadius) + request.standSec * PATROL_SCAN_YD_PER_SEC));
                ignore.insert(ignore.end(), patrols.begin(), patrols.end());
            }
            std::vector<Idle> const idle = ScanIdle(target, shooter, ScanRadius(maxRadius), ignore);
            // The walk check (SafeRoute) uses the server's rule (line of sight included) around the target.
            SafeRoute::IdleCreatures walkIdle(shooter, target, AGGRO_MARGIN, ScanRadius(maxRadius));
            walkIdle.Ignore(ignore);
            std::vector<Walker> const walkers = ScanWalkers(target, shooter,
                std::min(PATROL_SCAN_MAX_YD, ScanRadius(maxRadius) + request.standSec * PATROL_SCAN_YD_PER_SEC),
                request.standSec, request.ignore);

            uint32 losChecks = 0;
            uint32 paths = 0;
            // The target's sight and the walk; false with `failure` set (the budget: give up).
            bool budgetOut = false;
            auto seenAndWalkable = [&](Position3 const& p) -> bool
            {
                if (losChecks >= MAX_LOS_CHECKS)
                {
                    reached(Failure::Budget);
                    budgetOut = true;
                    return false;
                }
                ++losChecks;
                if (!target->IsWithinLOS(p.x, p.y, p.z, true, UNIT_HEIGHT))
                {
                    reached(Failure::NoSight);
                    return false;
                }
                if (paths >= MAX_PATHS)
                {
                    reached(Failure::Budget);
                    budgetOut = true;
                    return false;
                }
                ++paths;
                if (!SafeRoute::PathIsSafe(shooter, walkIdle, p, MAX_DETOUR))
                {
                    reached(Failure::NoPath);
                    return false;
                }
                return true;
            };
            // On a patrol's way with patrolsTimed: tried after every other candidate.
            struct Later
            {
                Position3 at;
                Ring ring;
                float clearance;
            };
            std::vector<Later> later;

            for (Ring const& ring : rings)
            {
                for (float const turn : TURNS)
                {
                    Position3 p;
                    p.x = t.x + std::cos(base + turn) * ring.radius;
                    p.y = t.y + std::sin(base + turn) * ring.radius;
                    float const ground = map->GetHeight(p.x, p.y, t.z + 2.0f);
                    if (ground <= INVALID_HEIGHT || std::fabs(ground - t.z) > MAX_HEIGHT_DIFF)
                    {
                        reached(Failure::NoGround);
                        continue;
                    }
                    p.z = ground;

                    if (std::any_of(request.avoid.begin(), request.avoid.end(),
                        [&p](Position3 const& a) { return SafeRoute::Distance2d(a, p) < AVOID_RADIUS; }))
                        continue;

                    float const clearance = Clearance(idle, p, RoamHorizon(request.standSec));
                    if (clearance < 0.0f)
                    {
                        reached(Failure::Aggro);
                        continue;
                    }
                    if (OnPatrolWay(walkers, p))
                    {
                        reached(Failure::Patrol);
                        if (request.patrolsTimed)
                            later.push_back({ p, ring, clearance });
                        continue;
                    }

                    if (!seenAndWalkable(p))
                    {
                        if (budgetOut)
                            return fail();
                        continue;
                    }

                    out.at = p;
                    out.range = ring.range;
                    out.clearance = clearance;
                    out.onPatrolWay = false;
                    if (why)
                        *why = Failure::None;
                    return true;
                }
            }
            for (Later const& l : later)
            {
                if (!seenAndWalkable(l.at))
                {
                    if (budgetOut)
                        return fail();
                    continue;
                }
                out.at = l.at;
                out.range = l.ring.range;
                out.clearance = l.clearance;
                out.onPatrolWay = true;
                if (why)
                    *why = Failure::None;
                return true;
            }
            return fail();
        }
    }

    bool Find(Map* map, Request const& request, Spot& out, Failure* why)
    {
        if (why)
            *why = Failure::None;
        if (!map || !request.target || !request.shooter || request.maxRange <= 0.0f)
            return false;
        float const reaches = request.target->GetCombatReach() + request.shooter->GetCombatReach();
        float const closest = request.minRange > 0.0f ? request.minRange + MIN_RANGE_EXTRA : 0.0f;
        std::vector<Ring> rings;
        for (float const offset : RING_OFFSETS)
        {
            float const range = request.maxRange - offset;
            if (range < closest || range <= 0.0f)
                continue;
            rings.push_back({ range + reaches, range });
        }
        return Search(map, request, rings, out, why);
    }

    bool FindFace(Map* map, Request const& request, Spot& out, Failure* why)
    {
        if (why)
            *why = Failure::None;
        if (!map || !request.target || !request.shooter)
            return false;
        // The target's own aggro range against the tank, centre to centre (AggroRange::Covers).
        float const reach = AggroRange::Reach(request.target, request.shooter, 0.0f);
        float const closest = request.target->GetCombatReach() + FACE_MIN_GAP;
        std::vector<Ring> rings;
        for (float const inside : FACE_INSIDE)
        {
            float const radius = reach - inside;
            if (radius >= closest)
                rings.push_back({ radius, radius });
        }
        if (rings.empty())
            return false;
        Request own = request;
        // The target is meant to see the tank there.
        if (std::find(own.ignore.begin(), own.ignore.end(), request.target->GetObjectGuid()) == own.ignore.end())
            own.ignore.push_back(request.target->GetObjectGuid());
        return Search(map, own, rings, out, why);
    }

    bool IsClear(Creature const* target, Player* shooter, Position3 const& at, bool ignoreTarget)
    {
        if (!target || !shooter)
            return false;
        float const radius = SafeRoute::Distance2d(PositionOf(target), at) + AggroRange::MAX_ATTACK_DISTANCE;
        std::vector<ObjectGuid> ignore;
        if (ignoreTarget)
            ignore.push_back(target->GetObjectGuid());
        return Clearance(ScanIdle(target, shooter, radius, ignore), at, AggroRange::NO_HORIZON) >= 0.0f;
    }

    char const* FailureName(Failure failure)
    {
        switch (failure)
        {
            case Failure::None:     return "no candidate";
            case Failure::NoGround: return "no ground nearby";
            case Failure::Aggro:    return "every spot is in a creature's aggro range";
            case Failure::Patrol:   return "every spot outside aggro range is on a patrol's way";
            case Failure::NoSight:  return "no spot outside aggro range can see the target";
            case Failure::NoPath:   return "no safe walk to a spot";
            case Failure::Budget:   return "check budget used up";
        }
        return "?";
    }
}
}
