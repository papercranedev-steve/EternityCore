#include "Commander/Behaviors/Support/DispelBehavior.h"
#include "Commander/Classes/ClassKit.h"
#include "Commander/Coordination/TeamPlan.h"
#include "Commander/Perception/WorldModel.h"
#include "Commander/Perception/Values/ManaWorth.h"
#include "Commander/Perception/Values/ValueModel.h"
#include "TeamBotAI.h"
#include "Map.h"
#include "Spell.h"
#include "SpellMgr.h"
#include "SpellEntry.h"

namespace Commander
{
    bool DispelBehavior::AppliesTo(TeamBotAI const* bot) const
    {
        return bot->Kit().CanDispel();
    }

    void DispelBehavior::Propose(TeamBotAI const* bot, WorldModel const& world,
                                 TeamPlan const& plan, std::vector<Proposal>& out) const
    {
        Player* me = bot->me;
        ObjectGuid const self = me->GetObjectGuid();
        PartyMemberFacts const* myFacts = world.FindMember(self);
        if (!myFacts)
            return;

        for (DispelDuty const& d : plan.dispels)
        {
            if (d.bot != self)
                continue;
            SpellEntry const* spell = sSpellMgr.GetSpellEntry(d.spellId);
            Unit* target = me->GetMap()->GetUnit(d.target);
            if (!spell || !target || !target->IsAlive() || !target->HasAura(d.auraSpellId) ||
                !me->IsWithinLOSInMap(target) || !bot->CanTryToCastSpell(target, spell))
                continue;

            Proposal p;
            p.tier = d.control || d.manaCritical ? ProposalTier::Urgent : ProposalTier::Assigned;
            p.source = "dispel";
            p.reason = d.control ? "assigned: member cannot act"
                     : d.manaCritical ? "assigned: drains mana the healer needs" : "assigned";
            p.action.type = BotActionType::Cast;
            p.action.target = d.target;
            p.action.spell = spell;
            // A global cooldown and its mana (as the heal orders it competes with; user 2026-11-29).
            float cost = Value::LostAction(world, *myFacts, Value::GCD_SEC);
            if (Powers(spell->powerType) == POWER_MANA)
                cost += ManaWorth::Points(world, *myFacts, float(Spell::CalculatePowerCost(spell, me)));
            p.SetValue(d.points, cost);
            out.push_back(p);
        }
    }

    bool DispelBehavior::WantsTickNow(TeamBotAI const* bot, WorldModel const& /*world*/, TeamPlan const& plan) const
    {
        ObjectGuid const self = bot->me->GetObjectGuid();
        for (DispelDuty const& d : plan.dispels)
            if (d.bot == self && (d.control || d.manaCritical))
                return true;
        return false;
    }
}
