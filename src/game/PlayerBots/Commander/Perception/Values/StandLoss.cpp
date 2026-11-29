#include "Commander/Perception/Values/StandLoss.h"
#include "Commander/Perception/Spatial/FieldSpots.h"
#include "Commander/Perception/Spatial/HazardZones.h"
#include "Commander/Perception/Spatial/PositionField.h"
#include "Commander/Perception/Values/Exposure.h"
#include "Commander/Perception/Values/SpotCost.h"
#include "Commander/Perception/Values/ValueModel.h"
#include "Commander/Perception/Profiles/SpellProfile.h"
#include "Commander/Perception/Spatial/SafeRoute.h"
#include "SpellMgr.h"
#include <algorithm>

namespace Commander
{
namespace StandLoss
{
    namespace
    {
        // A member's run speed (the facts have none): the stance modules use the live one.
        float const RUN_SPEED = 7.0f;
    }

    HealerWeights HealerWeightsOf(WorldModel const& world, PartyMemberFacts const& healer, ObjectGuid anchor,
                                  float speed, bool anyInjured)
    {
        HealerWeights w;
        w.speed = std::max(1.0f, speed);
        w.walkFactor = anyInjured ? 1.0f : IDLE_COST_FACTOR;
        w.horizon = std::max(1.0f, std::min(HORIZON_SEC, Value::FightRemainingSec(world)));
        float total = 0.0f;
        for (PartyMemberFacts const& m : world.party)
        {
            if (m.isPet || !m.alive || m.guid == healer.guid || m.guid == anchor)
                continue;
            float const taken = Value::TakenDps(world, m.guid);
            w.shares.emplace_back(&m, taken);
            total += taken;
        }
        for (auto& s : w.shares)
            s.second = total > 0.0f ? s.second / total : 1.0f / float(w.shares.size());
        return w;
    }

    bool IsLastingAura(HazardZone const& z, uint8 roleBit)
    {
        float const limit = roleBit == HAZARD_HEALER ? HEALER_MAX_YD : RANGED_MAX_YD;
        return z.kind == HazardKind::Pulse && !z.onGround && !z.Cone() && z.DangerousTo(roleBit) && z.radius >= limit;
    }

    float ChainLoss(WorldModel const& world, PartyMemberFacts const& member, Position3 const& p, float horizonSec)
    {
        float damage = 0.0f;
        for (EnemyFacts const& e : world.enemies)
        {
            if (!e.acting || e.crowdControlled || e.meleeChainYd <= 0.0f || !e.meleeChainSpellId ||
                e.victim == member.guid)
                continue;
            PartyMemberFacts const* victim = world.FindMember(e.victim);
            if (!victim || SafeRoute::Distance2d(p, victim->pos) > e.meleeChainYd + CHAIN_REACH_PAD_YD)
                continue;
            SpellEntry const* spell = sSpellMgr.GetSpellEntry(e.meleeChainSpellId);
            if (!spell)
                continue;
            float const hit = SpellProfiles::Estimate(spell, e.level, e.meleeHit).TotalDamage();
            damage += hit * horizonSec / std::max(1.0f, e.meleeChainEverySec);
        }
        if (damage <= 0.0f)
            return 0.0f;
        float points = Value::Points(world, damage);
        if (damage >= float(member.health))
            points += Value::DeathPenalty(member);
        return points;
    }

    bool Blocked(std::vector<HazardZone> const& zones, uint8 roleBit, Position3 const& p)
    {
        if (HazardZones::IsInside(zones, roleBit, p))
            return true;
        for (HazardZone const& z : zones)
            if (IsLastingAura(z, roleBit) && HazardZones::Covers(z, p, -LASTING_AURA_CLEAR_YD))
                return true;
        return false;
    }

    bool LastingAura(std::vector<HazardZone> const& zones, uint8 roleBit)
    {
        for (HazardZone const& z : zones)
            if (IsLastingAura(z, roleBit))
                return true;
        return false;
    }

    float HealRange(WorldModel const& world, PartyMemberFacts const& healer)
    {
        if (healer.healRangeYd <= HEAL_RANGE || !LastingAura(HazardZones::Get(world), HAZARD_HEALER))
            return HEAL_RANGE;
        return healer.healRangeYd;
    }

    float HealerMaxYd(WorldModel const& world, PartyMemberFacts const& healer)
    {
        return std::max(HEALER_MAX_YD, HealRange(world, healer) - WIDE_CELL_SLACK_YD);
    }

