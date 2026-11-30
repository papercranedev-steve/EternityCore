#include "Commander/Behaviors/Movement/HealerStanceBehavior.h"
#include "Commander/Perception/Spatial/SafeRoute.h"
#include "Commander/Perception/Spatial/HazardZones.h"
#include "Commander/Perception/Values/ValueModel.h"
#include "Commander/Perception/Values/Exposure.h"
#include "Commander/Perception/Values/SpotCost.h"
#include "Commander/Perception/Values/StandLoss.h"
#include "Commander/Perception/Tanks.h"
#include "Commander/Coordination/TeamPlan.h"
#include "Commander/Coordination/Situation/Patrol/RouteGuard.h"
#include "Commander/Perception/Spatial/PositionField.h"
#include "Commander/Perception/Spatial/FieldSpots.h"
#include "Commander/Perception/Spatial/SightCache.h"
#include "Commander/Perception/Values/SightMargin.h"
#include "Commander/Behaviors/Movement/SpotRejects.h"
#include "Commander/Behaviors/Movement/JoinGamble.h"
#include "Commander/Trace/Trace.h"
#include "TeamBotAI.h"
#include "Map.h"
#include <algorithm>
#include <cmath>
#include <memory>

namespace Commander
{
    namespace
    {
        using HS = HealerStanceBehavior;
        using SafeRoute::Distance2d;


        struct Context
        {
            Player* me = nullptr;
            Map* map = nullptr;
            PartyMemberFacts const* self = nullptr;
            // Who to stay with (FindAnchor), or the planned fight spot (anchorGuid empty).
            Position3 anchor;
            ObjectGuid anchorGuid;
            // Before the fight (PullPlan::PlannedFightSpot).
            bool prepare = false;
            float expectedIncomingDps = 0.0f;   // PullPlan::expectedIncomingDps
            Position3 here;
            // Enemies that can act and are not hitting the healer.
            std::vector<EnemyFacts const*> enemies;
            // In the fight: the boss module's place for the ranged and healers
            // (BossLayout::rangedAt); null = none.
            Position3 const* place = nullptr;
        };

        struct Spot
        {
            Position3 pos;
            float walkSec = 0.0f;
            float stay = 0.0f;      // points of standing there (StayLoss + sight)
            float sight = 0.0f;     // points: SightMargin::LossAt there
            float loss = 0.0f;      // points: the walk + stay, lower first
            bool viewed = false;    // PositionField::SeesEstimate from the anchor
            bool taken = false;     // FieldSpots::Spot::taken

            // Cells estimated in sight first (header "Where"), then the loss.
            float Key() const { return loss + (viewed ? 0.0f : FieldSpots::HIDDEN_KEY); }
        };

        // (the heal's line: SightCache::Live, as Spell::CheckCast)
        bool Los(Player const* me, Position3 const& a, Position3 const& b)
        {
            return SightCache::Live(me, a, b);
        }

        Position3 PositionOf(WorldObject const* obj)
        {
            Position3 p;
            p.x = obj->GetPositionX();
            p.y = obj->GetPositionY();
            p.z = obj->GetPositionZ();
            return p;
        }

        uint32 HitsOn(WorldModel const& world, ObjectGuid guid)
        {
            uint32 hits = 0;
            for (EnemyFacts const& e : world.enemies)
                if (e.acting && e.victim == guid)
                    ++hits;
            return hits;
        }

        // A tank (Perception/Tanks.h; with several, the one most enemies hit, main tank on a
        // tie), else the member most enemies hit, else the leader.
        PartyMemberFacts const* FindAnchor(WorldModel const& world, ObjectGuid self)
        {
            PartyMemberFacts const* best = nullptr;
            uint32 bestHits = 0;
            for (PartyMemberFacts const* t : Tanks::Alive(world))
            {
                if (t->guid == self)
                    continue;
                uint32 const hits = HitsOn(world, t->guid);
                if (!best || hits > bestHits)
                {
                    best = t;
                    bestHits = hits;
                }
            }
            if (best)
                return best;
            for (PartyMemberFacts const& m : world.party)
            {
                if (m.isPet || !m.alive || m.guid == self)
                    continue;
                uint32 const hits = HitsOn(world, m.guid);
                if (hits > bestHits)
                {
                    bestHits = hits;
                    best = &m;
                }
            }
            if (best)
                return best;
            PartyMemberFacts const* leader = world.FindMember(world.leader);
            return (leader && leader->alive && leader->guid != self) ? leader : nullptr;
        }

        // Distance to the edge of the nearest enemy (a big boss reaches further than its centre).
        float MinGap(Context const& ctx, Position3 const& p)
        {
            float gap = 1000.0f;
            for (EnemyFacts const* e : ctx.enemies)
                gap = std::min(gap, Exposure::Gap(*e, p));
            return gap;
        }

