#include "Commander/Behaviors/Movement/RangedStanceBehavior.h"
#include "Commander/Behaviors/Movement/RangedSpot.h"
#include "Commander/Perception/Spatial/SafeRoute.h"
#include "Commander/Perception/Values/ValueModel.h"
#include "Commander/Perception/Values/Exposure.h"
#include "Commander/Perception/Values/SpotCost.h"
#include "Commander/Coordination/TeamPlan.h"
#include "Commander/Coordination/Situation/Patrol/RouteGuard.h"
#include "Commander/Perception/Spatial/PositionField.h"
#include "Commander/Perception/Spatial/SightCache.h"
#include "Commander/Perception/Values/SightMargin.h"
#include "Commander/Behaviors/Movement/JoinGamble.h"
#include "Commander/Behaviors/Combat/AreaDamageBehavior.h"
#include "Commander/Perception/Forecast/SoloFight.h"
#include "Commander/BotDirectives.h"
#include "Commander/Classes/ClassKit.h"
#include "Commander/Trace/Trace.h"
#include "TeamBotAI.h"
#include "Map.h"
#include "SpellEntry.h"
#include "SpellMgr.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace Commander
{
    namespace
    {
        using SafeRoute::Distance2d;

        Position3 PositionOf(WorldObject const* obj)
        {
            Position3 p;
            p.x = obj->GetPositionX();
            p.y = obj->GetPositionY();
            p.z = obj->GetPositionZ();
            return p;
        }

        // The area phase wants the caster at a spot it is not at yet (its cast's Move step, or
        // its prep's spots): only AreaDamageBehavior's walk takes it there.
        bool AreaSendsElsewhere(AreaPlan const& area, ObjectGuid guid, Position3 const& here)
        {
            std::vector<Position3> const* spots = nullptr;
            if (AreaCast const* c = area.CastOf(guid))
            {
                if (c->step != AreaStep::Move)
                    return false;
                spots = &c->spots;
            }
            else if (AreaPrep const* p = area.PrepOf(guid))
                spots = &p->spots;
            if (!spots || spots->empty())
                return false;
            for (Position3 const& s : *spots)
                if (Distance2d(here, s) <= AreaDamageBehavior::SPOT_REACHED_YD)
                    return false;
            return true;
        }
    }

    bool RangedStanceBehavior::AppliesTo(TeamBotAI const* bot) const
    {
        return bot->GetRole() == ROLE_RANGE_DPS;
    }

    bool RangedStanceBehavior::TakesOver(Takeover what, TeamBotAI const* bot, WorldModel const& world,
                                         TeamPlan const& plan) const
    {
        // Before the fight too (the place for the planned fight, Propose's `prepare`): else the
        // leader follow started again once the walk's hold ran out and took it back, every
        // ~1.1 s while the pull waited (Stratholme 2026-11-25, hunter and warlock).
        bool const inCombat = bot->me->IsInCombat();
        Position3 planned;
        return what == Takeover::Stance && !bot->me->GetTransport() &&
               (world.InFight(inCombat) || (!inCombat && plan.PlannedFightSpot(planned)));
    }

    void RangedStanceBehavior::Propose(TeamBotAI const* bot, WorldModel const& world,
                                       TeamPlan const& plan, std::vector<Proposal>& out) const
    {
        // The retreat owns movement (Override tier).
        if (plan.retreat.active)
            return;
        Player* me = bot->me;
        if (me->HasUnitState(UNIT_STATE_ROOT) || !bot->UsesCasterChase())
            return;
        // Hiding from a caster standing back (LureBehavior walks it).
        if (plan.HidingFor(me->GetObjectGuid()))
            return;

        // Before the fight: out of combat while the pull runs, take a place in cast range of
        // where the brain planned the tank to fight (PullPlan::PlannedFightSpot), then wait.
        bool const inCombat = me->IsInCombat();
        Position3 planned;
        bool const prepare = !inCombat && plan.PlannedFightSpot(planned);
        if (!prepare)
        {
            // In combat the pull owns movement while the tank goes out and brings the pack back.
            if (plan.pull.phase == PullPhase::Approach || plan.pull.phase == PullPhase::Return)
                return;
            if (!world.InFight(inCombat))
                return;
            // Still out of combat and told to wait by the pull (opening hold).
            if (!inCombat && plan.pull.HoldsWaiting(false))
                return;
        }

        // A MoveTo (this module's or another's) is under way: keep walking. Without a proposal
        // the rotation's first cast stops the walk (DoCastSpell -> StopMoving). Not this
        // module's walk to its place for the planned fight once the fight is on: the spot is
        // judged again by the fight's rules below (fight-20261204-203807: the mage walked on
        // for 2 s while the wolf already fought).
        uint32 const nowMs = WorldTimer::getMSTime();
        char const* const walkOwner = bot->Directives().GetMovementOwner(nowMs);
        bool const prepareWalk = !prepare && me->IsMoving() && walkOwner && !strcmp(walkOwner, PREPARE_SOURCE);
        if (bot->IsMovementHeld() && me->IsMoving() && !prepareWalk)
        {
            Proposal hold;
            hold.tier = ProposalTier::Assigned;
            hold.score = 0.0f;
            hold.source = "rangedstance";
            hold.reason = "walking to a spot, keep walking";
            hold.action.type = BotActionType::KeepWalking;
            out.push_back(hold);
            return;
        }
        if (me->IsNonMeleeSpellCasted(false, false, true))
            return;

        PartyMemberFacts const* self = world.FindMember(me->GetObjectGuid());
        if (!self || !self->CanAct())
            return;
        // The area phase places its caster (AreaSpot.h, 2026-11-12): before the fight nothing
        // here; in the fight only an idle creature's reach moves it (Urgent), not its victim
        // out of range (the spell's centre is the area phase's choice).
        bool const areaPlaces = plan.area.PlacesCaster(self->guid);
        // Its real attack range while a lasting aura is up (StandLoss.h), else CAST_RANGE / MAX_RADIUS.
        float const castRange = StandLoss::CastRange(world, *self);
        float const maxRadius = StandLoss::RangedMaxYd(world, *self);
        if (areaPlaces && prepare)
            return;
        Position3 const here = PositionOf(me);
        Position3 at;               // what the bot must reach: its victim, or the planned fight spot
        ObjectGuid atGuid;          // the victim (empty before the fight)
        float atReach = 0.0f;
        bool inReach = false;
        // Its attack's dead zone (hunter Auto Shot, ClassKit::MinAttackRange): a spot this close
        // to the victim's edge is out of reach too (user 2026-11-15), cells start beyond it.
        float const deadZone = bot->Kit().MinAttackRange();
        bool inDeadZone = false;
        if (prepare)
        {
            at = planned;
            inDeadZone = deadZone > 0.0f && Distance2d(here, at) < deadZone;
            bool const inRange = Distance2d(here, at) <= CAST_RANGE && !inDeadZone;
            inReach = inRange && SightCache::Live(me, here, at);
            if (inRange && !inReach && world.field && world.field->sight)
                world.field->sight->MarkStandFailed(me, at);    // (below)
        }
        else
        {
            // No victim yet: the target the brain gave it. TargetBehavior only attacks it in
            // range and sight, so without this the bot stood where it was (it no longer follows
            // the leader during the party's fight).
            Unit* victim = me->GetVictim();
            if (!victim)
                if (TargetDuty const* duty = plan.FindTargetFor(me->GetObjectGuid()))
                    victim = me->GetMap()->GetUnit(duty->enemy);
            if (!victim || !victim->IsAlive())
                return;
            // It comes for the bot: running from melee is the escape and kite modules' job.
            if (victim->GetVictim() == me)
                return;
            at = PositionOf(victim);
            atGuid = victim->GetObjectGuid();
            atReach = victim->GetCombatReach();
            // (the spell's line: SightCache::Live)
            float const distance = me->GetCombatDistance(victim);
            inDeadZone = deadZone > 0.0f && distance < deadZone;
            inReach = distance <= castRange && !inDeadZone && SightCache::Live(me, here, at);
            // In range but the line fails where it stands (not walking, above): the spot search
            // does not take this cell again for this victim (SightCache::StandFailed,
            // stockade-20261125-221620).
            if (!inReach && distance <= castRange && !inDeadZone && world.field && world.field->sight)
                world.field->sight->MarkStandFailed(me, at);
        }

        // The backup (user rule: other duties may fail): the area phase sends it to a spot and
        // it is out of its victim's reach here. If the area phase's walk does not come (no spot
        // passes its map checks), the stance walks it into reach, at Routine tier: any proposal
        // of the area phase (Assigned) hides it. Before 2026-11-26 the stance left it there:
        // a warlock out of combat stood 50 yd back for 137 s (strat-20261126-224508).
        bool const backup = areaPlaces && !inReach && AreaSendsElsewhere(plan.area, self->guid, here);
        bool const placed = areaPlaces && !backup;

        SafeRoute::IdleCreatures idle(me);
        // Before the fight the planned pull's own creatures come anyway: their reach only means
        // the fight may start on this bot a moment early. That costs nothing when it wins that
        // fight alone (SoloFight::OfAll, user 2026-12-04: the stance by its own death, as the
        // exposure in the fight; fight-20261204-203807: a level 11 mage walked 12 yd back out
        // of a level 5 wolf's reach + wander circle before the tank charged it). Other
        // creatures' reach still counts.
        if (prepare && SoloFight::OfAll(world, *self, plan.pull.expected, SoloFight::ENTER_MARGIN).wins)
            idle.Ignore(plan.pull.expected);
        // In the fight a circle covering the victim's spot counts only closer than the victim
        // (FieldSpots.h): a spot taken by that rule is not left again next tick.
        bool const unsafe = (prepare ? idle : idle.ArrivingAt(at)).Near(here);
        // Resting is waiting too (as PullBehavior's hold): the walk to the place (Assigned, above
        // the rest) would stand it up while the pull waits for its mana, again each time the
        // planned spot moves (strat-20261125: the pull waited 84 s for a hunter at 12% mana with
        // water in its bags). It walks once RestBehavior gets it up.
        if (prepare && !unsafe && bot->IsResting())
        {
            bot->KeepPlaceUnreachable();
            return;
        }
        // The enemies' exposure (2026-11-10, user: squishy casters stand well back;
        // Perception/Values/Exposure.h). Not before the fight, not for the area caster: the
        // area phase picked where it casts from.
        bool const useExposure = !prepare && !placed;
        std::vector<EnemyFacts const*> const turnable =
            useExposure ? Exposure::Turnable(world, self->guid) : std::vector<EnemyFacts const*>();
        // The enemies' melee is every enemy fighting us, not only those that may turn (their
        // cleaves and area spells; Exposure::Turnable is narrower since 2026-12-03).
        std::vector<EnemyFacts const*> const fighting =
            useExposure ? Exposure::Fighting(world, self->guid) : std::vector<EnemyFacts const*>();
        float gapHere = 1000.0f;
        for (EnemyFacts const* e : fighting)
            gapHere = std::min(gapHere, Exposure::Gap(*e, here));
        bool const danger = gapHere < DANGER_ENEMY_GAP;
        float const exposureHere = Exposure::LossAt(world, *self, turnable, here);
        if (!world.field || !world.field->sight)
            return;     // built while the party fights or a pull runs (PositionFieldBuilder)
        // Sight checks not kept yet, this tick (cells and the margin's points together).
        uint32 budget = MAX_SIGHT_CHECKS;
        // How narrowly a spot sees the victim (Perception/Values/SightMargin.h, 2026-11-14), in
        // the fight like the exposure.
        std::vector<Position3> const points =
            useExposure ? SightMargin::Points(world, at, atGuid, self->guid) : std::vector<Position3>();
        float const sightHere = inReach ? SightMargin::LossAt(world, *self, *world.field, points, here) : 0.0f;
        // With the healer while a lasting aura is up (StandLoss::GuardedHealer), in the fight
        // like the exposure.
        PartyMemberFacts const* const guard = useExposure ? StandLoss::GuardedHealer(world, *self) : nullptr;
        float const speed = std::max(1.0f, me->GetSpeed(MOVE_RUN));
        float const guardHere = guard ? SpotCost::Walk(world, *self, StandLoss::GuardWalkYd(*guard, here) *
                                                                      RangedSpot::PATH_FACTOR / speed) : 0.0f;
        // Near the boss module's place for the ranged (BossLayout::rangedAt), in the fight like
        // the exposure, and before it (the pull's layout: arugal-20261130-165353, the mages
        // waited on a ledge 56 yd of walking from the place they fight at).
        BossLayout const* const layout = (useExposure || prepare) ? plan.FightLayout() : nullptr;
        RangedSpot::Query anchorQuery;
        if (layout)
        {
            anchorQuery.anchor = &layout->rangedAt;
            anchorQuery.anchorFreeYd = BossLayout::RANGED_FREE_YD;
        }
        float const anchorHere = layout ? SpotCost::Walk(world, *self, RangedSpot::AnchorWalkYd(anchorQuery, here) *
                                                                         RangedSpot::PATH_FACTOR / speed) : 0.0f;
        // In reach of an enemy's interrupt aimed at a random caster (StandLoss::LockoutLoss,
        // Tortheldrin's Counterspell), in the fight like the exposure.
        float const lockoutHere = useExposure ? StandLoss::LockoutLoss(world, *self, here, StandLoss::RangedHorizonSec(world)) : 0.0f;
        // The caster of its planned interrupt duty in the interrupt's reach (header), in the
        // fight like the exposure.
        StandLoss::InterruptReach interruptReach;
        bool hasInterruptReach = false;
        if (useExposure)
            for (InterruptDuty const& d : plan.interrupts)
            {
                if (d.castingNow || d.primary != self->guid)
                    continue;
                EnemyFacts const* caster = world.FindEnemy(d.enemy);
                if (!caster)
                    continue;
                for (InterruptAbility const& a : self->interrupts)
                    if (a.spellId == d.primarySpellId)
                    {
                        interruptReach.at = caster->pos;
                        interruptReach.reachYd = std::max(1.0f, a.maxRange + caster->boundingRadius - INTERRUPT_RANGE_MARGIN_YD);
                        interruptReach.castSec = d.plannedCastSec;
                        interruptReach.points = d.points;
                        hasInterruptReach = true;
                    }
                if (hasInterruptReach)
                    break;
            }
        float const interruptHere = hasInterruptReach ? StandLoss::InterruptReachLoss(world, *self, interruptReach, here) : 0.0f;
        float const lossHere = exposureHere + sightHere + guardHere + anchorHere + lockoutHere + interruptHere;
        // The spot here is still good (header "When"): a cell must save more than the margin.
        // (in the enemies' melee: not valid, the exposure no longer prices every enemy there)
        bool const hereValid = !unsafe && !danger && (inReach || placed);
        float const margin = SpotCost::Walk(world, *self, MOVE_MARGIN_SEC);
        if (hereValid && lossHere <= margin)
        {
            bot->ClearPlaceUnreachable();
            // The walk to the place for the planned fight goes on into the fight: stop it here,
            // the rest of the walk saved for casting (header "Before the fight").
            if (prepareWalk)
            {
                Proposal stop;
                stop.tier = ProposalTier::Assigned;
                stop.source = PREPARE_SOURCE;
                stop.reason = "the fight is on: the spot here is good, stop the walk to the planned place";
                stop.action.type = BotActionType::StopMove;
                float const restSec = float(bot->Directives().GetMovementHoldRemaining(nowMs)) / 1000.0f;
                stop.SetValue(SpotCost::Walk(world, *self, restSec), 0.0f);
                out.push_back(stop);
                return;
            }
            // The area phase holds its caster out of the victim's reach: say so (the stance
            // leaves it there, the area phase moves it).
            if (placed && !inReach && !prepare && Trace::On())
                Trace::Emit("stance", Trace::Format("%s: victim out of reach, the area phase places it (ranged)", me->GetName()),
                    Trace::Format("{\"bot\":\"%s\",\"active\":%s}", Trace::Guid(me->GetObjectGuid()).c_str(),
                                  plan.area.CastBy(self->guid) ? "true" : "false"));
            return;
        }

        // The spot search (RangedSpot.h, the order of the header's "Where").
        RangedSpot::Query q;
        q.at = at;
        q.atGuid = atGuid;
        // Cells from the victim's edge: beyond the dead zone (DEAD_ZONE_MARGIN), up to MAX_RADIUS.
        q.minYd = deadZone > 0.0f ? deadZone + DEAD_ZONE_MARGIN + atReach : 0.0f;
        q.maxYd = (prepare ? PREPARE_MAX_RADIUS : maxRadius) + atReach;
        q.prepare = prepare;
        // (how long we stay: before the fight the pull's estimate, RouteGuard.h)
        q.staySec = RouteGuard::StaySec(world, plan);
        q.turnable = &turnable;
        q.points = &points;
        q.guard = guard;
        q.anchor = anchorQuery.anchor;
        q.anchorFreeYd = anchorQuery.anchorFreeYd;
        q.lockout = useExposure;
        q.interrupt = hasInterruptReach ? &interruptReach : nullptr;
        q.unsafe = unsafe;
        // The hard line (SafeRoute::TIGHT_MARGIN): in the fight, the victim out of range or sight
        // and no cell on the preferred line (stockade-20261114-203133: the mage stood in the
        // corridor while the tank fought in a cell, the opposite cell's margin closed its door).
        // A spot taken on the hard line is in the margin (`unsafe` next tick): the walk out goes
        // only to a cell that still sees the victim, so it does not walk back out.
        q.mayTighten = !prepare && !inReach && !placed;
        q.hereValid = hereValid;
        q.lossHere = lossHere;
        q.margin = margin;
        // Its control duty's target stays in the control's range (header "Where"): a spot out of
        // it sent the mage 39 yd from the sheep it had to renew (kromcrush-20261129-213515).
        // No such cell: any cell (the control module walks it back in range).
        Position3 controlAt;
        float controlYd = 0.0f;
        if (!prepare)
            if (ControlDuty const* duty = plan.FindControlFor(self->guid))
                if (SpellEntry const* spell = sSpellMgr.GetSpellEntry(duty->spellId))
                    if (spell->rangeIndex != SPELL_RANGE_IDX_SELF_ONLY)
                        if (Unit* held = me->GetMap()->GetUnit(duty->enemy))
                            if (held->IsAlive())
                            {
                                controlAt = PositionOf(held);
                                controlYd = std::max(1.0f, CombatBotBaseAI::SpellMaxRange(me, spell) -
                                                           CONTROL_RANGE_MARGIN_YD) + held->GetCombatReach();
                            }
        // Out of the enemies' melee (DANGER_ENEMY_GAP; header "Where"): since the exposure only
        // prices the enemies that may turn, a cell next to another enemy would cost nothing and
        // be left Urgent on the next tick. No such cell: any cell.
        auto const outOfMelee = [&fighting](RangedSpot::Spot const& s)
        {
            for (EnemyFacts const* e : fighting)
                if (Exposure::Gap(*e, s.pos) < DANGER_ENEMY_GAP)
                    return false;
            return true;
        };
        if (controlYd > 0.0f)
            q.keep = [controlAt, controlYd, outOfMelee](RangedSpot::Spot const& s)
                     { return Distance2d(s.pos, controlAt) <= controlYd && outOfMelee(s); };
        else if (!fighting.empty())
            q.keep = outOfMelee;
        RangedSpot::Result found;
        bool spotFound = RangedSpot::Find(me, world, *self, idle, q, budget, found);
        if (!spotFound && controlYd > 0.0f && !fighting.empty())
        {
            q.keep = outOfMelee;
            spotFound = RangedSpot::Find(me, world, *self, idle, q, budget, found);
        }
        if (!spotFound && q.keep)
        {
            q.keep = nullptr;
            spotFound = RangedSpot::Find(me, world, *self, idle, q, budget, found);
        }
        if (spotFound)
        {
            RangedSpot::Spot const& s = found.spot;
            float const walkSec = s.walkSec;
            Proposal p;
            p.source = prepare ? PREPARE_SOURCE : "rangedstance";
            p.action.type = BotActionType::MoveTo;
            p.action.x = s.pos.x;
            p.action.y = s.pos.y;
            p.action.z = s.pos.z;
            p.action.holdMs = uint32(walkSec * 1000.0f) + HOLD_EXTRA_MS;
            if (unsafe || danger)
            {
                // A constraint: never stand where an idle pack would come, nor in the enemies'
                // melee (their cleaves and area spells, an instant hit when one turns).
                p.tier = ProposalTier::Urgent;
                p.reason = unsafe ? "an idle creature would attack here" : "standing in the enemies' melee";
                p.score = -walkSec;
            }
            else if (prepare)
            {
                // Nothing to do before the fight: the walk costs nothing now and saves walking
                // it once the fight is on (its part of the planned fight, FightLoad estimate).
                float const incoming = std::max(world.rates.incomingDps, plan.pull.expectedIncomingDps);
                p.tier = ProposalTier::Assigned;
                p.reason = "take a place for the planned fight";
                p.SetValue(Value::ContributionPerSecAt(world, *self, incoming) * walkSec, 0.0f);
            }
            else
            {
                p.tier = backup ? ProposalTier::Routine : ProposalTier::Assigned;
                p.reason = backup ? "victim out of reach, no walk of the area phase" :
                           inDeadZone ? "inside the minimum range of its attack" :
                           !inReach ? (found.tight ? "victim out of range or sight (spot on the hard line)" : "victim out of range or sight") :
                           interruptHere - s.interrupt > std::max({ lockoutHere - s.lockout, guardHere - s.guard, sightHere - s.sight, exposureHere - s.exposure }) ?
                               "out of reach of its interrupt duty" :
                           lockoutHere - s.lockout > std::max({ guardHere - s.guard, sightHere - s.sight, exposureHere - s.exposure }) ?
                               "in reach of an enemy's interrupt" :
                           guardHere - s.guard > std::max(sightHere - s.sight, exposureHere - s.exposure) ? "stand with the healer" :
                           sightHere - s.sight > exposureHere - s.exposure ? "sees the victim only narrowly" : "too close to the enemies";
                // Out of reach: it cannot do its job for the rest of the fight (SpotCost::OutOfReach),
                // less its first cast once there: a walk that leaves no time for one lands
                // nothing (header "Short fights", 2026-12-02).
                // Plus the exposure, sight margin, walk to the healer and interrupt reach it saves;
                // the exposure and sight margin only for as long as the fight lasts.
                float const firstHitSec = float(self->fillerCastMs) / 1000.0f;
                float benefit = inReach ? 0.0f : std::max(0.0f, SpotCost::OutOfReach(world, *self) -
                                                                Value::LostAction(world, *self, firstHitSec));
                float const shortFight = std::min(1.0f, Value::FightRemainingSec(world) / SHORT_FIGHT_HORIZON_SEC);
                benefit += std::max(0.0f, (exposureHere - s.exposure + sightHere - s.sight) * shortFight +
                                          guardHere - s.guard + anchorHere - s.anchor +
                                          lockoutHere - s.lockout + interruptHere - s.interrupt);
                p.SetValue(benefit, SpotCost::Walk(world, *self, walkSec));
            }
            out.push_back(p);
            bot->ClearPlaceUnreachable();
            return;
        }
        // Before the fight no way to a place for it: reported upwards (TeamBotAI::
        // ReportPlaceUnreachable), RestBehavior lets it rest where it stands. Not while the sight
        // budget ran out (the next ticks go on with the cells).
        if (prepare && !found.why.budget)
        {
            bot->ReportPlaceUnreachable(at.x, at.y, at.z);
            if (Trace::On())
                Trace::Emit("stance", Trace::Format("%s: no way to the planned fight spot (ranged)", me->GetName()),
                    Trace::Format("{\"bot\":\"%s\",\"cells\":%u,\"checked\":%u,\"yd\":%.1f,%s}",
                        Trace::Guid(me->GetObjectGuid()).c_str(), uint32(found.cells), found.checked,
                        Distance2d(here, at), found.why.Json().c_str()));
            return;
        }
        // The last way in: past the idle creature that blocked the first path, when its join is
        // worth it (JoinGamble.h, 2026-11-15).
        if (!prepare && !inReach && !placed && JoinGamble::Propose(me, world, *self, found.why, at, "rangedstance", out))
            return;
        // Out of the victim's range or sight and no spot: the only record of why it stands.
        if (!prepare && !inReach && Trace::On())
            Trace::Emit("stance", Trace::Format("%s: no spot for %s (ranged)", me->GetName(), q.mayTighten ? "the victim, hard line too" : "the victim"),
                Trace::Format("{\"bot\":\"%s\",\"cells\":%u,\"checked\":%u,\"tight\":%s,%s}",
                    Trace::Guid(me->GetObjectGuid()).c_str(), uint32(found.cells), found.checked, q.mayTighten ? "true" : "false",
                    found.why.Json().c_str()));
    }
}
