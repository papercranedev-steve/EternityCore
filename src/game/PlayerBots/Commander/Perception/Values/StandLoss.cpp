#include "Commander/Perception/Values/StandLoss.h"
#include "Commander/Perception/Spatial/FieldSpots.h"
#include "Commander/Perception/Spatial/HazardZones.h"
#include "Commander/Perception/Spatial/PositionField.h"
#include "Commander/Perception/Values/Exposure.h"
#include "Commander/Perception/Values/SpotCost.h"
#include "Commander/Perception/Values/ValueModel.h"
#include "Commander/Perception/Values/CastValue.h"
#include "Commander/Perception/Profiles/SpellProfile.h"
#include "Commander/Perception/Profiles/CreatureProfile.h"
#include "Commander/Perception/Profiles/ProfileStore.h"
#include "Commander/Perception/Profiles/SpellTags.h"
#include "Commander/Perception/Spatial/SafeRoute.h"
#include "DBCStores.h"
#include "ScriptMgr.h"          // ScriptCommands.h: TARGET_T_x (creature_spells castTarget)
#include "SpellMgr.h"
#include <algorithm>
#include <cmath>

namespace Commander
{
namespace StandLoss
{
    namespace
    {
        // A member's run speed (the facts have none): the stance modules use the live one.
        float const RUN_SPEED = 7.0f;

        // Cast targets that do not mean "the tank" (ScriptCommands.h TARGET_T_x; HazardZones
        // has the same list for its range zones).
        bool IsSpreadTarget(uint8 castTarget)
        {
            switch (castTarget)
            {
                case TARGET_T_HOSTILE_SECOND_AGGRO:
                case TARGET_T_HOSTILE_LAST_AGGRO:
                case TARGET_T_HOSTILE_RANDOM:
                case TARGET_T_HOSTILE_RANDOM_NOT_TOP:
                case TARGET_T_HOSTILE_FARTHEST:
                    return true;
                default:
                    return false;
            }
        }

        bool HasSheetRow(CreatureProfile const& profile, uint32 spellId)
        {
            for (CreatureSpellRef const& s : profile.spells)
                if (s.spellId == spellId && s.source == SpellSource::Sheet)
                    return true;
            return false;
        }

        // An interrupt aimed at a random member (LockoutLoss header) of an acting enemy.
        struct Lockout
        {
            EnemyFacts const* enemy = nullptr;
            CreatureSpellRef ref;
            uint32 lockoutMs = 0;
            float reach = 0.0f;     // 2D from the enemy's centre
        };

        std::vector<Lockout> ComputeLockouts(WorldModel const& world)
        {
            std::vector<Lockout> out;
            for (EnemyFacts const& e : world.enemies)
            {
                if (!e.acting || e.crowdControlled || e.silenced)
                    continue;
                std::shared_ptr<CreatureProfile const> profile = sProfileStore.GetCreature(e.entry);
                if (!profile)
                    continue;
                for (CreatureSpellRef const& ref : profile->spells)
                {
                    if (!IsSpreadTarget(ref.castTarget) || (ref.healthPct > 0.0f && e.healthPct > ref.healthPct))
                        continue;
                    if (ref.source != SpellSource::Sheet && HasSheetRow(*profile, ref.spellId))
                        continue;
                    SpellEntry const* spell = sSpellMgr.GetSpellEntry(ref.spellId);
                    uint32 const lockoutMs = SpellTags::LockoutMs(spell);
                    SpellRangeEntry const* range = spell ? sSpellRangeStore.LookupEntry(spell->rangeIndex) : nullptr;
                    if (!lockoutMs || !range)
                        continue;
                    Lockout l;
                    l.enemy = &e;
                    l.ref = ref;
                    l.lockoutMs = lockoutMs;
                    l.reach = range->maxRange + e.boundingRadius + LOCKOUT_REACH_PAD_YD;
                    out.push_back(l);
                }
            }
            return out;
        }

        struct LockoutCache
        {
            WorldModel const* world = nullptr;
            uint32 version = 0;
            uint32 refreshedAtMs = 0;
            std::vector<Lockout> lockouts;
        };

        // Per brain refresh, as HazardZones::Get (the model is only written by
        // PartyCommander::Refresh, which bumps version; one table per thread): the stance
        // modules ask for every cell.
        thread_local LockoutCache t_lockoutCache;

