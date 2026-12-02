#include "Commander/Behaviors/Movement/PullBehavior.h"
#include "Commander/Coordination/Situation/Pull/PullPlanner.h"
#include "Commander/Coordination/TeamPlan.h"
#include "Commander/Classes/ClassKit.h"
#include "Commander/Perception/Spatial/AggroRange.h"
#include "Commander/Perception/Spatial/PackResolver.h"
#include "Commander/Perception/Spatial/ShotSpot.h"
#include "Commander/Perception/Forecast/SoloFight.h"
#include "Commander/Coordination/Situation/Pull/RangedOpener.h"
#include "Commander/BotDirectives.h"
#include "TeamBotAI.h"
#include "Creature.h"
#include "DBCStores.h"
#include "Map.h"
#include "SpellMgr.h"
#include "Timer.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace Commander
{
    namespace
    {
        enum class ShotStep : uint8
        {
            Shoot,      // in position: shoot (again)
            Retry,      // no fight after the shot: step closer, once
            WalkIn,     // no fight after the retry either: walk-in pull
        };

        // The shot steps of this Approach, kept in PullPlan::rangedShot (mutable, see
        // TeamPlan.h): only the tank's tick writes it, on the commander's map thread. A new
        // pull resets it with the plan, a new Approach (held back to WaitReady and out again,
        // or a new spot or target from the brain) here.
        PullShotState& ShotState(PullPlan const& pull)
        {
            PullShotState& s = pull.rangedShot;
            if (s.approachSinceMs != pull.phaseSinceMs)
            {
                s = PullShotState();
                s.approachSinceMs = pull.phaseSinceMs;
                s.standAt = pull.facePull ? pull.faceSpot : pull.rangedSpot;
            }
            // An ambush spot follows the brain's latest look at the patrol's way (the recheck
            // may run after the tank's first tick of this Approach).
            if (pull.ambush)
                s.standAt = pull.faceSpot;
            return s;
        }

        // Called on the stand point, in range, with line of sight.
        ShotStep NextShotStep(PullShotState& s, bool targetInCombat, uint32 nowMs)
        {
            uint32 const noCombatMs = PullBehavior::RANGED_NO_COMBAT_MS;
            if (s.walkIn)
                return ShotStep::WalkIn;
            // Fight started: PullAssigner moves on with the next refresh.
            if (!s.shotAtMs || targetInCombat || WorldTimer::getMSTimeDiff(s.shotAtMs, nowMs) < noCombatMs)
            {
                if (!s.shotAtMs)
                    s.shotAtMs = nowMs;
                return ShotStep::Shoot;
            }
            if (!s.retried)
            {
                s.retried = true;
                s.shotAtMs = nowMs;
                return ShotStep::Retry;
            }
            s.walkIn = true;
            return ShotStep::WalkIn;
        }

        Proposal Make(ProposalTier tier, float score, BotActionType type, ObjectGuid target = ObjectGuid())
        {
            Proposal p;
            p.tier = tier;
            p.score = score;
            p.source = "pull";
            p.action.type = type;
            p.action.target = target;
            return p;
        }

        Position3 PositionOf(WorldObject const* obj)
        {
            Position3 p;
            p.x = obj->GetPositionX();
            p.y = obj->GetPositionY();
            p.z = obj->GetPositionZ();
            return p;
        }

        Proposal MoveTo(Position3 const& to, float distance)
        {
            Proposal p = Make(ProposalTier::Assigned, 5.0f, BotActionType::MoveTo);
            p.action.x = to.x;
            p.action.y = to.y;
            p.action.z = to.z;
            p.action.holdMs = uint32(distance / PullBehavior::RUN_SPEED_YD_PER_SEC * 1000.0f) + 500;
            return p;
        }

        // Walk backwards to `to` facing the pack (Backpedal.h), then the forward walk as a
        // fallback (the arbiter tries the next proposal when no path is found). Proposed every
        // tick: the order lasts BACKPEDAL_ORDER_MS and is renewed.
        void WalkBack(TeamBotAI const* bot, PullPlan const& pull, Position3 const& to, std::vector<Proposal>& out)
        {
            Player* me = bot->me;
            ObjectGuid face = pull.target;
            Unit* target = me->GetMap()->GetUnit(face);
            if (!target || !target->IsAlive())
                face = me->GetVictim() ? me->GetVictim()->GetObjectGuid() : ObjectGuid();

            // On the point the order only keeps the tank there: area threat and taunts of the
            // threat module come first (strat-20261107-143623: the stay order at 5.0 beat them
            // for 7 s while the pack stood on the tank at 0 threat).
            float const left = PackResolver::Distance(PositionOf(me), to);
            bool const onPoint = left <= PullBehavior::POINT_ARRIVED_YD;
            Proposal back = Make(ProposalTier::Assigned, onPoint ? PullBehavior::STAY_SCORE : 5.0f,
                                 BotActionType::Backpedal, face);
            back.action.x = to.x;
            back.action.y = to.y;
            back.action.z = to.z;
            back.action.holdMs = PullBehavior::BACKPEDAL_ORDER_MS;
            out.push_back(back);

            if (!onPoint && !bot->IsMovementHeld())
            {
                Proposal forward = MoveTo(to, left);
                forward.score = 4.0f;
                out.push_back(forward);
            }
        }

        void SpotFailed(PullShotState& s, char const* why)
        {
            s.spotFailed = true;
            s.spotFailWhy = why;
        }

        float Distance2d(Position3 const& a, Position3 const& b)
        {
            float const dx = a.x - b.x, dy = a.y - b.y;
            return std::sqrt(dx * dx + dy * dy);
        }

        enum class StandWalk : uint8
        {
            Arrived,
            Walking,    // a proposal was pushed
            Failed,     // not there in time (SpotFailed set); nothing pushed
        };

        // Walk to PullShotState::standAt (pathfinding), shared by the shot and the face pull.
        StandWalk WalkToStand(TeamBotAI const* bot, PullShotState& s, uint32 now, std::vector<Proposal>& out)
        {
            Player* me = bot->me;
            Position3 const here = PositionOf(me);
            float const toStand = Distance2d(here, s.standAt);
            bool const arrived = toStand <= PullBehavior::SPOT_ARRIVED_YD ||
                (toStand <= PullBehavior::SPOT_NEAR_YD && !me->IsMoving());
            if (arrived)
                return StandWalk::Arrived;
            // The retry window starts once the tank stands.
            if (s.retried)
                s.shotAtMs = now;
            if (!s.walkSinceMs)
            {
                s.walkSinceMs = now;
                s.walkBudgetMs = uint32(toStand / PullBehavior::RUN_SPEED_YD_PER_SEC * 1000.0f *
                                        PullBehavior::SPOT_WALK_TIME_FACTOR) + PullBehavior::SPOT_WALK_EXTRA_MS;
            }
            else if (WorldTimer::getMSTimeDiff(s.walkSinceMs, now) > s.walkBudgetMs)
            {
                SpotFailed(s, "cannot get to the spot");
                return StandWalk::Failed;
            }
            // Still walking: do not restart the spline every tick.
            if (me->IsMoving() && bot->IsMovementHeld())
                out.push_back(Make(ProposalTier::Assigned, 5.0f, BotActionType::Hold));
            else
                out.push_back(MoveTo(s.standAt, toStand * PullBehavior::SPOT_WALK_TIME_FACTOR));
            return StandWalk::Walking;
        }

        // The opener went out this Approach (PullShotState::openedAtMs): a pull proposal cast
        // (the pull spell, Charge) executed since the Approach began, or the tank stands inside
        // the target's aggro range (walk-in, face pull: it notices the tank).
        void NoteOpened(TeamBotAI const* bot, PullPlan const& pull, Unit const* target, PullShotState& s, uint32 now)
        {
            if (s.openedAtMs)
                return;
            ExecutedAction const& last = bot->Directives().GetLastExecuted();
            bool const cast = last.timeMs && last.type == BotActionType::Cast && !strcmp(last.source, "pull") &&
                WorldTimer::getMSTimeDiff(pull.phaseSinceMs, last.timeMs) <= WorldTimer::getMSTimeDiff(pull.phaseSinceMs, now);
            bool inReach = false;
            if (Creature const* c = target->ToCreature())
                inReach = AggroRange::Covers(c, AggroRange::Reach(c, bot->me, 0.0f), PositionOf(bot->me));
            if (cast || inReach)
                s.openedAtMs = now;
        }

        // A point `short` yards before `to` on the line from `from` (`from` itself when nearer).
        Position3 ShortOf(Position3 const& from, Position3 const& to, float shortYd)
        {
            float const total = PackResolver::Distance(from, to);
            if (total <= shortYd)
                return from;
            float const f = (total - shortYd) / total;
            Position3 p;
            p.x = from.x + (to.x - from.x) * f;
            p.y = from.y + (to.y - from.y) * f;
            p.z = from.z + (to.z - from.z) * f;
            return p;
        }

        // Ranged opener (PullPlan::opener), the tank in Approach: stand next to the opener
        // (PullBehavior::OPENER_GUARD_YD) so the enemy passes it on its way. The opener went out
        // (PullShotState::openedAtMs) once its cast goes at the target or the target fights.
        void ProposeOpenerGuard(TeamBotAI const* bot, WorldModel const& world, PullPlan const& pull, Unit* target,
                                std::vector<Proposal>& out)
        {
            Player* me = bot->me;
            PullShotState& s = ShotState(pull);
            PartyMemberFacts const* opener = world.FindMember(pull.opener);
            if (!s.openedAtMs && (target->IsInCombat() || (opener && opener->pendingHit.target == pull.target)))
                s.openedAtMs = WorldTimer::getMSTime();
            Unit* openerUnit = me->GetMap()->GetUnit(pull.opener);
            if (!openerUnit || !openerUnit->IsAlive())
            {
                out.push_back(Make(ProposalTier::Assigned, 5.0f, BotActionType::Hold));
                return;
            }
            Position3 const here = PositionOf(me);
            float const left = PackResolver::Distance(here, PositionOf(openerUnit));
            if (left <= PullBehavior::OPENER_GUARD_YD)
                out.push_back(Make(ProposalTier::Assigned, 5.0f, BotActionType::Hold));
            else if (bot->IsMovementHeld() && me->IsMoving())
                out.push_back(Make(ProposalTier::Assigned, 5.0f, BotActionType::Hold));
            else
                out.push_back(MoveTo(ShortOf(here, PositionOf(openerUnit), PullBehavior::OPENER_GUARD_YD / 2.0f), left));
        }

        // Ranged opener, the tank once the fight is on: Charge the enemy running at the opener
        // (out of combat only, the spell's rule), unless the opener wins that fight alone
        // (Perception/Forecast/SoloFight.h: the tank need not take it).
        void ProposeInterceptCharge(TeamBotAI const* bot, WorldModel const& world, TeamPlan const& plan,
                                    PullPlan const& pull, std::vector<Proposal>& out)
        {
            Player* me = bot->me;
            SpellEntry const* charge = bot->Kit().OpenerCharge();
            if (!charge || me->IsInCombat() || plan.ForbidsGapCloser(me->GetObjectGuid()))
                return;
            Unit* target = me->GetMap()->GetUnit(pull.target);
            if (!target || !target->IsAlive() || !target->GetVictim() || target->GetVictim()->GetObjectGuid() != pull.opener)
                return;
            EnemyFacts const* e = world.FindEnemy(pull.target);
            PartyMemberFacts const* opener = world.FindMember(pull.opener);
            if (e && opener && SoloFight::Wins(world, *opener, *e, SoloFight::KEEP_MARGIN))
                return;
            if (!me->IsWithinLOSInMap(target) || !bot->CanCastWithStance(target, charge))
                return;
            Proposal p = Make(ProposalTier::Assigned, 5.0f, BotActionType::Cast, pull.target);
            p.action.spell = charge;
            p.reason = "charge the enemy running at the opener";
            out.push_back(p);
        }

        // Ambush of a patrol (PullPlan::ambush): Charge it as soon as it walks into the charge's
        // range, on the way to the spot too, instead of waiting until it notices the tank
        // (fight-20261202-232116: the wolf noticed the tank walking to the spot, in combat no
        // Charge, the fight began with no rage). Out of combat only (the spell's rule), not where
        // the landing brings another idle creature in (ShotSpot::IsClear, the patrol left out).
        // Scored above the face pull's walk and hold, which stay as the fallback (the arbiter
        // tries the next proposal when the cast is refused).
        void ProposeAmbushCharge(TeamBotAI const* bot, TeamPlan const& plan, Unit* target, std::vector<Proposal>& out)
        {
            Player* me = bot->me;
            SpellEntry const* charge = bot->Kit().OpenerCharge();
            if (!charge || me->IsInCombat() || target->IsInCombat() || plan.ForbidsGapCloser(me->GetObjectGuid()))
                return;
            Creature const* creature = target->ToCreature();
            if (!creature || !me->IsWithinLOSInMap(target) || !bot->CanCastWithStance(target, charge))
                return;
            if (!ShotSpot::IsClear(creature, me, PositionOf(target), true))
                return;
            Proposal p = Make(ProposalTier::Assigned, PullBehavior::AMBUSH_CHARGE_SCORE, BotActionType::Cast,
                              target->GetObjectGuid());
            p.action.spell = charge;
            p.reason = "charge the patrol on its way";
            out.push_back(p);
        }

        // Ranged opener, the opener in Approach (RangedOpener.h): attack once the target is in its
        // filler's range and sight and the tank stands near it (RangedOpener::TANK_NEAR_YD); the
        // rotation opens (TeamBotAI::IsOpeningOn). Until then it waits like the others while the
        // ranged stance takes it to its place for the planned fight (PullPlan::PullFightSpot).
        void ProposeRangedOpen(TeamBotAI const* bot, PullPlan const& pull, std::vector<Proposal>& out)
        {
            Player* me = bot->me;
            Unit* target = me->GetMap()->GetUnit(pull.target);
            if (!target || !target->IsAlive() || bot->IsResting())
                return;
            Unit* tank = me->GetMap()->GetUnit(pull.tank);
            bool const tankNear = !tank || !tank->IsAlive() || me->GetDistance(tank) <= RangedOpener::TANK_NEAR_YD;
            SpellEntry const* filler = bot->Kit().Filler();
            float const range = filler ? CombatBotBaseAI::SpellMaxRange(me, filler) : 0.0f;
            bool const inReach = range > 0.0f && me->GetCombatDistance(target) <= range - PullBehavior::OPENER_RANGE_MARGIN_YD &&
                                 me->IsWithinLOSInMap(target);
            if (pull.control.HoldsOpener() || !tankNear || !inReach)
            {
                out.push_back(Make(ProposalTier::Assigned, 1.0f, BotActionType::Hold));
                return;
            }
            if (me->GetVictim() != target)
            {
                Proposal p = Make(ProposalTier::Assigned, 5.0f, BotActionType::Attack, pull.target);
                p.reason = "open the pull from range";
                out.push_back(p);
            }
        }

        // Face pull (PullPlan::facePull): walk to the spot, then stand there doing nothing (a
        // Hold: the rotation does not run, so no attack or chase starts) until the target
        // notices. Returns false when the tank should walk in instead (not there in time, not
        // noticed within FACE_WAIT_MS).
        bool ProposeFacePull(TeamBotAI const* bot, PullPlan const& pull, Unit* target, std::vector<Proposal>& out)
        {
            uint32 const now = WorldTimer::getMSTime();
            PullShotState& s = ShotState(pull);
            if (s.walkIn)
                return false;
            // Someone else started it (the player hit it first): it will not come to the tank's
            // spot, go to it. Held, the tank stood next to the fight until the boar died
            // (fight-20261201-225215).
            if (target->IsInCombat() && target->GetVictim() && target->GetVictim() != bot->me)
            {
                s.walkIn = true;
                return false;
            }
            switch (WalkToStand(bot, s, now, out))
            {
                case StandWalk::Walking:
                    return true;
                case StandWalk::Failed:
                    // Ambush: never after the patrol (PullAssigner's timeout ends the wait).
                    if (pull.ambush)
                    {
                        out.push_back(Make(ProposalTier::Assigned, 5.0f, BotActionType::Hold));
                        return true;
                    }
                    s.walkIn = true;
                    return false;
                case StandWalk::Arrived:
                    break;
            }
            // Ambush: wait on the patrol's way until it comes by (NoteOpened: once the tank is in
            // its aggro range); the patrol comes to the tank.
            if (pull.ambush)
            {
                out.push_back(Make(ProposalTier::Assigned, 5.0f, BotActionType::Hold));
                return true;
            }
            if (!s.shotAtMs)
                s.shotAtMs = now;
            if (!s.openedAtMs)
                s.openedAtMs = now;
            if (!target->IsInCombat() && WorldTimer::getMSTimeDiff(s.shotAtMs, now) > PullBehavior::FACE_WAIT_MS)
            {
                s.walkIn = true;
                return false;
            }
            out.push_back(Make(ProposalTier::Assigned, 5.0f, BotActionType::Hold));
            return true;
        }

        // Ranged pull (PullPlan::rangedPullSpell): walk to the shot spot the brain picked
        // (PullPlan::rangedSpot, Perception/Spatial/ShotSpot.h), then shoot. Returns false when the tank
        // should attack normally instead (spell gone, already closer than the spell's minimum
        // range, the shot did not start the fight after the retry).
        // The tank never steps closer to find line of sight: on the spot without sight or out
        // of range (the target wandered), or not there in time, it holds and reports
        // (PullShotState::spotFailed); the brain answers with another spot or target.
        bool ProposeRangedPull(TeamBotAI const* bot, PullPlan const& pull, Unit* target, std::vector<Proposal>& out)
        {
            Player* me = bot->me;
            SpellEntry const* spell = sSpellMgr.GetSpellEntry(pull.rangedPullSpell);
            if (!spell)
                return false;
            SpellRangeEntry const* srange = sSpellRangeStore.LookupEntry(spell->rangeIndex);
            float const minRange = srange ? srange->minRange : 0.0f;
            float const distance = me->GetCombatDistance(target);
            if (minRange > 0.0f && distance < minRange)
                return false;

            // Shot on its way (cast time): let it finish.
            if (me->IsNonMeleeSpellCasted(false, false, true))
            {
                out.push_back(Make(ProposalTier::Assigned, 5.0f, BotActionType::Hold));
                return true;
            }

            uint32 const now = WorldTimer::getMSTime();
            PullShotState& s = ShotState(pull);
            if (s.walkIn)
                return false;
            // Waiting for the brain's answer (next refresh).
            if (s.spotFailed)
            {
                out.push_back(Make(ProposalTier::Assigned, 5.0f, BotActionType::Hold));
                return true;
            }

            // Not on the stand point yet: walk there (pathfinding).
            switch (WalkToStand(bot, s, now, out))
            {
                case StandWalk::Walking:
                    return true;
                case StandWalk::Failed:
                    out.push_back(Make(ProposalTier::Assigned, 5.0f, BotActionType::Hold));
                    return true;
                case StandWalk::Arrived:
                    break;
            }
            Position3 const here = PositionOf(me);

            if (distance > pull.rangedPullRange)
            {
                SpotFailed(s, "out of range from the spot");
                out.push_back(Make(ProposalTier::Assigned, 5.0f, BotActionType::Hold));
                return true;
            }
            if (!me->IsWithinLOSInMap(target))
            {
                SpotFailed(s, "no line of sight from the spot");
                out.push_back(Make(ProposalTier::Assigned, 5.0f, BotActionType::Hold));
                return true;
            }

            switch (NextShotStep(s, target->IsInCombat(), now))
            {
                case ShotStep::WalkIn:
                    return false;
                case ShotStep::Retry:
                {
                    // A few yards closer (not inside the minimum range, not into an idle
                    // creature's aggro range), then shoot again; no such step: shoot again here.
                    Position3 const there = PositionOf(target);
                    float const total = PackResolver::Distance(here, there);
                    float const step = std::min(PullBehavior::RANGED_RETRY_STEP_YD, distance - (minRange + 1.0f));
                    if (step >= 1.0f)
                    {
                        float const f = step / std::max(total, 0.1f);
                        Position3 to;
                        to.x = here.x + (there.x - here.x) * f;
                        to.y = here.y + (there.y - here.y) * f;
                        to.z = here.z + (there.z - here.z) * f;
                        Creature const* creature = target->ToCreature();
                        if (creature && ShotSpot::IsClear(creature, me, to))
                        {
                            s.standAt = to;
                            s.walkSinceMs = 0;
                            out.push_back(MoveTo(to, step));
                            return true;
                        }
                    }
                    break;
                }
                case ShotStep::Shoot:
                    break;
            }
            Proposal cast = Make(ProposalTier::Assigned, 5.0f, BotActionType::Cast, pull.target);
            cast.action.spell = spell;
            out.push_back(cast);
            // Not castable this tick (GCD, cooldown, form): stand still rather than letting the
            // original AI run in. PullAssigner falls back to a walk-in pull after a while.
            out.push_back(Make(ProposalTier::Assigned, 4.0f, BotActionType::Hold));
            return true;
        }
    }

    bool PullBehavior::AppliesTo(TeamBotAI const* bot) const
    {
        return bot->GetRole() != ROLE_INVALID;
    }

    void PullBehavior::Propose(TeamBotAI const* bot, WorldModel const& world,
                               TeamPlan const& plan, std::vector<Proposal>& out) const
    {
        PullPlan const& pull = plan.pull;
        Player* me = bot->me;

        // The pull ended without a fight while the tank was out (PullPlan::standDownTarget):
        // drop the target, or the original AI walks after it.
        if (me->GetObjectGuid() == pull.tank && !pull.standDownTarget.IsEmpty() && !me->IsInCombat() &&
            me->GetVictim() && me->GetVictim()->GetObjectGuid() == pull.standDownTarget &&
            WorldTimer::getMSTime() < pull.standDownUntilMs &&
            (pull.phase == PullPhase::None || pull.phase == PullPhase::WaitReady))
        {
            out.push_back(Make(ProposalTier::Assigned, 5.0f, BotActionType::DropTarget, pull.standDownTarget));
            return;
        }

        if (pull.phase == PullPhase::None || pull.phase == PullPhase::WaitReady)
            return;

        if (me->GetObjectGuid() == pull.tank)
        {
            if (pull.phase == PullPhase::Approach)
            {
                Unit* target = me->GetMap()->GetUnit(pull.target);
                if (!target || !target->IsAlive())
                    return;
                // A ranged damage dealer opens (PullPlan::opener): the tank waits next to it.
                if (!pull.opener.IsEmpty())
                {
                    ProposeOpenerGuard(bot, world, pull, target, out);
                    return;
                }
                // Opening control (PullControl.h): wait until it is decided and the
                // controller stands ready, so both go together.
                if (pull.control.HoldsOpener() && !me->IsInCombat())
                {
                    out.push_back(Make(ProposalTier::Assigned, 5.0f, BotActionType::Hold));
                    return;
                }
                NoteOpened(bot, pull, target, ShotState(pull), WorldTimer::getMSTime());
                // (No charging when the pack is brought back or taken to a corner: the plan's
                // constraint, TeamPlan::ForbidsGapCloser.)
                if (pull.rangedPullSpell && ProposeRangedPull(bot, pull, target, out))
                    return;
                if (pull.facePull && pull.ambush)
                    ProposeAmbushCharge(bot, plan, target, out);
                if (pull.facePull && ProposeFacePull(bot, pull, target, out))
                    return;
                if (me->GetVictim() != target)
                    out.push_back(Make(ProposalTier::Assigned, 5.0f, BotActionType::Attack, pull.target));
                // Walk-in pull fought where the pack stands: charge in once it is the victim
                // (ClassKit::OpenerCharge; a stance swap first when needed). Bringing the pack
                // back or to a corner gains nothing from it: the tank would only have to walk
                // back further.
                else if (!pull.returnToSpot && !pull.corner)
                    if (SpellEntry const* charge = bot->Kit().OpenerCharge())
                        if (bot->CanCastWithStance(target, charge))
                        {
                            Proposal p = Make(ProposalTier::Assigned, 5.0f, BotActionType::Cast, pull.target);
                            p.action.spell = charge;
                            out.push_back(p);
                        }
            }
            else if (pull.phase == PullPhase::Return)
            {
                // Backwards, facing the pack: parry, block and swings keep working, the rotation
                // keeps building threat (instant abilities), nothing hits the tank's back.
                WalkBack(bot, pull, pull.spot, out);
            }
            else if (pull.phase == PullPhase::Settle && pull.awaitArrival && pull.losBreak != PullLosBreak::Active)
            {
                // Ranged pull fought in place: stay where the shot was fired, facing the pack,
                // until it came (PullAssigner). Walking to it met the pack halfway, next to the
                // creatures the shot was meant to leave alone. The rotation keeps working (the
                // backpedal order lets it run); its chase is held.
                WalkBack(bot, pull, pull.arrivalPoint, out);
            }
            else if (pull.phase == PullPhase::Settle && pull.losBreak == PullLosBreak::Active)
            {
                // Line of sight pull: walk (backwards) to the point and stay there. The order is
                // renewed every tick, standing on the point too (Backpedal::Order holds it), so
                // the original chase does not take the tank back into the caster's sight. The
                // original AI still fights from the point (melee, spells), it only does not
                // chase. Ends when PullAssigner ends the break (at most LOS_BREAK_TIMEOUT_MS),
                // the last order runs out BACKPEDAL_ORDER_MS later.
                WalkBack(bot, pull, pull.losPoint, out);
            }
            else if (pull.phase == PullPhase::Settle && !pull.opener.IsEmpty())
                ProposeInterceptCharge(bot, world, plan, pull, out);
            return;
        }

        // The ranged opener (PullPlan::opener) opens instead of the tank.
        if (pull.phase == PullPhase::Approach && me->GetObjectGuid() == pull.opener && !me->IsInCombat())
        {
            ProposeRangedOpen(bot, pull, out);
            return;
        }

        bool const healer = bot->GetRole() == ROLE_HEALER;

        // The opening controller (PullControl.h) walks to its spot and casts as the fight
        // starts (CrowdControlBehavior): not held here until its control is cast.
        if (pull.control.Active() && pull.control.bot == me->GetObjectGuid() &&
            (pull.phase == PullPhase::Approach || plan.FindControlFor(me->GetObjectGuid())))
            return;

        // A healer hiding behind the tank from the casters of a line of sight pull
        // (PullPlan::losHiders): walk there, in combat or not. The cast under way finishes first.
        if (PullHider const* hider = pull.LosHiderOf(me->GetObjectGuid()))
        {
            float const left = PackResolver::Distance(PositionOf(me), hider->point);
            if (left > PullBehavior::POINT_ARRIVED_YD && !me->IsNonMeleeSpellCasted(false, false, true) &&
                !me->HasUnitState(UNIT_STATE_ROOT))
            {
                // Already walking there: keep walking (a cast-time heal would stop the walk).
                if (bot->IsMovementHeld() && me->IsMoving())
                    out.push_back(Make(ProposalTier::Assigned, 5.0f, BotActionType::Hold));
                else
                    out.push_back(MoveTo(hider->point, left));
                return;
            }
        }

        // A boss room whose door shuts when he starts (PullPlan::sealed): everyone walks in right
        // behind the tank, or the door shuts with them outside (rivendare-20261128-190203: only
        // the tank was in). Same refresh as the tank, from the door (ClearPlanner gathers them).
        // With the boss module's places (PullPlan::layout) the ranged and healers walk to theirs.
        if (pull.sealed.active && !me->IsInCombat() &&
            (pull.phase == PullPhase::Approach || (pull.layout.active && pull.phase == PullPhase::Return)))
        {
            bool const ranged = bot->GetRole() == ROLE_RANGE_DPS || healer;
            Position3 const in = pull.layout.active && ranged ? pull.layout.rangedAt
                                                              : pull.sealed.PointPast(SealedRoom::ENTER_YD);
            float const left = PackResolver::Distance(PositionOf(me), in);
            if (left > PullBehavior::POINT_ARRIVED_YD)
            {
                if (bot->IsMovementHeld() && me->IsMoving())
                    out.push_back(Make(ProposalTier::Assigned, 5.0f, BotActionType::Hold));
                else
                    out.push_back(MoveTo(in, left));
                return;
            }
        }

        // Everyone else waits for the tank. Higher-scored proposals (interrupts, threat) still win.
        // Only out of combat: a bot already in a fight (the player attacked first, a patrol joined)
        // must not stand idle. Healers only while the tank goes out (PullPlan::HoldsWaiting);
        // past the hold damage dealers wait for the tank's threat each on its own target
        // (DamageTargets, ThreatRoom).
        if (me->IsInCombat() || !pull.HoldsWaiting(healer))
            return;
        // Resting is waiting too (RestBehavior decides when it gets up): a hold would stand it up.
        if (bot->IsResting())
            return;
        out.push_back(Make(ProposalTier::Assigned, 1.0f, BotActionType::Hold));
    }
}