        // What a spot costs (header "Order"): the walk there, and standing there: the walks to
        // members it does not reach weighted by their share of the damage taken, enemies close
        // enough to reach the healer before the tank takes them back (Perception/Values/
        // StandLoss.h since 2026-11-14: the fight spot prices the healer's place the same way).
        using Weights = StandLoss::HealerWeights;

        Weights MakeWeights(Context const& ctx, WorldModel const& world, bool anyInjured)
        {
            return StandLoss::HealerWeightsOf(world, *ctx.self, ctx.anchorGuid, ctx.me->GetSpeed(MOVE_RUN), anyInjured);
        }

        // Points of standing at `p` (the walk there not included). With the chained melee hits
        // that reach it there (StandLoss::ChainLoss, 2026-11-29).
        float StayLoss(Context const& ctx, WorldModel const& world, Weights const& w, Position3 const& p)
        {
            float loss = StandLoss::HealerStay(world, *ctx.self, w, ctx.enemies, p);
            if (!ctx.prepare)
                loss += StandLoss::ChainLoss(world, *ctx.self, p, w.horizon);
            // The walk to the boss module's place (BossLayout::RANGED_FREE_YD around it costs nothing).
            if (ctx.place)
            {
                float const yd = std::max(0.0f, Distance2d(p, *ctx.place) - BossLayout::RANGED_FREE_YD);
                loss += SpotCost::Walk(world, *ctx.self, yd * HS::PATH_FACTOR / std::max(1.0f, w.speed));
            }
            return loss;
        }

        // A walk of `walkSec`, less what its heals that need no standing still do meanwhile
        // (PartyMemberFacts::movingHealHps; the arbiter casts them with the walk).
        float WalkWithInstants(WorldModel const& world, PartyMemberFacts const& self, float walkSec)
        {
            return std::max(0.0f, SpotCost::Walk(world, self, walkSec) - Value::Points(world, self.movingHealHps * walkSec));
        }

        // Points of the areas dangerous to healers that cover `p` over the stay's horizon
        // (SpotCost::Hazard; the death penalty when they would kill it).
        float AreaLoss(Context const& ctx, WorldModel const& world, std::vector<HazardZone> const& zones,
                       Weights const& w, Position3 const& p)
        {
            return SpotCost::Hazard(world, *ctx.self, HAZARD_HEALER, zones, p, w.horizon).points;
        }

        // The walk to the anchor (`walk`: its path points from here) cut at the first sample, every
        // STOP_STEP_YD, within `rangeYd` (2D) of the anchor, outside `endIdle`, in the heal's
        // line of the anchor (at most MAX_STOP_SIGHT_CHECKS lines): the first such sample out of
        // the enemies' melee (DANGER_ENEMY_GAP), else the first one. None: the anchor itself.
        Position3 StopOnWalk(Context const& ctx, std::vector<Position3> const& walk,
                             SafeRoute::IdleCreatures const& endIdle, float rangeYd, bool& stops)
        {
            stops = false;
            Position3 firstInMelee;
            bool haveInMelee = false;
            uint32 checks = 0;
            for (size_t i = 1; i < walk.size() && checks < HS::MAX_STOP_SIGHT_CHECKS; ++i)
            {
                Position3 const& a = walk[i - 1];
                Position3 const& b = walk[i];
                float const len = Distance2d(a, b);
                uint32 const steps = std::max(1u, uint32(std::ceil(len / HS::STOP_STEP_YD)));
                for (uint32 k = 1; k <= steps && checks < HS::MAX_STOP_SIGHT_CHECKS; ++k)
                {
                    float const t = float(k) / float(steps);
                    Position3 p;
                    p.x = a.x + (b.x - a.x) * t;
                    p.y = a.y + (b.y - a.y) * t;
                    p.z = a.z + (b.z - a.z) * t;
                    if (Distance2d(p, ctx.anchor) > rangeYd || endIdle.Near(p))
                        continue;
                    ++checks;
                    if (!Los(ctx.me, p, ctx.anchor))
                        continue;
                    if (MinGap(ctx, p) >= HS::DANGER_ENEMY_GAP)
                    {
                        stops = true;
                        return p;
                    }
                    if (!haveInMelee)
                    {
                        firstInMelee = p;
                        haveInMelee = true;
                    }
                }
            }
            if (haveInMelee)
            {
                stops = true;
                return firstInMelee;
            }
            return ctx.anchor;
        }

        void SortSpots(Context const& ctx, WorldModel const& world, Weights const& w, std::vector<Spot>& spots)
        {
            std::stable_sort(spots.begin(), spots.end(), [](Spot const& x, Spot const& y) { return x.Key() < y.Key(); });
            // Equally good: within one cell of walk.
            float const tie = w.walkFactor * SpotCost::Walk(world, *ctx.self, PositionField::CELL_YD * HS::PATH_FACTOR / w.speed);
            FieldSpots::PreferFree(spots, [](Spot const& s) { return s.Key(); }, [](Spot const& s) { return s.taken; }, tie);
        }

