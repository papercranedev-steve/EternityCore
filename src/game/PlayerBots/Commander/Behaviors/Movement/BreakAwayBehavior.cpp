#include "Commander/Behaviors/Movement/BreakAwayBehavior.h"
#include "Commander/Coordination/TeamPlan.h"
#include "Commander/Perception/Values/ControlValue.h"
#include "TeamBotAI.h"
#include "Map.h"
#include "SpellMgr.h"
#include "SpellEntry.h"
#include "Timer.h"
#include <algorithm>
#include <vector>

namespace Commander
{
    namespace
    {
        struct Chaser
        {
            EnemyFacts const* facts;
            Unit* unit;
        };

        // Header: holds before slows before fears.
        enum Rank : int { RANK_FEAR = 0, RANK_SLOW = 1, RANK_HOLD = 2 };

        struct Pick
        {
            SpellEntry const* spell = nullptr;
            ObjectGuid target;          // empty: around the bot
            int rank = -1;
            uint32 taken = 0;           // chasers it takes

            bool BetterThan(Pick const& o) const
            {
                return rank != o.rank ? rank > o.rank : taken > o.taken;
            }
        };

        // The spell on the chasers: an area one around the bot takes those in its radius, a
        // single target one the nearest it can be cast on.
        void Consider(TeamBotAI const* bot, std::vector<Chaser> const& chasers, SpellEntry const* spell,
                      float radius, int rank, bool fear, TeamPlan const& plan, Pick& best)
        {
            if (!spell)
                return;
            Player* me = bot->me;
            Pick p;
            p.spell = spell;
            p.rank = rank;
            if (radius > 0.0f)
            {
                if (!bot->CanTryToCastSpell(me, spell))
                    return;
                for (Chaser const& c : chasers)
                    if (me->IsWithinDistInMap(c.unit, radius) && ControlValue::Holds(spell, c.facts->entry))
                        ++p.taken;
            }
            else
            {
                float nearest = 0.0f;
                for (Chaser const& c : chasers)
                {
                    if (fear && plan.doctrine.Has(c.facts->guid, STAMP_NO_MEZ | STAMP_SWARM | STAMP_SELF_DESTRUCT))
                        continue;
                    if (!ControlValue::Holds(spell, c.facts->entry) ||
                        (spell->TargetCreatureType && !(c.unit->GetCreatureTypeMask() & spell->TargetCreatureType)) ||
                        !bot->CanTryToCastSpell(c.unit, spell))
                        continue;
                    float const d = me->GetDistance(c.unit);
                    if (!p.taken || d < nearest)
                    {
                        nearest = d;
                        p.target = c.facts->guid;
                        p.taken = 1;
                    }
                }
            }
            if (p.taken && (!best.spell || p.BetterThan(best)))
                best = p;
        }
    }

    bool BreakAwayBehavior::AppliesTo(TeamBotAI const* bot) const
    {
        return bot->GetRole() != ROLE_INVALID;
    }

    void BreakAwayBehavior::Propose(TeamBotAI const* bot, WorldModel const& world,
                                    TeamPlan const& plan, std::vector<Proposal>& out) const
    {
        RetreatPlan const& r = plan.retreat;
        if (!r.active || !r.withLeader || WorldTimer::getMSTimeDiff(r.startedMs, WorldTimer::getMSTime()) > OPENER_MS)
            return;
        Player* me = bot->me;
        PartyMemberFacts const* self = world.FindMember(me->GetObjectGuid());
        if (!self || !self->CanAct() || self->casting)
            return;

        std::vector<Chaser> chasers;
        for (EnemyFacts const& e : world.enemies)
        {
            if (e.onAllyOnly || e.victim != self->guid || e.rooted || e.crowdControlled)
                continue;
            Unit* u = me->GetMap()->GetUnit(e.guid);
            if (u && u->IsAlive() && me->IsWithinDistInMap(u, CHASER_YD))
                chasers.push_back({ &e, u });
        }
        if (chasers.empty())
            return;

        Pick best;
        for (FleeStopAbility const& a : self->fleeStops)
        {
            if (!a.ready || a.castMs || (a.holdSec <= 0.0f && a.slowPct <= 0.0f))
                continue;
            if (a.needsCombo && !self->comboPoints)
                continue;
            Consider(bot, chasers, sSpellMgr.GetSpellEntry(a.spellId), a.radius,
                     a.holdSec > 0.0f ? RANK_HOLD : RANK_SLOW, false, plan, best);
        }
        for (ControlAbility const& a : self->controls)
            if (a.ready && a.fear && !a.castMs)
                Consider(bot, chasers, sSpellMgr.GetSpellEntry(a.spellId), a.radius, RANK_FEAR, true, plan, best);
        if (!best.spell)
            return;

        Proposal p;
        p.tier = ProposalTier::Override;
        p.score = BASE_SCORE + 0.1f * best.rank + 0.01f * std::min<uint32>(best.taken, 9);
        p.source = "breakaway";
        p.reason = best.rank == RANK_HOLD ? "running off: hold the chasers" :
                   best.rank == RANK_SLOW ? "running off: slow the chasers" : "running off: fear the chasers";
        p.action.type = BotActionType::Cast;
        p.action.spell = best.spell;
        p.action.target = best.target;
        p.action.dropTarget = true;
        out.push_back(p);
    }
}
