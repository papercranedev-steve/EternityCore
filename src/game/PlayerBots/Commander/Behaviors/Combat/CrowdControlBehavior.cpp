#include "Commander/Behaviors/Combat/CrowdControlBehavior.h"
#include "Commander/Classes/ClassKit.h"
#include "Commander/Coordination/TeamPlan.h"
#include "Commander/Coordination/Situation/Pull/PullControl.h"
#include "Commander/Behaviors/Movement/RangedSpot.h"
#include "Commander/Perception/Spatial/PackResolver.h"
#include "Commander/Perception/Spatial/PositionField.h"
#include "Commander/Perception/Spatial/SafeRoute.h"
#include "Commander/Perception/Values/Exposure.h"
#include "Commander/Perception/Values/SpotCost.h"
#include "Commander/Perception/Values/ValueModel.h"
#include "Commander/Perception/WorldModel.h"
#include "Commander/Trace/Trace.h"
#include "TeamBotAI.h"
#include "Map.h"
#include "Spell.h"
#include "SpellEntry.h"
#include "SpellMgr.h"
#include "Timer.h"

namespace Commander
{
    bool CrowdControlBehavior::AppliesTo(TeamBotAI const* bot) const
    {
        for (SpellEntry const* s : bot->Kit().Controls())
            if (s)
                return true;
        return false;
    }

    namespace
    {
        Position3 PositionOf(WorldObject const* obj)
        {
            Position3 p;
            p.x = obj->GetPositionX();
            p.y = obj->GetPositionY();
            p.z = obj->GetPositionZ();
            return p;
        }

        // This bot walks to Sap the opening target before the tank pulls (PullControl.h).
        bool IsSapper(TeamBotAI const* bot, TeamPlan const& plan)
        {
            PullControlPlan const& opening = plan.pull.control;
            return opening.Active() && opening.beforeOpener && !opening.landed &&
                   opening.bot == bot->me->GetObjectGuid() && plan.pull.phase == PullPhase::Approach &&
                   !bot->me->IsInCombat();
        }

        Proposal Opening(char const* reason, BotActionType type)
        {
            Proposal p;
            p.tier = ProposalTier::Assigned;
            p.source = "cc";
            p.reason = reason;
            p.score = 5.0f;
            p.action.type = type;
            return p;
        }
    }

    bool CrowdControlBehavior::TakesOver(Takeover what, TeamBotAI const* bot, WorldModel const& /*world*/,
                                         TeamPlan const& plan) const
    {
        return what == Takeover::Stealth && IsSapper(bot, plan);
    }

    void CrowdControlBehavior::ProposeSap(TeamBotAI const* bot, TeamPlan const& plan,
                                          PartyMemberFacts const& self, std::vector<Proposal>& out) const
    {
        Player* me = bot->me;
        PullControlPlan const& opening = plan.pull.control;
        // Cast: stay put until the fight starts (out of stealth now; the plan sees the Sap at
        // its next pack refresh, the live aura counts at once).
        Unit* target = me->GetMap()->GetUnit(opening.target);
        if (opening.landed || (target && target->HasAura(opening.spellId)))
        {
            out.push_back(Opening("opening sap: wait for the pull", BotActionType::Hold));
            return;
        }
        if (!me->HasAuraType(SPELL_AURA_MOD_STEALTH))
        {
            SpellEntry const* stealth = bot->Kit().Stealth();
            if (!stealth || !bot->CanTryToCastSpell(me, stealth))
                return;     // PullControl drops it when the walk does not start in time
            Proposal p = Opening("opening sap: stealth", BotActionType::Cast);
            p.action.spell = stealth;
            p.action.target = me->GetObjectGuid();
            out.push_back(p);
            return;
        }
        float const left = PackResolver::Distance(self.pos, opening.spot);
        if (left > PullControl::ARRIVED_YD && !(bot->IsMovementHeld() && me->IsMoving()))
        {
            Proposal p = Opening("opening sap: sneak to the spot", BotActionType::MoveTo);
            p.action.x = opening.spot.x;
            p.action.y = opening.spot.y;
            p.action.z = opening.spot.z;
            p.action.holdMs = uint32(left / PullControl::STEALTH_WALK_YD_PER_SEC * 1000.0f) + 1000;
            out.push_back(p);
            return;
        }
        SpellEntry const* sap = sSpellMgr.GetSpellEntry(opening.spellId);
        if (left <= PullControl::ARRIVED_YD && sap && target && target->IsAlive() && !target->IsInCombat() &&
            me->IsWithinLOSInMap(target) && bot->CanTryToCastSpell(target, sap))
        {
            Proposal p = Opening("opening sap: cast", BotActionType::Cast);
            p.action.spell = sap;
            p.action.target = opening.target;
            out.push_back(p);
            return;
        }
        out.push_back(Opening("opening sap: wait at the spot", BotActionType::Hold));
    }