        // Field cells passing the cheap checks (outside areas dangerous to healers), estimated
        // in sight of the anchor first, then the lowest loss (sight margin included: `points`).
        // The field already dropped cells off the ground, under an idle creature, on a patrol's
        // way before the stay ends and cells the healer cannot walk to.
        std::vector<Spot> Candidates(Context const& ctx, WorldModel const& world, std::vector<HazardZone> const& zones,
                                     Weights const& w, std::vector<Position3> const& points,
                                     std::vector<FieldSpots::Spot> const& cells, bool allowAreas)
        {
            PositionField const& field = *world.field;
            std::vector<Spot> spots;
            for (FieldSpots::Spot const& c : cells)
            {
                // The areas pass (header "Where"): cells in areas too, their hits priced.
                if (!allowAreas && StandLoss::Blocked(zones, HAZARD_HEALER, c.pos))
                    continue;
                Spot s;
                s.pos = c.pos;
                s.walkSec = c.WalkEstimate(HS::PATH_FACTOR) / w.speed;
                s.sight = SightMargin::LossAt(world, *ctx.self, field, points, s.pos);
                s.stay = StayLoss(ctx, world, w, s.pos) + s.sight;
                if (allowAreas)
                    s.stay += AreaLoss(ctx, world, zones, w, s.pos);
                s.loss = w.walkFactor * SpotCost::Walk(world, *ctx.self, s.walkSec) + s.stay;
                s.viewed = field.SeesEstimate(ctx.anchor, s.pos);
                s.taken = c.taken;
                spots.push_back(s);
            }
            SortSpots(ctx, world, w, spots);
            return spots;
        }

        // Standing where an idle creature would attack, or in the enemies' melee (DANGER_ENEMY_GAP):
        // a constraint, not a trade (same as the "rangedstance" module). Urgent beats the
        // routine heal orders (Assigned, also an emergency that can wait a global cooldown,
        // HealPlan.h "urgent"); one that cannot (Urgent, score > 0) still goes first.
        void MakeUnsafeProposal(Context const& ctx, Position3 const& to, char const* reason, Proposal& p)
        {
            float const speed = std::max(1.0f, ctx.me->GetSpeed(MOVE_RUN));
            float const walkSec = Distance2d(ctx.here, to) * HS::PATH_FACTOR / speed;
            p.tier = ProposalTier::Urgent;
            p.source = "stance";
            p.reason = reason;
            p.action.type = BotActionType::MoveTo;
            p.action.x = to.x;
            p.action.y = to.y;
            p.action.z = to.z;
            p.action.holdMs = uint32(walkSec * 1000.0f) + HS::HOLD_EXTRA_MS;
            p.score = -walkSec;
        }

        // In the reach of a chained melee hit (header "Chained hits", user 2026-11-29): the step out
        // is Urgent and valued, so it can beat an emergency heal order: what standing here loses
        // more than there (`staySaved`, the chained hits included) against the walk less its
        // instant heals. False when it does not pay (the plain Urgent step then).
        bool MakeChainProposal(Context const& ctx, WorldModel const& world, Position3 const& to, float staySaved, Proposal& p)
        {
            float const speed = std::max(1.0f, ctx.me->GetSpeed(MOVE_RUN));
            float const walkSec = Distance2d(ctx.here, to) * HS::PATH_FACTOR / speed;
            float const cost = WalkWithInstants(world, *ctx.self, walkSec);
            if (staySaved <= cost)
                return false;
            p.tier = ProposalTier::Urgent;
            p.source = "stance";
            p.reason = "in a chained melee hit's reach (cleave)";
            p.action.type = BotActionType::MoveTo;
            p.action.x = to.x;
            p.action.y = to.y;
            p.action.z = to.z;
            p.action.holdMs = uint32(walkSec * 1000.0f) + HS::HOLD_EXTRA_MS;
            p.SetValue(staySaved, cost);
            return true;
        }

        // `staySaved`: StayLoss here - there (the order's term), 0 for the walk to the anchor.
        void MakeProposal(Context const& ctx, WorldModel const& world, Position3 const& to, bool anchorOk,
                          bool anyInjured, float staySaved, char const* reason, Proposal& p)
        {
            PartyMemberFacts const& self = *ctx.self;
            float const speed = std::max(1.0f, ctx.me->GetSpeed(MOVE_RUN));
            float const walkSec = Distance2d(ctx.here, to) * HS::PATH_FACTOR / speed;
            p.tier = ProposalTier::Assigned;
            p.source = "stance";
            p.reason = reason;
            p.action.type = BotActionType::MoveTo;
            p.action.x = to.x;
            p.action.y = to.y;
            p.action.z = to.z;
            p.action.holdMs = uint32(walkSec * 1000.0f) + HS::HOLD_EXTRA_MS;
            if (ctx.prepare)
            {
                // Nothing to do before the fight: the walk costs nothing now, and saves walking
                // it once the fight is on (the healer's part of the planned fight's damage).
                float const incoming = std::max(world.rates.incomingDps, ctx.expectedIncomingDps);
                p.SetValue(Value::ContributionPerSecAt(world, self, incoming) * walkSec, 0.0f);
                return;
            }
            // Anchor out of reach: no heals for the rest of the fight (SpotCost::OutOfReach).
            float benefit = anchorOk ? 0.0f : SpotCost::OutOfReach(world, self);
            // Members in reach and the enemies' exposure (the same terms as the order).
            benefit += std::max(0.0f, staySaved);
            float cost = SpotCost::Walk(world, self, walkSec);
            if (!anyInjured)
                cost *= HS::IDLE_COST_FACTOR;
            p.SetValue(benefit, cost);
        }

