#include "Commander/Perception/Spatial/AggroRange.h"
#include "Creature.h"
#include "Map.h"
#include "MotionMaster.h"
#include <algorithm>
#include <cmath>

namespace Commander
{
namespace AggroRange
{
    bool IsIdleAggressor(Creature const* c, Unit const* who)
    {
        if (!c->IsAlive() || c->IsInCombat() || !c->CanInitiateAttack())
            return false;
        if (c->HasExtraFlag(CREATURE_FLAG_EXTRA_NO_AGGRO))
            return false;
        return c->IsHostileTo(who) && who->IsTargetableBy(c);
    }

    bool StandsStill(Creature const* c)
    {
        return c->GetDefaultMovementType() == IDLE_MOTION_TYPE && !c->IsMoving() &&
               c->GetMotionMaster()->GetCurrentMovementGeneratorType() == IDLE_MOTION_TYPE;
    }

    float Reach(Creature const* c, Unit const* who, float margin)
    {
        float const attack = c->GetAttackDistance(who);
        if (attack <= 0.0f)
            return 0.0f;
        if (StandsStill(c))
            return attack + std::min(margin, STILL_MARGIN);
        if (WanderOf(c).radius > 0.0f)
            return attack + std::min(margin, ROAM_MARGIN);
        return attack + margin;
    }

    bool Covers(Creature const* c, float reach, Position3 const& at)
    {
        if (reach <= 0.0f)
            return false;
        float const dx = c->GetPositionX() - at.x;
        float const dy = c->GetPositionY() - at.y;
        float const dz = c->GetPositionZ() - at.z;
        if (!c->CanFly() && std::fabs(dz) > CREATURE_Z_ATTACK_RANGE)
            return false;
        if (dx * dx + dy * dy + dz * dz > reach * reach)
            return false;
        // IsWithinLOSInMap looks at the target's GetLosCheckPosition: 1 yd above its feet.
        return c->IsWithinLOS(at.x, at.y, at.z, true, LOS_TARGET_HEIGHT);
    }

    Wander WanderOf(Creature const* c)
    {
        Wander w;
        w.home.x = c->GetPositionX();
        w.home.y = c->GetPositionY();
        w.home.z = c->GetPositionZ();
        if (c->GetDefaultMovementType() == RANDOM_MOTION_TYPE && c->GetWanderDistance() > 0.0f)
        {
            Position const& h = c->GetHomePosition();
            w.home.x = h.x;
            w.home.y = h.y;
            w.home.z = h.z;
            w.radius = c->GetWanderDistance();
        }
        return w;
    }

    Roam RoamOf(Creature const* c)
    {
        Roam r;
        r.wander = WanderOf(c);
        r.now.x = c->GetPositionX();
        r.now.y = c->GetPositionY();
        r.now.z = c->GetPositionZ();
        r.speed = c->GetSpeed(c->HasExtraFlag(CREATURE_FLAG_EXTRA_ALWAYS_RUN) ? MOVE_RUN : MOVE_WALK);
        return r;
    }

    namespace
    {
        float Distance3d(Position3 const& a, Position3 const& b)
        {
            float const dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
            return std::sqrt(dx * dx + dy * dy + dz * dz);
        }
    }

    float RoamGap(Roam const& roam, Position3 const& at, float horizonSec)
    {
        if (roam.wander.radius <= 0.0f)
            return Distance3d(roam.now, at);
        float gap = Distance3d(roam.wander.home, at) - roam.wander.radius;
        if (horizonSec >= 0.0f)
            gap = std::max(gap, Distance3d(roam.now, at) - roam.speed * horizonSec);
        return gap;
    }

    bool CoversWandering(Creature const* c, float reach, Position3 const& at, float horizonSec)
    {
        return CoversWandering(c, RoamOf(c), reach, at, horizonSec);
    }

    bool CoversWandering(Creature const* c, Roam const& roam, float reach, Position3 const& at, float horizonSec)
    {
        if (Covers(c, reach, at))
            return true;
        if (reach <= 0.0f)
            return false;
        Wander const& w = roam.wander;
        if (w.radius <= 0.0f)
            return false;
        if (!c->CanFly() && std::fabs(w.home.z - at.z) > CREATURE_Z_ATTACK_RANGE)
            return false;
        if (RoamGap(roam, at, horizonSec) > reach)
            return false;
        return c->GetMap()->isInLineOfSight(w.home.x, w.home.y, w.home.z + HOME_EYE_HEIGHT,
                                             at.x, at.y, at.z + LOS_TARGET_HEIGHT);
    }

    namespace
    {
        // IsIdleAggressor without `who` being targetable (a body, a feigning hunter).
        bool WouldAggroOnRise(Creature const* c, Unit const* who)
        {
            return c->IsAlive() && !c->IsInCombat() && c->CanInitiateAttack() &&
                   !c->HasExtraFlag(CREATURE_FLAG_EXTRA_NO_AGGRO) && c->IsHostileTo(who);
        }
    }

    bool SeenOnRise(Unit const* who, std::list<Unit*> const& nearby, WorldModel const* world, Position3 const& at)
    {
        for (Unit const* unit : nearby)
        {
            Creature const* c = unit->ToCreature();
            if (c && WouldAggroOnRise(c, who) && CoversWandering(c, Reach(c, who, RISE_MARGIN), at, NO_HORIZON))
                return true;
        }
        if (!world)
            return false;
        // Patrols: where they walk in the next seconds (no line of sight there: it is ahead).
        for (PatrolFacts const& p : world->patrols)
        {
            Creature const* c = who->GetMap()->GetCreature(p.guid);
            if (!c || !WouldAggroOnRise(c, who))
                continue;
            float const reach = Reach(c, who, RISE_MARGIN);
            if (reach <= 0.0f)
                continue;
            for (size_t i = 0; i < p.track.size(); ++i)
            {
                if (i > 0 && float(i) * p.trackStepSec > RISE_PATROL_AHEAD_SEC)
                    break;
                Position3 const& t = p.track[i];
                float const dx = t.x - at.x, dy = t.y - at.y, dz = t.z - at.z;
                if (!c->CanFly() && std::fabs(dz) > CREATURE_Z_ATTACK_RANGE)
                    continue;
                if (dx * dx + dy * dy + dz * dz <= reach * reach)
                    return true;
            }
        }
        return false;
    }

    bool SeenOnRise(Unit const* who, WorldModel const* world)
    {
        std::list<Unit*> nearby;
        who->GetEnemyListInRadiusAround(who, RISE_SCAN_YD, nearby);
        Position3 at;
        at.x = who->GetPositionX();
        at.y = who->GetPositionY();
        at.z = who->GetPositionZ();
        return SeenOnRise(who, nearby, world, at);
    }
}
}