    void CrowdControlBehavior::ProposeApproach(TeamBotAI const* bot, WorldModel const& world, PartyMemberFacts const& self,
                                               ControlDuty const& duty, Unit const* target, float range,
                                               std::vector<Proposal>& out) const
    {
        Player* me = bot->me;
        ProposalTier const tier = duty.task ? ProposalTier::Urgent : ProposalTier::Assigned;
        // A walk under way (this module's or another's): keep walking, a new search every tick
        // would turn it around.
        if (bot->IsMovementHeld() && me->IsMoving())
        {
            Proposal p;
            p.tier = tier;
            p.source = "cc";
            p.reason = "control out of range or sight: keep walking";
            p.action.type = BotActionType::KeepWalking;
            p.SetValue(duty.points, 0.0f);
            out.push_back(p);
            return;
        }
        if (!world.field || !world.field->sight)
            return;     // built while the party fights (PositionFieldBuilder)

        Position3 const here = PositionOf(me);
        Position3 const at = PositionOf(target);
        SafeRoute::IdleCreatures const idle(me);
        std::vector<EnemyFacts const*> const turnable = Exposure::Turnable(world, self.guid);
        RangedSpot::Query q;
        q.at = at;
        q.minYd = 0.0f;
        q.maxYd = std::max(1.0f, range - APPROACH_RANGE_MARGIN_YD) + target->GetCombatReach();
        q.turnable = &turnable;
        q.unsafe = idle.ArrivingAt(at).Near(here);
        q.mayTighten = true;
        uint32 budget = APPROACH_SIGHT_CHECKS;
        RangedSpot::Result found;
        if (!RangedSpot::Find(me, world, self, idle, q, budget, found))
        {
            if (Trace::On())
                Trace::Emit("cc", Trace::Format("%s: control out of range or sight, no spot to cast it from", me->GetName()),
                    Trace::Format("{\"bot\":\"%s\",\"enemy\":\"%s\",\"cells\":%u,\"checked\":%u,%s}",
                        Trace::Guid(me->GetObjectGuid()).c_str(), Trace::Guid(duty.enemy).c_str(),
                        uint32(found.cells), found.checked, found.why.Json().c_str()));
            return;
        }
        RangedSpot::Spot const& s = found.spot;
        Proposal p;
        p.tier = tier;
        p.source = "cc";
        p.reason = duty.task ? "doctrine hold: walk into range of the control" : "assigned: walk into range of the control";
        p.action.type = BotActionType::MoveTo;
        p.action.x = s.pos.x;
        p.action.y = s.pos.y;
        p.action.z = s.pos.z;
        p.action.holdMs = uint32(s.walkSec * 1000.0f) + APPROACH_HOLD_EXTRA_MS;
        // Worth the duty (the brain priced the walk in its reach), less the walk.
        p.SetValue(duty.points, SpotCost::Walk(world, self, s.walkSec));
        out.push_back(p);
    }