        // The enemy the melee stance module walks a melee healer to: the brain's target, else
        // the victim (MeleeStanceBehavior::Propose).
        bool HasMeleeEnemy(TeamBotAI const* bot, TeamPlan const& plan)
        {
            Player* me = bot->me;
            if (TargetDuty const* duty = plan.FindTargetFor(me->GetObjectGuid()))
                if (Unit* enemy = me->GetMap()->GetUnit(duty->enemy))
                    if (enemy->IsAlive() && bot->IsValidHostileTarget(enemy))
                        return true;
            Unit* victim = me->GetVictim();
            return victim && victim->IsAlive() && bot->IsValidHostileTarget(victim);
        }
    }

    bool HealerStanceBehavior::AppliesTo(TeamBotAI const* bot) const
    {
        return bot->GetRole() == ROLE_HEALER;
    }

    bool HealerStanceBehavior::TakesOver(Takeover what, TeamBotAI const* bot, WorldModel const& world,
                                         TeamPlan const& plan) const
    {
        // Before the fight too (Propose's `prepare`, as RangedStanceBehavior): else the leader
        // follow takes it back from its place every time the walk's hold runs out.
        bool const inCombat = bot->me->IsInCombat();
        Position3 planned;
        return what == Takeover::Stance && !bot->me->GetTransport() &&
               (world.InFight(inCombat) || (!inCombat && plan.PlannedFightSpot(planned)));
    }

