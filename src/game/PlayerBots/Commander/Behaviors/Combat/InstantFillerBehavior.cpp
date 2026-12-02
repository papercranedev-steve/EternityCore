#include "Commander/Behaviors/Combat/InstantFillerBehavior.h"
#include "Commander/Behaviors/Combat/ThreatBehavior.h"
#include "Commander/Classes/ClassKit.h"
#include "Commander/Coordination/TeamPlan.h"
#include "Commander/Perception/Forecast/FinishForecast.h"
#include "Commander/Perception/Values/DamageSpellValue.h"
#include "Commander/Perception/WorldModel.h"
#include "TeamBotAI.h"
#include "Map.h"
#include "SpellEntry.h"
#include "Timer.h"

namespace Commander
{
    namespace
    {
        // The area phase counts on the bot's global cooldown (header "Not when").
        bool AreaCountsOn(AreaPlan const& area, ObjectGuid bot)
        {
            return area.IsCaster(bot) || area.Reserves(bot) || area.KeepsRoom(bot);
        }

        bool AnyOnMe(WorldModel const& world, ObjectGuid self)
        {
            for (EnemyFacts const& e : world.enemies)
                if (e.acting && !e.crowdControlled && e.victim == self)
                    return true;
            return false;
        }
    }

    bool InstantFillerBehavior::AppliesTo(TeamBotAI const* bot) const
    {
        return bot->Kit().InstantFiller() != nullptr;
    }

    void InstantFillerBehavior::Propose(TeamBotAI const* bot, WorldModel const& world,
                                        TeamPlan const& plan, std::vector<Proposal>& out) const
    {
        Player* me = bot->me;
        if (!world.InFight(me->IsInCombat()) || me->IsNonMeleeSpellCasted(false, false, true))
            return;
        SpellEntry const* shot = bot->Kit().InstantFiller();
        SpellEntry const* filler = bot->Kit().Filler();
        PartyMemberFacts const* self = world.FindMember(me->GetObjectGuid());
        if (!shot || !filler || !self || !self->CanAct() || self->silenced)
            return;
        Unit* victim = me->GetVictim();
        if (!victim || !victim->IsAlive())
            return;
        EnemyFacts const* e = world.FindEnemy(victim->GetObjectGuid());
        if (!e || e->onAllyOnly || !e->acting)
            return;
        if (AreaCountsOn(plan.area, self->guid) || AnyOnMe(world, self->guid))
            return;

        uint32 const nowMs = WorldTimer::getMSTime();
        uint32 const since = WorldTimer::getMSTimeDiff(world.refreshedAtMs, nowMs);
        bool const walking = bot->IsMovementHeld() && me->IsMoving();
        bool const tooLate = !walking && self->fillerCastMs &&
                             FinishForecast::Finished(world, *e, self->guid, since + FinishForecast::FillerLandMs(*self, *e)) &&
                             !FinishForecast::Finished(world, *e, self->guid, since);
        if (!walking && !tooLate)
            return;
        if (ThreatBehavior::DamageNearAggro(bot, world, plan, e->guid))
            return;
        if (!me->IsWithinLOSInMap(victim) || !bot->CanTryToCastSpell(victim, shot))
            return;
        DamageSpellValue::Rating const r = DamageSpellValue::Rate(me, world, victim, shot, filler, nowMs);
        if (!r.known || r.landed <= 0.0f || r.points <= 0.0f)
            return;

        Proposal p;
        p.tier = ProposalTier::Routine;
        p.source = "instantfiller";
        p.reason = walking ? "walking: an instant instead of nothing" : "its filler would land on nothing: an instant";
        p.action.type = BotActionType::Cast;
        p.action.spell = shot;
        p.action.target = e->guid;
        p.SetValue(r.points, 0.0f);
        out.push_back(p);
    }
}