    bool CrowdControlBehavior::ProposePatrolHold(TeamBotAI const* bot, WorldModel const& world, TeamPlan const& plan,
                                                 PartyMemberFacts const& self, std::vector<Proposal>& out) const
    {
        PatrolHoldPlan const& h = plan.patrolHold;
        if (!h.active || h.bot != self.guid)
            return false;
        Player* me = bot->me;
        Map* map = me->GetMap();
        Unit* patrol = map->GetUnit(h.patrol);
        SpellEntry const* spell = sSpellMgr.GetSpellEntry(h.spellId);
        if (!patrol || !patrol->IsAlive() || !spell)
            return false;
        auto const make = [](char const* reason, BotActionType type)
        {
            Proposal p;
            p.tier = ProposalTier::Urgent;
            p.source = "cc";
            p.reason = reason;
            p.score = 5.0f;
            p.action.type = type;
            return p;
        };

        float range = 0.0f;
        for (ControlAbility const& a : self.controls)
            if (a.spellId == h.spellId)
                range = a.maxRange;
        PullPhase const phase = plan.pull.phase;
        bool const fightOn = world.HasPartyEnemy() || phase == PullPhase::Return || phase == PullPhase::Settle;
        Position3 at;
        at.x = patrol->GetPositionX();
        at.y = patrol->GetPositionY();
        at.z = patrol->GetPositionZ();
        if (fightOn && !patrol->HasAura(spell->Id) && PackResolver::Distance(at, h.fightAt) >= h.clearYd &&
            me->GetDistance(patrol) <= range && me->IsWithinLOSInMap(patrol) && bot->CanTryToCastSpell(patrol, spell))
        {
            Proposal p = make("patrol hold: cast outside the pile", BotActionType::Cast);
            p.action.spell = spell;
            p.action.target = h.patrol;
            p.action.dropTarget = true;
            out.push_back(p);
            return true;
        }

        if (h.spots.empty())
            return false;
        uint32 const now = WorldTimer::getMSTime();
        if (h.goAtMs && int32(now - h.goAtMs) < 0)
            return false;
        float const eye = 1.8f;
        Position3 const* spot = &h.spots.front();
        for (Position3 const& s : h.spots)
            if (map->isInLineOfSight(s.x, s.y, s.z + eye, h.holdAt.x, h.holdAt.y, h.holdAt.z + eye))
            {
                spot = &s;
                break;
            }
        float const left = PackResolver::Distance(self.pos, *spot);
        if (left <= PullControl::ARRIVED_YD || (bot->IsMovementHeld() && me->IsMoving()))
        {
            out.push_back(make("patrol hold: wait at the spot", BotActionType::Hold));
            return true;
        }
        Proposal p = make("patrol hold: to the spot", BotActionType::MoveTo);
        p.action.x = spot->x;
        p.action.y = spot->y;
        p.action.z = spot->z;
        p.action.holdMs = uint32(left / OPENING_WALK_YD_PER_SEC * 1000.0f) + 1000;
        out.push_back(p);
        return true;
    }

