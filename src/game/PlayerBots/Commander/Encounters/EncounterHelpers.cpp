#include "Commander/Encounters/EncounterHelpers.h"
#include "Commander/Coordination/Duties/FocusAssigner.h"
#include "Commander/Coordination/Duties/TargetAssigner.h"
#include "Commander/Coordination/TeamPlan.h"
#include "Commander/Perception/WorldModel.h"
#include "Commander/Perception/Values/ValueModel.h"
#include "Commander/Perception/Tanks.h"
#include "Commander/Perception/Spatial/PackResolver.h"
#include "Commander/CommanderMgr.h"
#include "TeamBotAI.h"
#include "Timer.h"
#include <algorithm>

namespace Commander
{
namespace EncounterHelpers
{
    VoiceEvent Line(char const* key, VoiceTier tier, ObjectGuid speaker)
    {
        VoiceEvent e;
        e.key = key;
        e.tier = tier;
        e.speaker = speaker;
        e.onceMs = 30 * IN_MILLISECONDS;
        return e;
    }

    EnemyFacts const* FindEnemyByEntry(WorldModel const& world, uint32 entry)
    {
        for (EnemyFacts const& e : world.enemies)
            if (e.entry == entry)
                return &e;
        return nullptr;
    }

    bool HasEnemyEntry(WorldModel const& world, uint32 entry)
    {
        return FindEnemyByEntry(world, entry) != nullptr;
    }

    PartyMemberFacts const* FindTank(WorldModel const& world)
    {
        return Tanks::Main(world);
    }

    PartyMemberFacts const* FindHolder(WorldModel const& world, EnemyFacts const* enemy)
    {
        if (enemy && !enemy->victim.IsEmpty())
            if (PartyMemberFacts const* v = world.FindMember(enemy->victim))
                if (!v->isPet && v->alive)
                    return v;
        return FindTank(world);
    }

    PartyMemberFacts const* FindLowestManaHealer(WorldModel const& world)
    {
        PartyMemberFacts const* best = nullptr;
        for (PartyMemberFacts const& m : world.party)
        {
            if (!m.isBot || m.isPet || m.role != ROLE_HEALER || !m.CanAct() || m.manaPct < 0.0f)
                continue;
            if (!best || m.manaPct < best->manaPct)
                best = &m;
        }
        return best;
    }

    void SetFocus(WorldModel const& world, TeamPlan& plan, EnemyFacts const& enemy, char const* reason)
    {
        FocusScore const s = FocusAssigner::Evaluate(world, enemy);
        if (plan.focus.enemy != enemy.guid)
            plan.focus.sinceMs = world.refreshedAtMs;
        plan.focus.enemy = enemy.guid;
        plan.focus.score = s.score;
        plan.focus.harmRate = s.harmRate;
        plan.focus.killSec = s.killSec;
        plan.focus.reason = reason;
        RedistributeTargets(world, plan);
    }

    void ClearFocus(WorldModel const& world, TeamPlan& plan)
    {
        plan.focus = FocusTarget();
        RedistributeTargets(world, plan);
    }

    void RedistributeTargets(WorldModel const& world, TeamPlan& plan)
    {
        if (sCommanderMgr.IsModuleEnabled("target"))
            TargetAssigner::Distribute(world, plan);
    }

    float HealDelayCost(WorldModel const& world, PartyMemberFacts const& target)
    {
        float const delaySec = 2.0f * sCommanderMgr.GetBotUpdateInterval() / 1000.0f;
        float const missing = float(target.maxHealth > target.health ? target.maxHealth - target.health : 0);
        float const incoming = Value::IncomingOn(world, target.guid);
        float cost = Value::Points(world, std::min(missing, incoming * delaySec));
        if (incoming * delaySec >= float(target.health))
            cost += Value::DeathPenalty(target);
        return cost;
    }

    Proposal MakeReplace(char const* source, ProposalTier tier, BotActionType type,
                         ObjectGuid target, SpellEntry const* spell)
    {
        Proposal p;
        p.tier = tier;
        p.source = source;
        p.action.type = type;
        p.action.target = target;
        p.action.spell = spell;
        return p;
    }

    void AddKillNeed(WorldModel const& world, EnemyFacts const& e, float points, char const* reason,
                     Position3 const& tieTo, ObjectGuid skip, std::vector<DutyNeed>& needs)
    {
        AddKillNeed(world, e, points, reason, tieTo, [skip](PartyMemberFacts const& m) { return m.guid != skip; }, needs);
    }

    bool QuickRanged(PartyMemberFacts const& m)
    {
        return m.isBot && !m.isPet && m.role == ROLE_RANGE_DPS && m.fillerCastMs <= uint32(Value::GCD_SEC * 1000.0f);
    }