    void HealerStanceBehavior::Propose(TeamBotAI const* bot, WorldModel const& world,
                                       TeamPlan const& plan, std::vector<Proposal>& out) const
    {
        // The retreat owns movement (Override tier).
        if (plan.retreat.active)
            return;
        Player* me = bot->me;
        if (me->HasUnitState(UNIT_STATE_ROOT))
            return;
        // Hiding behind the tank during a line of sight pull: the brain chose the spot (PullBehavior).
        if (plan.pull.phase == PullPhase::Settle && plan.pull.LosHiderOf(me->GetObjectGuid()))
            return;
        // Hiding from a caster standing back (LureBehavior walks it).
        if (plan.HidingFor(me->GetObjectGuid()))
            return;

        // Before the fight: out of combat while the pull runs, take a place for the fight the
        // brain planned (PullPlan::PlannedFightSpot), then wait there (PullBehavior's hold).
        bool const inCombat = me->IsInCombat();
        Position3 planned;
        // The tank brings the pack back: the walk back is the fight, the place follows the tank
        // in sight and heal range like in the fight (user 2026-11-29, gerstahn-20261129-221053:
        // the priest stood on the return spot, the tank 31 yd off behind a corner for 5 s).
        bool const bringingBack = plan.pull.phase == PullPhase::Return && world.HasPartyEnemy();
        bool const prepare = !inCombat && !bringingBack && plan.PlannedFightSpot(planned);
        if (!prepare)
        {
            // In combat the pull owns movement while the tank goes out.
            if (plan.pull.phase == PullPhase::Approach)
                return;
            if (!world.InFight(inCombat))
                return;
            // Still out of combat and told to wait by the pull (opening hold).
            if (!inCombat && plan.pull.HoldsWaiting(true))
                return;
        }

        // A healer in melee with an enemy to walk to (Doctrine/HealerDamage.h): the melee stance
        // module places it (its target is next to the tank, in heal range).
        if (!prepare && bot->IsMeleeHealer() && HasMeleeEnemy(bot, plan))
            return;

        Position3 const here = PositionOf(me);
        SafeRoute::IdleCreatures const idle(me);
        // (in the fight relaxed below once the anchor is known: FieldSpots.h)
        bool unsafe = idle.Near(here);

        // A MoveTo (this module's or another's) is under way: keep walking. Without a proposal
        // the rotation's first cast-time heal stops the walk (DoCastSpell -> StopMoving).
        // Still in an idle creature's reach: Urgent, so a routine heal order does not stop
        // the walk out there.
        if (bot->IsMovementHeld() && me->IsMoving())
        {
            // Still in the enemies' melee (DANGER_ENEMY_GAP): Urgent too.
            bool inMelee = false;
            for (EnemyFacts const* e : Exposure::Turnable(world, me->GetObjectGuid()))
                if (Exposure::Gap(*e, here) < DANGER_ENEMY_GAP)
                    inMelee = true;
            Proposal hold;
            hold.tier = unsafe || inMelee ? ProposalTier::Urgent : ProposalTier::Assigned;
            hold.score = 0.0f;
            hold.source = "stance";
            hold.reason = unsafe ? "walking out of an idle creature's reach, keep walking"
                                 : inMelee ? "walking out of the enemies' melee, keep walking"
                                           : "walking to a healing spot, keep walking";
            // Still in a chained melee hit's reach (header "Chained hits"): valued as the step,
            // its hits over the horizon against the rest of the walk less its instant heals, so
            // a cast-time emergency heal does not stop it unless the heal is worth more.
            if (!unsafe)
                if (PartyMemberFacts const* self = world.FindMember(me->GetObjectGuid()))
                {
                    float const horizon = std::max(1.0f, std::min(StandLoss::HORIZON_SEC, Value::FightRemainingSec(world)));
                    float const chain = StandLoss::ChainLoss(world, *self, here, horizon);
                    if (chain > 0.0f)
                    {
                        float const speed = std::max(1.0f, me->GetSpeed(MOVE_RUN));
                        float const leftSec = Distance2d(here, self->standAt) * PATH_FACTOR / speed;
                        float const cost = WalkWithInstants(world, *self, leftSec);
                        if (chain > cost)
                        {
                            hold.tier = ProposalTier::Urgent;
                            hold.reason = "walking out of a chained melee hit's reach, keep walking";
                            hold.SetValue(chain, cost);
                        }
                    }
                }
            hold.action.type = BotActionType::KeepWalking;
            out.push_back(hold);
            return;
        }
        if (me->IsNonMeleeSpellCasted(false, false, true))
            return;
        // Resting is waiting too (as the ranged stance): the walk to the place would stand it up.
        if (prepare && !unsafe && bot->IsResting())
        {
            bot->KeepPlaceUnreachable();
            return;
        }

        Context ctx;
        ctx.me = me;
        ctx.map = me->GetMap();
        ctx.self = world.FindMember(me->GetObjectGuid());
        if (!ctx.self || !ctx.self->CanAct())
            return;
        if (prepare)
        {
            ctx.prepare = true;
            ctx.anchor = planned;
            ctx.expectedIncomingDps = plan.pull.expectedIncomingDps;
        }
        else
        {
            PartyMemberFacts const* anchor = FindAnchor(world, me->GetObjectGuid());
            if (!anchor)
                return;
            ctx.anchor = anchor->pos;
            ctx.anchorGuid = anchor->guid;
            if (BossLayout const* layout = plan.FightLayout())
                ctx.place = &layout->rangedAt;
            // A circle covering the tank's spot counts only closer than the tank (the fight is
            // there and nothing came; stockade-20261115-012103): a spot taken by that rule is
            // not left again next tick.
            unsafe = unsafe && idle.ArrivingAt(ctx.anchor).Near(here);
        }
        ctx.here = here;
        ctx.enemies = Exposure::Turnable(world, ctx.self->guid);

        // Someone is about to die and can be healed from here: heal first. Not when standing in
        // an idle creature's reach or in the enemies' melee: the arbiter weighs the emergency
        // heal order against the walk (an emergency heal still goes first, MakeUnsafeProposal).
        // Until 2026-11-29 the melee did not count here: the priest stood on the tank for 20 s
        // while the tank was low, four Sentries' cleaves on it, and died (rivendare-20261129-011514).
        bool const inMelee = !ctx.prepare && MinGap(ctx, ctx.here) < DANGER_ENEMY_GAP;
        bool anyInjured = false;
        // Its real heal range while a lasting aura is up (StandLoss.h), else HEAL_RANGE.
        float const healRange = StandLoss::HealRange(world, *ctx.self);
        for (PartyMemberFacts const& m : world.party)
        {
            if (m.isPet || !m.alive)
                continue;
            if (m.healthPct < INJURED_PCT)
                anyInjured = true;
            if (!unsafe && !inMelee && m.healthPct < URGENT_HEALTH_PCT && Distance2d(ctx.here, m.pos) <= healRange &&
                (m.guid == ctx.self->guid || Los(me, ctx.here, m.pos)))
                return;
        }

        bool const anchorInRange = Distance2d(ctx.here, ctx.anchor) <= healRange;
        bool const anchorOk = anchorInRange && Los(me, ctx.here, ctx.anchor);
        // (the field and its sight cache: built while the party fights or a pull runs; without
        // them no cells, only the walk to the anchor below)
        SightCache* const sight = world.field ? world.field->sight.get() : nullptr;
        // In range but the line fails where it stands (not walking, above): the cell search
        // does not take this cell again for this anchor (SightCache::StandFailed, as the ranged
        // stance; stockade-20261125-221620).
        if (anchorInRange && !anchorOk && sight)
            sight->MarkStandFailed(me, ctx.anchor);
        // Real line of sight checks not kept yet, this tick.
        uint32 budget = MAX_SIGHT_CHECKS;
        // How narrowly a spot sees the tank among the enemies it holds (Perception/Values/
        // SightMargin.h, 2026-11-14). Not before the fight.
        std::vector<Position3> const points = ctx.prepare ? std::vector<Position3>() :
            SightMargin::Points(world, ctx.anchor, ctx.anchorGuid, ctx.self->guid);
        // The spot here is still good (header "When"): a cell must save more than the margin.
        bool const hereValid = anchorOk && !unsafe;
        Weights const weights = MakeWeights(ctx, world, anyInjured);
        float const sightHere = anchorOk && sight ?
            SightMargin::LossAt(world, *ctx.self, *world.field, points, ctx.here) : 0.0f;
        float const stayHere = StayLoss(ctx, world, weights, ctx.here) + sightHere;
        float const margin = SpotCost::Walk(world, *ctx.self, MOVE_MARGIN_SEC);
        // Before the fight a valid spot is kept: the others are still walking to their places.
        bool const keepValid = hereValid && (ctx.prepare || stayHere <= margin);
        if (keepValid)
        {
            bot->ClearPlaceUnreachable();
            return;
        }
        // In the enemies' melee (their cleaves and area spells, an instant hit when one turns):
        // the move is Urgent like the idle reach, not a trade against the heal orders.
        bool const danger = !ctx.prepare && MinGap(ctx, ctx.here) < DANGER_ENEMY_GAP;
        char const* const reason = ctx.prepare ? "take a place for the planned fight" :
                                   anchorOk ? "a better healing spot (enemies, members in reach)" : "tank out of reach";
        bool const inChain = !ctx.prepare && StandLoss::ChainLoss(world, *ctx.self, ctx.here, weights.horizon) > 0.0f;
        auto const propose = [&](Position3 const& to, float staySaved)
        {
            Proposal p;
            if (unsafe)
                MakeUnsafeProposal(ctx, to, "an idle creature would attack here", p);
            else if (inChain && MakeChainProposal(ctx, world, to, staySaved, p))
                ;
            else if (danger)
                MakeUnsafeProposal(ctx, to, "standing in the enemies' melee", p);
            else
                MakeProposal(ctx, world, to, anchorOk, anyInjured, staySaved, reason, p);
            out.push_back(p);
            bot->ClearPlaceUnreachable();
        };

        std::vector<HazardZone> const& zones = HazardZones::Get(world);
        // (how long we stay: before the fight the pull's estimate, RouteGuard.h)
        float const staySec = RouteGuard::StaySec(world, plan);
        // The hard line (SafeRoute::TIGHT_MARGIN): in the fight, the tank out of reach or sight
        // and nothing on the preferred line (stockade-20261114-203133: the tank fought in a cell,
        // the opposite cell's margin closed its door, the priest never healed and the tank died).
        // A spot taken on the hard line is in the margin (`unsafe` next tick): the walk out goes
        // only to a cell that still sees the tank (SightOk) or to the tank, not back out.
        bool const mayTighten = !ctx.prepare && !anchorOk;
        uint32 checked = 0;
        size_t found = 0;
        SpotRejects why;
        char const* anchorWhy = "";
        std::string anchorBlocker;
        std::unique_ptr<SafeRoute::IdleCreatures> idleTight;
        // The areas pass (header "Where", user 2026-11-29): when no cell is out of the areas
        // dangerous to healers (Rivendare's aura fills the room by the door), a cell in them,
        // their hits priced, before the walk to the tank. Here is priced the same way then.
        bool const anyArea = !ctx.prepare && std::any_of(zones.begin(), zones.end(),
            [](HazardZone const& z) { return z.DangerousTo(HAZARD_HEALER); });
        float const areaHere = anyArea ? AreaLoss(ctx, world, zones, weights, ctx.here) : 0.0f;
        bool hereWins = false;      // a cell pass stopped: none beats here by the margin
        enum class Pass : uint8 { Clean, Tight, Areas };
        // Cells first, every pass; the walk to the tank only after all of them (below).
        for (Pass const pass : { Pass::Clean, Pass::Tight, Pass::Areas })
        {
            if ((pass == Pass::Tight && !mayTighten) || (pass == Pass::Areas && !anyArea))
                continue;
            // Here is out of the areas and the clean cells did not beat it: nothing to look for in them.
            if (pass == Pass::Areas && hereWins && areaHere <= 0.0f)
                continue;
            bool const tight = pass == Pass::Tight;
            bool const areas = pass == Pass::Areas;
            float const stayHereNow = stayHere + (areas ? areaHere : 0.0f);
            // This healer's own idle scan on the pass's line (scanned again only for the hard line).
            if (tight && !idleTight)
                idleTight.reset(new SafeRoute::IdleCreatures(me, nullptr, SafeRoute::TIGHT_MARGIN));
            SafeRoute::IdleCreatures const& own = tight ? *idleTight : idle;
            // The walk out of an idle creature's reach starts inside it. In the fight, a circle
            // that covers the tank's spot counts only closer to its home than the tank (the fight
            // is there and nothing came: MeleeRoutes.h; stockade-20261115-002203).
            SafeRoute::IdleCreatures pathIdle = unsafe ? own.LeavingFrom(here) : own;
            if (!ctx.prepare)
                pathIdle = pathIdle.ArrivingAt(ctx.anchor);
            // The spot itself by the same rule (stockade-20261115-012103, FieldSpots.h).
            SafeRoute::IdleCreatures const endIdle = ctx.prepare ? own : own.ArrivingAt(ctx.anchor);

            // Cells of the position field within MAX_YD of the anchor (PREPARE_MAX_YD before the
            // fight: a walk-in fought where the pack stands has the idle pack itself as the anchor,
            // the inner cells lie in its aggro range and the field drops them).
            std::vector<Spot> spots;
            if (world.field && sight)
            {
                FieldSpots::Query q;
                q.center = ctx.anchor;
                q.minYd = 0.0f;
                q.maxYd = ctx.prepare ? PREPARE_MAX_YD : StandLoss::HealerMaxYd(world, *ctx.self);
                q.patrolBeforeSec = staySec;
                q.tight = tight;
                // In the fight: circles covering the tank's spot as the fight there (FieldSpots.h).
                q.hasFight = !ctx.prepare;
                q.fightAt = ctx.anchor;
                spots = Candidates(ctx, world, zones, weights, points, FieldSpots::Collect(world, *ctx.self, q), areas);
            }
            found += spots.size();

            // One pass in order, as the ranged stance (header "Where"): this healer's idle scan,
            // the real line (sight cache, budget), the path (`pathIdle`; failures kept a while,
            // SightCache::PathFailed). The first that passes all is taken.
            uint32 checks = 0;
            for (Spot const& s : spots)
            {
                if (hereValid && stayHereNow - s.loss <= margin)
                {
                    if (s.viewed)
                        continue;   // (further down an estimate in sight may still pay)
                    hereWins = true;
                    break;
                }
                if (endIdle.Near(s.pos))
                {
                    ++why.idle;
                    continue;
                }
                if (sight->PathFailed(me, s.pos, tight))
                {
                    ++why.pathKept;
                    continue;
                }
                // Stood there a moment ago and did not see the anchor (SightCache::StandFailed).
                if (sight->StandFailed(me, s.pos, ctx.anchor))
                {
                    ++why.standKept;
                    continue;
                }
                ++checked;
                SightCache::Sight const v = sight->Cells(me, s.pos, ctx.anchor, budget);
                if (v == SightCache::Sight::Unknown)
                {
                    why.budget = true;
                    break;      // out of budget: the next ticks go on (the answers are kept)
                }
                why.Real(s.viewed, v == SightCache::Sight::Yes);
                if (v == SightCache::Sight::No)
                {
                    ++why.hidden;
                    continue;
                }
                ++why.seen;
                if (checks >= MAX_GEOMETRY_CHECKS)
                    break;
                ++checks;
                // The kept answer is from the cells' centres: the heal's line now, from the
                // ground the healer will stand on, then the path.
                if (!SightCache::LiveFromCell(me, s.pos, ctx.anchor))
                {
                    ++why.live;
                    continue;
                }
                SafeRoute::Verdict verdict;
                if (!SafeRoute::PathIsSafe(me, pathIdle, s.pos, MAX_PATH_DETOUR, nullptr, nullptr, &verdict))
                {
                    why.Path(verdict, s.pos);
                    sight->MarkPathFailed(me, s.pos, tight);
                    continue;
                }
                propose(s.pos, stayHereNow - s.stay);
                if (areas && !unsafe && !danger)
                    out.back().reason = "no spot out of the areas: the best one in them";
                else if (tight)
                    out.back().reason = "tank out of reach, spot on the hard line";
                else if (anchorOk && !unsafe && !danger &&
                         sightHere - s.sight > (stayHere - sightHere) - (s.stay - s.sight))
                    out.back().reason = "a better healing spot (sees the tank only narrowly)";
                return;
            }
        }

        // No cell in any pass: the walk towards the anchor, on the preferred line, then the hard one.
        for (bool const tight : { false, true })
        {
            if (tight && !mayTighten)
                break;
            if (tight && !idleTight)
                idleTight.reset(new SafeRoute::IdleCreatures(me, nullptr, SafeRoute::TIGHT_MARGIN));
            SafeRoute::IdleCreatures const& own = tight ? *idleTight : idle;
            SafeRoute::IdleCreatures pathIdle = unsafe ? own.LeavingFrom(here) : own;
            if (!ctx.prepare)
                pathIdle = pathIdle.ArrivingAt(ctx.anchor);
            SafeRoute::IdleCreatures const endIdle = ctx.prepare ? own : own.ArrivingAt(ctx.anchor);

            // No spot: walk to the anchor itself while it is out of reach (what following did) or
            // the healer stands in an idle creature's reach, unless the anchor stands in one too or
            // the walk passes an idle pack.
            // In the margin only (the hard line holds there) with the tank in reach and sight, e.g.
            // a spot taken on the hard line: staying beats the walk into the enemies at the tank.
            bool const marginOnly = unsafe && anchorOk &&
                !SafeRoute::IdleCreatures(me, nullptr, SafeRoute::TIGHT_MARGIN).Near(here);
            bool const wantsAnchor = !anchorOk || (unsafe && !marginOnly);
            bool const anchorIdle = wantsAnchor && endIdle.Near(ctx.anchor);
            if (anchorIdle)
                anchorWhy = tight ? "tank in idle reach (hard line)" : "tank in idle reach";
            SafeRoute::Verdict anchorVerdict;
            std::vector<Position3> walk;
            bool const anchorPath = wantsAnchor && !anchorIdle &&
                SafeRoute::PathIsSafe(me, pathIdle, ctx.anchor, MAX_PATH_DETOUR, nullptr, nullptr, &anchorVerdict, &walk);
            if (wantsAnchor && !anchorIdle && !anchorPath)
            {
                // (the join gamble below may walk to the tank past this one: JoinGamble.h)
                if (!why.blockerUnit && anchorVerdict.blocker)
                {
                    why.blockerUnit = anchorVerdict.blocker;
                    why.blockedAt = ctx.anchor;
                }
                anchorWhy = anchorVerdict.why;
                if (anchorVerdict.blocker)
                    anchorBlocker = Trace::Format("%s %s", anchorVerdict.blocker->GetName(),
                                                  Trace::Guid(anchorVerdict.blocker->GetObjectGuid()).c_str());
            }
            if (anchorPath)
            {
                // In the fight it stops at the first point of the walk that is in heal range
                // (STOP_SLACK_YD inside) and sees the tank, out of the enemies' melee if one is
                // (user 2026-11-29: standing on the tank is the very last place). None: the tank.
                bool stops = false;
                Position3 const to = ctx.prepare ? ctx.anchor :
                    StopOnWalk(ctx, walk, endIdle, healRange - STOP_SLACK_YD, stops);
                Proposal p;
                if (unsafe)
                    MakeUnsafeProposal(ctx, to, "an idle creature would attack here", p);
                else
                    MakeProposal(ctx, world, to, anchorOk, anyInjured, 0.0f,
                                 ctx.prepare ? "planned fight spot, no free spot around it: go there" :
                                 stops ? (tight ? "tank out of reach, no free spot: walk into heal range on the hard line"
                                                : "tank out of reach, no free spot: walk into heal range") :
                                 tight ? "tank out of reach, no free spot: go to the tank on the hard line"
                                       : "tank out of reach, no free spot: go to the tank", p);
                out.push_back(p);
                bot->ClearPlaceUnreachable();
                return;
            }
        }
        // The last way in: past the idle creature that blocked the first path (a cell, or the
        // tank), when its join is worth it (JoinGamble.h, 2026-11-15).
        if (!ctx.prepare && !anchorOk && JoinGamble::Propose(me, world, *ctx.self, why, ctx.anchor, "stance", out))
            return;
        // Before the fight no way to a place for it: reported upwards (TeamBotAI::
        // ReportPlaceUnreachable), RestBehavior lets it rest where it stands. Not while the sight
        // budget ran out (the next ticks go on with the cells).
        if (ctx.prepare && !why.budget)
        {
            bot->ReportPlaceUnreachable(ctx.anchor.x, ctx.anchor.y, ctx.anchor.z);
            if (Trace::On())
                Trace::Emit("stance", Trace::Format("%s: no way to the planned fight spot (healer)", me->GetName()),
                    Trace::Format("{\"bot\":\"%s\",\"cells\":%u,\"checked\":%u,\"yd\":%.1f,%s,\"anchor\":\"%s\",\"anchorBlocker\":\"%s\"}",
                        Trace::Guid(me->GetObjectGuid()).c_str(), uint32(found), checked, Distance2d(ctx.here, ctx.anchor),
                        why.Json().c_str(), anchorWhy, anchorBlocker.c_str()));
            return;
        }
        // The tank out of reach or sight and no way to it: the only record of why it stands.
        if (!ctx.prepare && !anchorOk && Trace::On())
            Trace::Emit("stance", Trace::Format("%s: no spot for the tank (healer)%s", me->GetName(), mayTighten ? ", hard line too" : ""),
                Trace::Format("{\"bot\":\"%s\",\"cells\":%u,\"checked\":%u,\"tight\":%s,%s,\"anchor\":\"%s\",\"anchorBlocker\":\"%s\"}",
                    Trace::Guid(me->GetObjectGuid()).c_str(), uint32(found), checked, mayTighten ? "true" : "false",
                    why.Json().c_str(), anchorWhy, anchorBlocker.c_str()));
    }
}