    void CrowdControlBehavior::Propose(TeamBotAI const* bot, WorldModel const& world,
                                       TeamPlan const& plan, std::vector<Proposal>& out) const
    {
        Player* me = bot->me;
        PartyMemberFacts const* self = world.FindMember(me->GetObjectGuid());
        if (!self || !self->CanAct())
            return;
        if (ProposePatrolHold(bot, world, plan, *self, out))
            return;

        // Opening controller of a pull (PullControl.h), before the fight: walk to the spot and
        // stay there (the order is renewed every tick, so following the leader does not take it away).
        PullControlPlan const& opening = plan.pull.control;
        if (opening.Active() && opening.bot == self->guid && plan.pull.phase == PullPhase::Approach &&
            !world.HasPartyEnemy())
        {
            if (opening.beforeOpener)
            {
                ProposeSap(bot, plan, *self, out);
                return;
            }
            Proposal p;
            p.tier = ProposalTier::Assigned;
            p.source = "cc";
            p.reason = "opening control: to the spot";
            p.score = 5.0f;
            float const left = PackResolver::Distance(self->pos, opening.spot);
            if (left <= PullControl::ARRIVED_YD || (bot->IsMovementHeld() && me->IsMoving()))
                p.action.type = BotActionType::Hold;
            else
            {
                p.action.type = BotActionType::MoveTo;
                p.action.x = opening.spot.x;
                p.action.y = opening.spot.y;
                p.action.z = opening.spot.z;
                p.action.holdMs = uint32(left / OPENING_WALK_YD_PER_SEC * 1000.0f) + 1000;
            }
            out.push_back(p);
            return;
        }

        // Only controlled enemies left (ControlledEnd.h): TargetAssigner gives the breaker that
        // target, TargetBehavior attacks it.

        // Cast once the party fights (the controller of an opening may not be in combat yet).
        ControlDuty const* duty = plan.FindControlFor(self->guid);
        if (!duty || !world.HasPartyEnemy())
            return;
        SpellEntry const* spell = sSpellMgr.GetSpellEntry(duty->spellId);
        if (!spell)
            return;

        // Psychic Scream and Howl of Terror are cast on the bot itself; Intimidating Shout and
        // every single target spell on the enemy (the shout's target cowers, the rest runs).
        Unit* target = nullptr;
        if (spell->rangeIndex != SPELL_RANGE_IDX_SELF_ONLY)
        {
            // The duty can be a refresh old: its own cast already on its way there (done, aura
            // not on yet; WorldModel ActiveControl::landing) is the duty done.
            Spell const* landing = me->GetCurrentSpell(CURRENT_GENERIC_SPELL);
            if (landing && landing->getState() == SPELL_STATE_DELAYED && landing->m_spellInfo->Id == spell->Id &&
                landing->m_targets.getUnitTargetGuid() == duty->enemy)
                return;
            target = me->GetMap()->GetUnit(duty->enemy);
            if (!target || !target->IsAlive() || (!duty->area && target->HasAura(spell->Id)))
                return;
            // Out of range or sight: walk to where it can cast (header "Approach").
            float const range = CombatBotBaseAI::SpellMaxRange(me, spell);
            if (!me->IsWithinLOSInMap(target) || !me->IsWithinCombatDistInMap(target, range))
            {
                ProposeApproach(bot, world, *self, *duty, target, range, out);
                return;
            }
            if (!bot->CanTryToCastSpell(target, spell))
                return;
        }
        else if (!bot->CanTryToCastSpell(me, spell))
            return;

        float const cost = Value::LostAction(world, *self, Value::GCD_SEC);
        Proposal p;
        // A doctrine hold (TacticCheck.h): the fight is not bearable without it, done first.
        p.tier = duty->task ? ProposalTier::Urgent : ProposalTier::Assigned;
        p.source = "cc";
        p.reason = duty->task ? "doctrine hold: control" : duty->area ? "assigned: area control" : "assigned: control";
        p.action.type = BotActionType::Cast;
        p.action.spell = spell;
        if (target)
            p.action.target = target->GetObjectGuid();
        p.action.dropTarget = duty->breaksOnDamage;
        p.SetValue(duty->points + cost, cost);
        out.push_back(p);
    }

    bool CrowdControlBehavior::WantsTickNow(TeamBotAI const* bot, WorldModel const& world, TeamPlan const& plan) const
    {
        // The patrol hold's controller once it should be on its way (it casts as soon as it can).
        PatrolHoldPlan const& h = plan.patrolHold;
        if (h.active && h.bot == bot->me->GetObjectGuid() &&
            (!h.goAtMs || int32(WorldTimer::getMSTime() - h.goAtMs) >= 0))
            return true;
        return world.HasPartyEnemy() && plan.FindControlFor(bot->me->GetObjectGuid()) != nullptr;
    }
}