    float CastRange(WorldModel const& world, PartyMemberFacts const& ranged)
    {
        if (ranged.attackRangeYd <= RANGED_CAST_RANGE || !LastingAura(HazardZones::Get(world), HAZARD_RANGED))
            return RANGED_CAST_RANGE;
        return ranged.attackRangeYd;
    }

    float RangedMaxYd(WorldModel const& world, PartyMemberFacts const& ranged)
    {
        return std::max(RANGED_MAX_YD, CastRange(world, ranged) - WIDE_CELL_SLACK_YD);
    }

    PartyMemberFacts const* GuardedHealer(WorldModel const& world, PartyMemberFacts const& ranged)
    {
        if (ranged.HealsTeam() || !LastingAura(HazardZones::Get(world), HAZARD_RANGED))
            return nullptr;
        PartyMemberFacts const* best = nullptr;
        float bestYd = 0.0f;
        for (PartyMemberFacts const& m : world.party)
        {
            if (m.isPet || !m.alive || m.guid == ranged.guid || !m.HealsTeam())
                continue;
            float const yd = SafeRoute::Distance2d(ranged.pos, m.pos);
            if (!best || yd < bestYd)
            {
                best = &m;
                bestYd = yd;
            }
        }
        return best;
    }

    float GuardWalkYd(PartyMemberFacts const& healer, Position3 const& p)
    {
        return std::max(0.0f, SafeRoute::Distance2d(healer.pos, p) - GUARD_YD);
    }

    bool AnyInjured(WorldModel const& world)
    {
        for (PartyMemberFacts const& m : world.party)
            if (!m.isPet && m.alive && m.healthPct < INJURED_PCT)
                return true;
        return false;
    }

    float HealerStay(WorldModel const& world, PartyMemberFacts const& healer, HealerWeights const& w,
                     std::vector<EnemyFacts const*> const& enemies, Position3 const& p)
    {
        float loss = 0.0f;
        float const range = HealRange(world, healer);
        for (auto const& s : w.shares)
        {
            // In sight by the field's estimate (2026-11-15, stockade-20261115-010336: the player
            // was beaten in the cell for 16 s, the priest stood in the corridor in range, out of
            // sight, and the term counted it as reached). No field: in sight.
            bool const inSight = !world.field || world.field->SeesEstimate(s.first->pos, p);
            loss += s.second * SpotCost::TargetReach(world, healer, p, s.first->pos, 0.0f, range, inSight,
                                                     w.speed / HEALER_PATH_FACTOR, w.horizon);
        }
        return loss + Exposure::LossAt(world, healer, enemies, p);
    }

    float BestHealerSpot(WorldModel const& world, PartyMemberFacts const& healer, ObjectGuid anchor,
                         Position3 const& anchorAt, std::vector<EnemyFacts const*> const& enemies,
                         float patrolBeforeSec, std::vector<HazardZone> const& zones)
    {
        if (!world.field)
            return -1.0f;
        HealerWeights const w = HealerWeightsOf(world, healer, anchor, RUN_SPEED, AnyInjured(world));
        FieldSpots::Query q;
        q.center = anchorAt;
        q.maxYd = HealerMaxYd(world, healer);
        q.patrolBeforeSec = patrolBeforeSec;
        float best = -1.0f;
        for (FieldSpots::Spot const& c : FieldSpots::Collect(world, healer, q))
        {
            if (Blocked(zones, HAZARD_HEALER, c.pos))
                continue;
            float const loss = w.walkFactor * SpotCost::Walk(world, healer, c.WalkEstimate(HEALER_PATH_FACTOR) / w.speed) +
                               HealerStay(world, healer, w, enemies, c.pos);
            if (best < 0.0f || loss < best)
                best = loss;
        }
        return best;
    }

    float BestRangedSpot(WorldModel const& world, PartyMemberFacts const& ranged, Position3 const& pileAt,
                         std::vector<EnemyFacts const*> const& enemies, float patrolBeforeSec,
                         std::vector<HazardZone> const& zones)
    {
        if (!world.field)
            return -1.0f;
        FieldSpots::Query q;
        q.center = pileAt;
        q.maxYd = RangedMaxYd(world, ranged);
        q.patrolBeforeSec = patrolBeforeSec;
        float best = -1.0f;
        for (FieldSpots::Spot const& c : FieldSpots::Collect(world, ranged, q))
        {
            if (Blocked(zones, HAZARD_RANGED, c.pos))
                continue;
            float const loss = SpotCost::Walk(world, ranged, c.WalkEstimate(RANGED_PATH_FACTOR) / RUN_SPEED) +
                               Exposure::LossAt(world, ranged, enemies, c.pos);
            if (best < 0.0f || loss < best)
                best = loss;
        }
        return best;
    }
}
}