        std::vector<Lockout> const& Lockouts(WorldModel const& world)
        {
            LockoutCache& cache = t_lockoutCache;
            if (!world.version || cache.world != &world || cache.version != world.version ||
                cache.refreshedAtMs != world.refreshedAtMs)
            {
                cache.lockouts = ComputeLockouts(world);
                cache.world = world.version ? &world : nullptr;  // version 0 = temporary, never reused
                cache.version = world.version;
                cache.refreshedAtMs = world.refreshedAtMs;
            }
            return cache.lockouts;
        }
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

    float LockoutLoss(WorldModel const& world, PartyMemberFacts const& member, Position3 const& p, float horizonSec)
    {
        if (world.enemies.empty() || member.isPet || !member.alive || !member.UsesMana() || horizonSec <= 0.0f)
            return 0.0f;
        std::vector<Lockout> const& lockouts = Lockouts(world);
        if (lockouts.empty())
            return 0.0f;
        float const lostCap = Value::FightRemainingSec(world);
        float loss = 0.0f;
        for (Lockout const& l : lockouts)
        {
            EnemyFacts const& e = *l.enemy;
            if (SafeRoute::Distance2d(p, e.pos) > l.reach)
                continue;
            uint32 picks = 1;   // `member` at p
            for (PartyMemberFacts const& m : world.party)
            {
                if (m.guid == member.guid || m.isPet || !m.alive || !m.UsesMana() ||
                    SafeRoute::Distance2d(m.pos, e.pos) > l.reach)
                    continue;
                if (l.ref.castTarget == TARGET_T_HOSTILE_RANDOM_NOT_TOP && m.guid == e.victim)
                    continue;
                ++picks;
            }
            float const repeatSec = l.ref.repeatMaxMs ? (l.ref.repeatMinMs + l.ref.repeatMaxMs) / 2000.0f : horizonSec;
            float const chance = std::min(1.0f, horizonSec / std::max(1.0f, repeatSec)) / float(picks);
            float const lockedSec = std::min(l.lockoutMs / 1000.0f, std::max(1.0f, lostCap));
            loss += chance * Value::LostAction(world, member, lockedSec);
        }
        return loss;
    }

    bool LockoutCovers(WorldModel const& world, PartyMemberFacts const& member, float limitYd)
    {
        if (world.enemies.empty() || member.isPet || !member.UsesMana())
            return false;
        for (Lockout const& l : Lockouts(world))
            if (l.reach >= limitYd)
                return true;
        return false;
    }
    float RangedHorizonSec(WorldModel const& world)
    {
        return std::max(1.0f, std::min(HORIZON_SEC, Value::FightRemainingSec(world)));
    }

    float InterruptReachLoss(WorldModel const& world, PartyMemberFacts const& member, InterruptReach const& r, Position3 const& p)
    {
        float const dx = p.x - r.at.x;
        float const dy = p.y - r.at.y;
        float const out = std::sqrt(dx * dx + dy * dy) - r.reachYd;
        if (out <= 0.0f || r.points <= 0.0f)
            return 0.0f;
        float const walkSec = out / CastValues::RUN_YARDS_PER_SEC + INTERRUPT_REACTION_SEC;
        if (r.castSec > 0.0f && walkSec > r.castSec)
            return r.points;
        return std::min(r.points, Value::LostAction(world, member, walkSec));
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
        if (healer.healRangeYd <= HEAL_RANGE ||
            (!LastingAura(HazardZones::Get(world), HAZARD_HEALER) && !LockoutCovers(world, healer, HEALER_MAX_YD)))
            return HEAL_RANGE;
        return healer.healRangeYd;
    }

    float HealerMaxYd(WorldModel const& world, PartyMemberFacts const& healer)
    {
        return std::max(HEALER_MAX_YD, HealRange(world, healer) - WIDE_CELL_SLACK_YD);
    }

    float CastRange(WorldModel const& world, PartyMemberFacts const& ranged)
    {
        if (ranged.attackRangeYd <= RANGED_CAST_RANGE ||
            (!LastingAura(HazardZones::Get(world), HAZARD_RANGED) && !LockoutCovers(world, ranged, RANGED_MAX_YD)))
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
        return loss + Exposure::LossAt(world, healer, enemies, p) + LockoutLoss(world, healer, p, w.horizon);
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
                               Exposure::LossAt(world, ranged, enemies, c.pos) +
                               LockoutLoss(world, ranged, c.pos, RangedHorizonSec(world));
            if (best < 0.0f || loss < best)
                best = loss;
        }
        return best;
    }
}
}
