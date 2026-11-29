#include "Commander/Behaviors/Combat/KillShotBehavior.h"
#include "Commander/Behaviors/Combat/ThreatBehavior.h"
#include "Commander/Classes/ClassKit.h"
#include "Commander/Coordination/TeamPlan.h"
#include "Commander/Perception/Values/DamageSpellValue.h"
#include "Commander/Perception/Values/ValueModel.h"
#include "Commander/Perception/WorldModel.h"
#include "TeamBotAI.h"
#include "DamageSpells.h"
#include "Map.h"
#include "SpellEntry.h"
#include "Timer.h"
#include <algorithm>

namespace Commander
{
    namespace
    {
        // What `enemy` would still do until it dies without the hit (header).
        float AvoidedLoss(WorldModel const& world, EnemyFacts const& enemy, ObjectGuid self, uint32 nowMs)
        {
            PartyMemberFacts const* victim = world.FindMember(enemy.victim);
            if (!victim || !victim->alive)
                return 0.0f;
            uint32 const since = WorldTimer::getMSTimeDiff(world.refreshedAtMs, nowMs);
            uint32 const horizon = since + uint32(KillShotBehavior::HORIZON_SEC * 1000.0f);
            uint32 const death = DamageSpellValue::DeathMs(world, enemy, self, since, horizon);
            float const liveSec = death
                ? float(death > since ? death - since : 0) / 1000.0f
                : std::min(KillShotBehavior::HORIZON_SEC, Value::EnemyTimeToDie(world, enemy));
            if (liveSec <= 0.0f)
                return 0.0f;
            return Value::HitLoss(world, enemy, *victim, liveSec) + Value::HarassLoss(world, enemy, *victim, liveSec);
        }
    }

    bool KillShotBehavior::AppliesTo(TeamBotAI const* bot) const
    {
        return bot->Kit().KillShot() != nullptr;
    }

    void KillShotBehavior::Propose(TeamBotAI const* bot, WorldModel const& world,
                                   TeamPlan const& plan, std::vector<Proposal>& out) const
    {
        Player* me = bot->me;
        if (!world.InFight(me->IsInCombat()))
            return;
        SpellEntry const* shot = bot->Kit().KillShot();
        SpellEntry const* filler = bot->Kit().Filler();
        PartyMemberFacts const* self = world.FindMember(me->GetObjectGuid());
        if (!shot || !filler || !self || !self->CanAct() || self->silenced)
            return;

        uint32 const nowMs = WorldTimer::getMSTime();
        float const cost = Value::LostAction(world, *self, DamageSpells::BusySec(me, shot));
        EnemyFacts const* best = nullptr;
        float bestBenefit = 0.0f;
        for (EnemyFacts const& e : world.enemies)
        {
            if (e.onAllyOnly || !e.acting)
                continue;
            Unit* unit = me->GetMap()->GetUnit(e.guid);
            if (!unit || !unit->IsAlive())
                continue;
            float const hit = DamageSpells::EstimateDirect(me, unit, shot);
            float const health = float(unit->GetHealth());
            if (hit <= 0.0f || health > hit)
                continue;
            if (health > hit * SURE_KILL_SHARE && ThreatBehavior::DamageNearAggro(bot, world, plan, e.guid))
                continue;
            if (!me->IsWithinLOSInMap(unit) || !bot->CanTryToCastSpell(unit, shot))
                continue;
            DamageSpellValue::Rating const r = DamageSpellValue::Rate(me, world, unit, shot, filler, nowMs);
            if (!r.known || r.landed <= 0.0f)
                continue;
            float const benefit = r.points + AvoidedLoss(world, e, self->guid, nowMs);
            if (best && benefit <= bestBenefit)
                continue;
            best = &e;
            bestBenefit = benefit;
        }
        if (!best)
            return;

        Proposal p;
        p.tier = ProposalTier::Routine;
        p.source = "killshot";
        p.reason = "kills an enemy that is almost dead";
        p.action.type = BotActionType::Cast;
        p.action.spell = shot;
        p.action.target = best->guid;
        p.SetValue(bestBenefit, cost);
        out.push_back(p);
    }
}
