#include "Commander/Perception/Values/SpotCost.h"
#include "Commander/Perception/Forecast/FightLoad.h"
#include "Commander/Perception/Spatial/PackResolver.h"
#include "Commander/Perception/Spatial/PatrolZone.h"
#include "Commander/Perception/Values/ControlValue.h"
#include "Commander/Perception/Values/ValueModel.h"
#include <algorithm>
#include <cmath>

namespace Commander
{
namespace SpotCost
{
    float Walk(WorldModel const& world, PartyMemberFacts const& member, float walkSec)
    {
        return Value::LostAction(world, member, std::max(0.0f, walkSec));
    }

    float OutOfReach(WorldModel const& world, PartyMemberFacts const& member)
    {
        return Value::LostAction(world, member, std::max(1.0f, Value::FightRemainingSec(world)));
    }

    bool Dodges(HazardZone const& zone, float leaveSec)
    {
        return zone.casting && leaveSec + DODGE_SLACK_SEC <= zone.castRemainingSec;
    }

    float ZoneHits(HazardZone const& zone, float horizonSec, float leaveSec)
    {
        // An area that ends (on the ground) hits only until then.
        if (zone.endsInSec > 0.0f)
            horizonSec = std::min(horizonSec, zone.endsInSec);
        if (!zone.casting)
            return horizonSec / zone.intervalSec;
        float const later = zone.repeatsHere ? std::max(0.0f, horizonSec - zone.castRemainingSec) / zone.intervalSec : 0.0f;
        bool const current = leaveSec < 0.0f || Dodges(zone, leaveSec);
        return later + (current ? 1.0f : 0.0f);
    }

    void AddZoneLoss(WorldModel const& world, HazardZone const& zone, PartyMemberFacts const& member,
                     float hits, HazardLoss& loss)
    {
        float const n = hits * zone.hitChance;
        loss.points += n * HazardZones::HitPoints(world, zone, member);
        loss.damage += n * zone.damage;
    }

    HazardLoss Hazard(WorldModel const& world, PartyMemberFacts const& member, uint8 roleBit,
                      std::vector<HazardZone> const& zones, Position3 const& p, float horizonSec)
    {
        HazardLoss loss;
        for (HazardZone const& z : zones)
            if (z.DangerousTo(roleBit) && z.aim != member.guid && HazardZones::Covers(z, p))
                AddZoneLoss(world, z, member, ZoneHits(z, horizonSec, -1.0f), loss);
        if (loss.damage > 0.0f && loss.damage >= float(member.health))
        {
            loss.lethal = true;
            loss.points += Value::DeathPenalty(member);
        }
        return loss;
    }

    float TargetReach(WorldModel const& world, PartyMemberFacts const& member, Position3 const& at,
                      Position3 const& target, float targetReach, float rangeYd, bool inSight,
                      float speed, float horizonSec)
    {
        float const h = std::max(0.0f, horizonSec);
        if (!inSight)
            return Value::LostAction(world, member, h);
        float const dx = at.x - target.x, dy = at.y - target.y;
        float const excess = std::sqrt(dx * dx + dy * dy) - targetReach - rangeYd;
        if (excess <= 0.0f)
            return 0.0f;
        return Value::LostAction(world, member, std::min(h, excess / std::max(1.0f, speed)));
    }

    std::vector<HeldMez> HeldMezzes(WorldModel const& world)
    {
        std::vector<HeldMez> out;
        FightLoad::Input fight;
        bool built = false;
        for (EnemyFacts const& e : world.enemies)
        {
            if (e.onAllyOnly || !e.health || !e.control.spellId || !e.control.breaksOnDamage || e.control.fear)
                continue;
            if (!built)
            {
                if (!FightLoad::FromWorld(world, fight))
                    return out;
                built = true;
            }
            HeldMez h;
            h.guid = e.guid;
            h.pos = e.pos;
            h.worth = ControlValue::HeldWorth(world, fight, e.guid);
            out.push_back(h);
        }
        return out;
    }

    float PatrolJoins(WorldModel const& world, PartyMemberFacts const& tank, Position3 const& spot,
                      float remainingSec, float withinSec, PatrolFacts const** worst)
    {
        if (worst)
            *worst = nullptr;
        float total = 0.0f;
        float most = 0.0f;
        for (PatrolFacts const& p : world.patrols)
        {
            float const points = PatrolJoinPoints(world, tank, p, spot, remainingSec, withinSec);
            if (points <= 0.0f)
                continue;
            total += points;
            if (points > most)
            {
                most = points;
                if (worst)
                    *worst = &p;
            }
        }
        return total;
    }

    float PatrolJoinPoints(WorldModel const& world, PartyMemberFacts const& tank, PatrolFacts const& p,
                           Position3 const& spot, float remainingSec, float withinSec)
    {
        float const remaining = remainingSec;
        float const horizon = std::min(remaining, withinSec);
        PatrolZone::Approach const a = PatrolZone::FirstWithin(world, p, spot, PatrolZone::Radius(p) + PILE_SPREAD_YD);
        if (a.sec < 0.0f || a.sec >= horizon)
            return 0.0f;
        float const dealt = std::max(1.0f, Value::DealtDps(world));
        float const killSec = float(p.health) / dealt;
        float const hit = p.meleeDps * (1.0f - Value::ArmorReduction(tank.armor, p.level));
        return Value::Points(world, hit * (remaining - a.sec + killSec));
    }

    bool PatrolsBearable(WorldModel const& world, PartyMemberFacts const& tank, Position3 const& spot,
                         float remainingSec, float withinSec, FightLoad::Input const& base)
    {
        FightLoad::Input with = base;
        float const horizon = std::min(remainingSec, withinSec);
        for (PatrolFacts const& p : world.patrols)
        {
            if (PatrolJoinPoints(world, tank, p, spot, remainingSec, withinSec) <= 0.0f)
                continue;
            float const arrive = PatrolZone::FirstWithin(world, p, spot, PatrolZone::Radius(p) + PILE_SPREAD_YD).sec;
            with.foes.push_back(FightLoad::FoeOf(p, tank, std::max(0.0f, std::min(arrive, horizon))));
        }
        if (with.foes.size() == base.foes.size())
            return true;
        return FightLoad::Bearable(FightLoad::Simulate(with, "fight spot: the patrols join"));
    }

    float BreaksHold(std::vector<HeldMez> const& held, Position3 const& spot, float clearYd)
    {
        float points = 0.0f;
        for (HeldMez const& h : held)
            if (PackResolver::Distance(h.pos, spot) < clearYd)
                points += h.worth;
        return points;
    }
}
}