    void AddKillNeed(WorldModel const& world, EnemyFacts const& e, float points, char const* reason,
                     Position3 const& tieTo, std::function<bool(PartyMemberFacts const&)> const& who,
                     std::vector<DutyNeed>& needs)
    {
        DutyKey const handled{ DutyKeyKind::EnemyHandled, e.guid };
        DutyNeed need;
        need.kind = DutyKind::Intercept;
        need.target = e.guid;
        need.now = true;
        need.points = points;
        need.reason = reason;
        need.blockedBy.push_back(handled);
        need.marks.push_back(handled);
        need.tieMs = uint32(PackResolver::Distance(e.pos, tieTo) * 1000.0f);
        for (PartyMemberFacts const& m : world.party)
        {
            if (!m.isBot || m.isPet || !m.DealsDamage() || !m.CanAct() || (who && !who(m)))
                continue;
            bool const ranged = m.role != ROLE_MELEE_DPS && m.role != ROLE_TANK;
            float const range = ranged ? FocusAssigner::INTERCEPT_RANGE : FocusAssigner::MELEE_INTERCEPT_RANGE;
            float const d = PackResolver::Distance(m.pos, e.pos);
            if (d > range)
                continue;
            DutyCandidate c;
            c.bot = m.guid;
            c.rank = (ranged ? KILL_NEED_RANGED_FIRST : 0.0f) - d;
            // (inside its dead zone it melees it: worth less, one it can shoot first)
            bool const deadZone = m.minAttackRangeYd > 0.0f && d - e.boundingRadius < m.minAttackRangeYd;
            c.valued = true;
            c.value = deadZone ? points * KILL_NEED_DEAD_ZONE_SHARE : points;
            need.candidates.push_back(c);
        }
        if (!need.candidates.empty())
            needs.push_back(std::move(need));
    }

    bool WaveWatch::Update(WorldModel const& world)
    {
        bool fighting = !world.enemies.empty() || !world.allies.empty();
        for (PartyMemberFacts const& m : world.party)
            fighting = fighting || (!m.isPet && m.alive && m.inCombat);
        if (fighting || !lastFightMs)
            lastFightMs = world.refreshedAtMs;
        return fighting;
    }

    uint32 WaveWatch::QuietMs(uint32 nowMs) const
    {
        return lastFightMs ? WorldTimer::getMSTimeDiff(lastFightMs, nowMs) : 0;
    }

    void WaveClock::Start(WorldModel const& world, uint32 nowMs, float const* spawnSec, uint32 count,
                          float travelSec, int (*waveOf)(EnemyFacts const&))
    {
        if (zeroMs)
            return;
        // How long ago the zero was: the largest of the sightings' (earliest zero = waves
        // expected sooner, the side where nobody is still sitting when one arrives).
        uint32 backMs = 0;
        for (std::vector<EnemyFacts> const* list : { &world.enemies, &world.targeted })
            for (EnemyFacts const& e : *list)
            {
                int const wave = waveOf(e);
                if (wave < 0 || uint32(wave) >= count)
                    continue;
                uint32 const sinceSeen = e.firstSeenMs ? WorldTimer::getMSTimeDiff(e.firstSeenMs, nowMs) : 0;
                backMs = std::max(backMs, sinceSeen + uint32((spawnSec[wave] + travelSec) * 1000.0f));
            }
        zeroMs = nowMs - backMs;
        if (!zeroMs)
            zeroMs = 1;     // (0 means "not set")
    }

    void WaveClock::State(uint32 nowMs, float const* spawnSec, uint32 count, float travelSec,
                          uint32& arrived, uint32& left, float& nextSec) const
    {
        arrived = 0;
        left = 0;
        nextSec = -1.0f;
        if (!zeroMs)
            return;
        float const elapsed = WorldTimer::getMSTimeDiff(zeroMs, nowMs) / 1000.0f;
        for (uint32 i = 0; i < count; ++i)
        {
            if (elapsed >= spawnSec[i])
                arrived = i + 1;
            // (a wave spawned and still walking in is the next to reach the party)
            if (nextSec < 0.0f && elapsed < spawnSec[i] + travelSec)
                nextSec = spawnSec[i] + travelSec - elapsed;
        }
        left = count - arrived;
    }

    Proposal MakeHealVeto(char const* source, ObjectGuid target)
    {
        Proposal p;
        p.kind = ProposalKind::Veto;
        p.tier = ProposalTier::Assigned;
        p.source = source;
        p.veto.type = VetoType::Heal;
        p.veto.target = target;
        return p;
    }
}
}
