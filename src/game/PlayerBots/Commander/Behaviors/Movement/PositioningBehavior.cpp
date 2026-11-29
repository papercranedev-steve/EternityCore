#include "Commander/Behaviors/Movement/PositioningBehavior.h"
#include "Commander/Perception/Spatial/SafeRoute.h"
#include "Commander/Perception/Spatial/HazardZones.h"
#include "Commander/Perception/Spatial/PackResolver.h"
#include "Commander/Perception/Spatial/PositionField.h"
#include "Commander/Perception/Spatial/FieldSpots.h"
#include "Commander/Perception/Values/ValueModel.h"
#include "Commander/Perception/Values/SpotCost.h"
#include "Commander/Perception/Values/StandLoss.h"
#include "Commander/Perception/Tanks.h"
#include "Commander/Coordination/TeamPlan.h"
#include "TeamBotAI.h"
#include "Map.h"
#include "Timer.h"
#include <algorithm>
#include <cmath>

namespace Commander
{
    namespace
    {
        using PB = PositioningBehavior;

        // What the bot needs to keep while it moves, read once per tick.
        struct Context
        {
            Player* me = nullptr;
            Map* map = nullptr;
            PartyMemberFacts const* self = nullptr;
            uint8 roleBit = 0;
            Position3 here;
            bool hasHolder = false;     // healer: the member to stay in heal range of
            Position3 holder;
            Unit* victim = nullptr;     // ranged / melee: current target
            Position3 victimPos;
            float speed = 7.0f;
            // HEAL_RANGE / RANGED_RANGE, or longer by the bot's real range while a lasting aura
            // is up (StandLoss.h).
            float healRange = PB::HEAL_RANGE;
            float rangedRange = PB::RANGED_RANGE;
            SafeRoute::IdleCreatures const* idle = nullptr;    // creatures not fighting yet, around the bot
            PositionField const* field = nullptr;               // WorldModel::field: where the spots come from
        };

        using Loss = SpotCost::HazardLoss;

        struct Spot
        {
            Position3 pos;
            float dist = 0.0f;          // walk, yards (FieldSpots::Spot::WalkEstimate)
            float guardYd = 0.0f;       // ranged, lasting aura: walk from here to the healer (StandLoss::GUARD_YD)
            bool keepsReach = false;    // melee: victim still in melee reach from here
            bool taken = false;         // FieldSpots::Spot::taken
        };

        bool Contains(HazardZone const& z, Position3 const& p, float margin = 0.0f)
        {
            return HazardZones::Covers(z, p, margin);
        }

        // Fights next to its victim: melee damage, and a tank (it only has zones that everyone
        // leaves while they are cast, HAZARD_TANK).
        bool MeleeLike(uint8 roleBit)
        {
            return roleBit == HAZARD_MELEE || roleBit == HAZARD_TANK;
        }

        float HorizonSec(WorldModel const& world, HazardZone const& z)
        {
            // Copies: std::max takes references, and C++14 class constants have no definition.
            float const base = PB::HORIZON_SEC;
            float const maxH = PB::MAX_HORIZON_SEC;
            bool const ticks = z.kind == HazardKind::Pulse || z.kind == HazardKind::Ground;
            float h = ticks ? base : std::max(base, z.intervalSec);
            h = std::min(h, maxH);
            return std::max(1.0f, std::min(h, Value::FightRemainingSec(world)));
        }

        bool Escapes(HazardZone const& z, float walkSec)
        {
            return SpotCost::Dodges(z, walkSec);
        }

        // Hits of `z` within its horizon (SpotCost::ZoneHits). walkSec < 0: standing in it.
        // Otherwise: hits saved by leaving with that walk.
        float Hits(WorldModel const& world, HazardZone const& z, float walkSec)
        {
            return SpotCost::ZoneHits(z, HorizonSec(world, z), walkSec);
        }

        void AddLoss(WorldModel const& world, HazardZone const& z, PartyMemberFacts const& self, float hits, Loss& loss)
        {
            SpotCost::AddZoneLoss(world, z, self, hits, loss);
        }

        // Healer: the member most enemies are hitting; a tank bot wins ties and counts even
        // when nothing hits it yet.
        bool FindHolder(WorldModel const& world, ObjectGuid self, Position3& out)
        {
            float best = 0.0f;
            for (PartyMemberFacts const& m : world.party)
            {
                if (m.isPet || !m.alive || m.guid == self)
                    continue;
                float score = Tanks::IsTank(m) ? 5.0f : 0.0f;
                for (EnemyFacts const& e : world.enemies)
                    if (e.acting && e.victim == m.guid)
                        score += 10.0f;
                if (score > best)
                {
                    best = score;
                    out = m.pos;
                }
            }
            return best > 0.0f;
        }

        bool Los(Map* map, Position3 const& a, Position3 const& b)
        {
            return map->isInLineOfSight(a.x, a.y, a.z + PB::LOS_EYE_HEIGHT, b.x, b.y, b.z + PB::LOS_EYE_HEIGHT);
        }

        // Distance-only checks (no map queries). `allowRange`: Range zones may contain the point.
        bool CheapOk(Context const& ctx, WorldModel const& /*world*/, std::vector<HazardZone> const& zones,
                     Position3 const& p, bool allowRange)
        {
            for (HazardZone const& z : zones)
            {
                if (!z.DangerousTo(ctx.roleBit) || (allowRange && z.kind == HazardKind::Range))
                    continue;
                if (Contains(z, p))
                    return false;
            }
            // (Idle creatures: the field's idle layer drops covered cells, GeometryOk checks the
            // chosen one against this bot's own scan.)
            if (ctx.roleBit == HAZARD_HEALER && ctx.hasHolder && PackResolver::Distance(p, ctx.holder) > ctx.healRange)
                return false;
            if (ctx.roleBit == HAZARD_RANGED && ctx.victim && PackResolver::Distance(p, ctx.victimPos) > ctx.rangedRange)
                return false;
            return true;
        }

        // The zone's enemy is chasing the bot in melee and is free to follow (not rooted).
        bool ChasesMe(Context const& ctx, WorldModel const& world, HazardZone const& z)
        {
            // A cone pointed at the bot turns with it (HazardZone::aim).
            if (z.aim == ctx.self->guid)
                return true;
            if (z.onGround)
                return false;   // a place: the chase does not bring it along
            if (MeleeLike(ctx.roleBit))
                return false;   // melee stands next to it on purpose
            EnemyFacts const* e = world.FindEnemy(z.enemy);
            if (!e || e->victim != ctx.self->guid || !e->meleeEnabled || e->crowdControlled)
                return false;
            Unit const* unit = ctx.map->GetUnit(z.enemy);
            return unit && !unit->HasUnitState(UNIT_STATE_ROOT);
        }

        // A tank's victim that hits it and is free to walk comes along wherever it steps (out of
        // an area on the ground): no melee is lost but the walk. Not while it casts (it stands).
        bool FollowsTank(Context const& ctx)
        {
            return ctx.roleBit == HAZARD_TANK && ctx.victim && ctx.victim->GetVictim() == ctx.me &&
                   !ctx.victim->HasUnitState(UNIT_STATE_ROOT | UNIT_STATE_CAN_NOT_REACT_OR_LOST_CONTROL) &&
                   !ctx.victim->IsNonMeleeSpellCasted(false);
        }

        bool KeepsReach(Context const& ctx, Position3 const& p)
        {
            if (FollowsTank(ctx))
                return true;
            return MeleeLike(ctx.roleBit) && ctx.victim &&
                   ctx.me->CanReachWithMeleeAutoAttackAtPosition(ctx.victim, p.x, p.y, p.z, -0.5f);
        }

        // Live checks: not where an idle creature attacks this bot, the one it heals / hits in
        // sight, a safe path (out of an idle creature's circle it stands in: LeavingFrom).
        bool GeometryOk(Context const& ctx, Spot const& s)
        {
            if (ctx.idle->Near(s.pos))
                return false;
            if (ctx.roleBit == HAZARD_HEALER && ctx.hasHolder && !Los(ctx.map, s.pos, ctx.holder))
                return false;
            if (ctx.roleBit == HAZARD_RANGED && ctx.victim && !Los(ctx.map, s.pos, ctx.victimPos))
                return false;
            return SafeRoute::PathIsSafe(ctx.me, ctx.idle->LeavingFrom(ctx.here), s.pos, PB::MAX_PATH_DETOUR);
        }

        bool FindSpot(Context const& ctx, WorldModel const& world, std::vector<HazardZone> const& zones,
                      HazardZone const& zone, bool allowRange, uint32& checks, Spot& out)
        {
            // Field cells in a band just outside the zone (PositionField.h, FieldSpots.h).
            FieldSpots::Query q;
            q.center = zone.center;
            // A cone: out to its side too (the cells inside it fail CheapOk).
            // A lasting aura fills most of the room: its ring starts closer (StandLoss.h; at
            // RING_EXTRA Rivendare's 31 yd zone left no cell, rivendare-20261129-131621).
            float const extra = MeleeLike(ctx.roleBit) ? PB::MELEE_RING_EXTRA :
                StandLoss::IsLastingAura(zone, ctx.roleBit) ? StandLoss::LASTING_AURA_CLEAR_YD : PB::RING_EXTRA;
            q.minYd = zone.Cone() ? 0.0f : zone.radius + extra;
            q.maxYd = zone.radius + PB::RING_EXTRA + PB::SEARCH_BAND_YD;
            q.patrolBeforeSec = Value::FightRemainingSec(world);
            // Ranged out of a lasting aura: with the healer (StandLoss::GuardedHealer), its walk
            // there added to the walk out (both yards).
            PartyMemberFacts const* const guard = ctx.roleBit == HAZARD_RANGED && StandLoss::IsLastingAura(zone, ctx.roleBit)
                ? StandLoss::GuardedHealer(world, *ctx.self) : nullptr;
            std::vector<Spot> spots;
            for (FieldSpots::Spot const& c : FieldSpots::Collect(world, *ctx.self, q))
            {
                if (!CheapOk(ctx, world, zones, c.pos, allowRange))
                    continue;
                Spot s;
                s.pos = c.pos;
                s.dist = c.WalkEstimate(PB::PATH_FACTOR);
                s.guardYd = guard ? StandLoss::GuardWalkYd(*guard, s.pos) * PB::PATH_FACTOR : 0.0f;
                s.keepsReach = KeepsReach(ctx, s.pos);
                s.taken = c.taken;
                spots.push_back(s);
            }
            // Melee: points that keep the victim in reach first. Then nearest (with the walk to
            // the healer).
            std::sort(spots.begin(), spots.end(), [](Spot const& a, Spot const& b)
            {
                if (a.keepsReach != b.keepsReach)
                    return a.keepsReach;
                return a.dist + a.guardYd < b.dist + b.guardYd;
            });
            // Never across the keeps-reach line (the key jumps by far more than FieldSpots::TIE).
            FieldSpots::PreferFree(spots, [](Spot const& s) { return s.dist + s.guardYd + (s.keepsReach ? 0.0f : 10000.0f); },
                                   [](Spot const& s) { return s.taken; });
            for (Spot& s : spots)
            {
                if (checks >= PB::MAX_GEOMETRY_CHECKS)
                    return false;
                ++checks;
                if (GeometryOk(ctx, s))
                {
                    out = s;
                    return true;
                }
            }
            return false;
        }

        // Melee: updates the record of the last out-of-reach step (header "Melee out of reach")
        // and returns true while the bot is back inside that area after the step and its hold.
        bool MeleeGaveUp(TeamBotAI::HazardGiveUp& g, std::vector<HazardZone> const& zones,
                         Position3 const& here, uint32 nowMs)
        {
            if (g.enemy.IsEmpty())
                return false;
            HazardZone const* zone = nullptr;
            for (HazardZone const& z : zones)
            {
                if (z.enemy == g.enemy && z.spellId == g.spellId)
                {
                    zone = &z;
                    break;
                }
            }
            uint32 const sinceMs = WorldTimer::getMSTimeDiff(g.movedMs, nowMs);
            bool const late = sinceMs >= g.holdMs + PB::MELEE_RETURN_MS;
            bool clear = !zone;
            if (zone && !Contains(*zone, here))
            {
                // Out: the step happened. Re-armed once the bot leaves again after coming back,
                // or when it does not come back (the step was not undone by the chase).
                g.left = true;
                clear = g.returned || late;
            }
            else if (zone)
            {
                if (g.left && sinceMs >= g.holdMs)
                    g.returned = true;
                else if (!g.left && late)
                    clear = true;       // the step was never executed (lost to another proposal)
            }
            if (clear)
            {
                g = TeamBotAI::HazardGiveUp();
                return false;
            }
            return g.returned;
        }

        char const* Reason(HazardZone const& primary, bool lethal, bool dodge)
        {
            if (lethal)
                return "leave lethal area";
            if (dodge)
                return "dodge area cast";
            if (primary.kind == HazardKind::Range)
                return "leave control range";
            return primary.control ? "leave control area" : "leave damage area";
        }

        // Value of moving to `spot` (header comment); false if nothing is gained.
        // `outOfReach`: melee step that leaves the victim's reach for the horizon (not a dodge).
        bool MakeProposal(Context const& ctx, WorldModel const& world, std::vector<HazardZone> const& zones,
                          HazardZone const& primary, Spot const& spot, Loss const& stay, Proposal& p,
                          bool& outOfReach)
        {
            outOfReach = false;
            PartyMemberFacts const& self = *ctx.self;
            float const walkSec = spot.dist / ctx.speed;      // dist: grid walk (or straight x PATH_FACTOR)

            Loss saved, added;
            float awaySec = 0.0f;       // melee: time out of reach (no dodge)
            float dodgeUntil = 0.0f;    // latest end of a cast this move dodges
            bool allDodges = true;
            bool anyEscaped = false;
            for (HazardZone const& z : zones)
            {
                if (!z.DangerousTo(ctx.roleBit) || z.aim == self.guid)
                    continue;
                bool const inHere = Contains(z, ctx.here);
                bool const inThere = Contains(z, spot.pos);
                if (inHere && !inThere)
                {
                    anyEscaped = true;
                    AddLoss(world, z, self, Hits(world, z, walkSec), saved);
                    if (Escapes(z, walkSec))
                        dodgeUntil = std::max(dodgeUntil, z.castRemainingSec);
                    else
                        allDodges = false;
                    awaySec = std::max(awaySec, HorizonSec(world, z));
                }
                else if (!inHere && inThere)
                    AddLoss(world, z, self, Hits(world, z, -1.0f), added);
            }
            if (!anyEscaped)
                return false;

            float benefit = saved.points - added.points;
            float const moveDamage = stay.damage - saved.damage + added.damage;
            bool const lethal = stay.damage >= float(self.health) && moveDamage < float(self.health);
            if (lethal)
                benefit += Value::DeathPenalty(self);

            float holdSec = walkSec + PB::HOLD_EXTRA_MS / 1000.0f;
            if (dodgeUntil > 0.0f)
                holdSec = std::max(holdSec, dodgeUntil + SpotCost::DODGE_SLACK_SEC);
            float cost;
            if (MeleeLike(ctx.roleBit) && !spot.keepsReach)
            {
                // Out of melee until the dodged cast ends, or for the horizon.
                float const away = allDodges ? dodgeUntil : awaySec;
                cost = Value::LostAction(world, self, walkSec + away);
                // Fix: away for the horizon held up to MAX_HORIZON_SEC and, re-proposed after
                // each chase back in, kept the bot out of melee for most of the fight. Hold at
                // most MELEE_AWAY_MAX_SEC; Propose then lets it fight inside (MeleeGaveUp).
                // Benefit and cost both stay counted over the horizon.
                float const maxAway = PB::MELEE_AWAY_MAX_SEC;
                holdSec = std::max(holdSec, walkSec + (allDodges ? away : std::min(away, maxAway)));
                outOfReach = !allDodges;
            }
            else
                cost = Value::LostAction(world, self, walkSec);

            p.tier = lethal ? ProposalTier::Urgent : ProposalTier::Assigned;
            p.source = "position";
            p.reason = Reason(primary, lethal, dodgeUntil > 0.0f);
            p.action.type = BotActionType::MoveTo;
            p.action.x = spot.pos.x;
            p.action.y = spot.pos.y;
            p.action.z = spot.pos.z;
            p.action.holdMs = uint32(holdSec * 1000.0f);
            p.SetValue(benefit, cost);
            return true;
        }

        // The step out of the zones the bot stands in: the best spot and its proposal (header
        // "Where" and "Value"). `gaveUp`: melee is back inside the area of its last out-of-reach
        // step (MeleeGaveUp). False = staying costs nothing or no spot is usable. Read only:
        // Propose records the melee step (m_hazardGiveUp) itself.
        // Shared by Propose and CastBreakBenefit: a cast was stopped for a step that Propose then
        // could not find (Unholy Aura fills Rivendare's room), the rotation cast again and the
        // next stop came 2 s later, so a mage never finished a 2.5 s Frostbolt
        // (rivendare-20261128-210517).
        bool FindMove(TeamBotAI const* bot, WorldModel const& world, std::vector<HazardZone> const& zones,
                      Context& ctx, bool gaveUp, Proposal& p, HazardZone const*& zoneOut, bool& outOfReach)
        {
            Player* me = ctx.me;
            // Zones the bot is clearly inside (trigger) and the expected loss of staying.
            std::vector<HazardZone const*> inside;
            Loss stay;
            for (HazardZone const& z : zones)
            {
                if (!z.DangerousTo(ctx.roleBit) || !Contains(z, ctx.here))
                    continue;
                // The area of an enemy chasing this bot moves with it: a step out is undone by the
                // chase, and stepping straight away again and again walked a mage 100 yd from the
                // party (strat-20261101-224637). Running to the tank is EscapeBehavior's job.
                if (ChasesMe(ctx, world, z))
                    continue;
                AddLoss(world, z, *ctx.self, Hits(world, z, -1.0f), stay);
                if (Contains(z, ctx.here, PB::ENTER_MARGIN))
                    inside.push_back(&z);
            }
            if (inside.empty() || stay.points <= 0.0f)
                return false;
            // Worst zone first: its ring is tried first.
            std::sort(inside.begin(), inside.end(), [&](HazardZone const* a, HazardZone const* b)
            {
                return a->hitChance * HazardZones::HitPoints(world, *a, *ctx.self) / a->intervalSec >
                       b->hitChance * HazardZones::HitPoints(world, *b, *ctx.self) / b->intervalSec;
            });

            ctx.field = world.field.get();
            if (!ctx.field)
                return false;   // built whenever the party fights (PositionFieldBuilder)

            // Scanned only once the bot is in a zone (a grid visit; a few ticks per area).
            SafeRoute::IdleCreatures const idle(me);
            ctx.idle = &idle;

            ctx.speed = std::max(1.0f, me->GetSpeed(MOVE_RUN));
            ctx.healRange = std::max(PB::HEAL_RANGE, StandLoss::HealRange(world, *ctx.self));
            ctx.rangedRange = PB::RANGED_RANGE + (StandLoss::CastRange(world, *ctx.self) - StandLoss::RANGED_CAST_RANGE);
            if (ctx.roleBit == HAZARD_HEALER)
                ctx.hasHolder = FindHolder(world, me->GetObjectGuid(), ctx.holder);
            else if (Unit* victim = me->GetVictim())
            {
                if (victim->IsAlive())
                {
                    ctx.victim = victim;
                    ctx.victimPos.x = victim->GetPositionX();
                    ctx.victimPos.y = victim->GetPositionY();
                    ctx.victimPos.z = victim->GetPositionZ();
                }
            }

            bool const hasRangeZone = std::any_of(zones.begin(), zones.end(),
                [&](HazardZone const& z) { return z.kind == HazardKind::Range && z.DangerousTo(ctx.roleBit); });

            // Pass 1: out of every zone. Pass 2: Range zones (second priority) may stay.
            uint32 checks = 0;
            for (uint32 pass = 0; pass < (hasRangeZone ? 2u : 1u); ++pass)
            {
                bool const allowRange = pass == 1;
                uint32 tried = 0;
                for (HazardZone const* zone : inside)
                {
                    if (tried++ >= PB::MAX_ZONES_TRIED || checks >= PB::MAX_GEOMETRY_CHECKS)
                        break;
                    if (allowRange && zone->kind == HazardKind::Range)
                        continue;
                    Spot spot;
                    if (!FindSpot(ctx, world, zones, *zone, allowRange, checks, spot))
                        continue;
                    Proposal candidate;
                    bool away = false;
                    if (!MakeProposal(ctx, world, zones, *zone, spot, stay, candidate, away))
                        continue;
                    // Already stepped out once and came back: fight inside. Lethal steps still go.
                    // Only for that same area: a step out of another one still goes.
                    TeamBotAI::HazardGiveUp const& last = bot->m_hazardGiveUp;
                    if (away && gaveUp && candidate.tier != ProposalTier::Urgent &&
                        last.enemy == zone->enemy && last.spellId == zone->spellId)
                        continue;
                    p = candidate;
                    zoneOut = zone;
                    outOfReach = away;
                    return true;
                }
            }
            return false;
        }
    }

    bool PositioningBehavior::AppliesTo(TeamBotAI const* bot) const
    {
        return HazardZones::RoleBit(bot->GetRole()) != 0;
    }

    namespace
    {
        // Movement belongs to another module (Propose's first checks).
        bool MovementOwnedElsewhere(TeamPlan const& plan)
        {
            return plan.retreat.active || plan.pull.phase == PullPhase::Approach || plan.pull.phase == PullPhase::Return;
        }
    }

    bool PositioningBehavior::WantsTickNow(TeamBotAI const* bot, WorldModel const& world, TeamPlan const& plan) const
    {
        if (MovementOwnedElsewhere(plan))
            return false;
        PartyMemberFacts const* self = world.FindMember(bot->me->GetObjectGuid());
        uint8 const roleBit = HazardZones::RoleBit(bot->GetRole());
        if (!self || !self->CanAct() || !roleBit)
            return false;
        for (HazardZone const& z : HazardZones::Get(world))
            if (z.DangerousTo(roleBit) && Contains(z, self->pos, ENTER_MARGIN))
                return true;
        return false;
    }

    float PositioningBehavior::CastBreakBenefit(TeamBotAI const* bot, WorldModel const& world, TeamPlan const& plan,
                                                uint32 castLeftMs, char const*& reason) const
    {
        if (MovementOwnedElsewhere(plan))
            return 0.0f;
        Player* me = bot->me;
        if (me->HasUnitState(UNIT_STATE_ROOT))
            return 0.0f;
        Context ctx;
        ctx.roleBit = HazardZones::RoleBit(bot->GetRole());
        ctx.self = world.FindMember(me->GetObjectGuid());
        if (!ctx.roleBit || !ctx.self || !ctx.self->CanAct())
            return 0.0f;
        ctx.me = me;
        ctx.map = me->GetMap();
        ctx.here.x = me->GetPositionX();
        ctx.here.y = me->GetPositionY();
        ctx.here.z = me->GetPositionZ();
        float const speed = std::max(1.0f, me->GetSpeed(MOVE_RUN));
        float const castLeftSec = castLeftMs / 1000.0f;

        Loss waiting;
        bool dodge = false;
        for (HazardZone const& z : HazardZones::Get(world))
        {
            if (!z.DangerousTo(ctx.roleBit) || !Contains(z, ctx.here, ENTER_MARGIN) || ChasesMe(ctx, world, z))
                continue;
            float const toEdge = HazardZones::ExitYd(z, ctx.here) + RING_EXTRA;
            float const walkSec = toEdge * PATH_FACTOR / speed;
            float hits;
            if (z.casting)
            {
                // The cast in progress: dodged now, not after the own cast.
                hits = Escapes(z, walkSec) && !Escapes(z, castLeftSec + walkSec) ? 1.0f : 0.0f;
                dodge = dodge || hits > 0.0f;
            }
            else
                hits = castLeftSec / z.intervalSec;
            AddLoss(world, z, *ctx.self, hits, waiting);
        }
        if (waiting.points <= 0.0f)
            return 0.0f;
        // Only for a step Propose takes: no usable spot (an area filling the room), the cast is
        // worth finishing. The melee record as Propose reads it (not updated here).
        {
            TeamBotAI::HazardGiveUp const& g = bot->m_hazardGiveUp;
            bool const gaveUp = MeleeLike(ctx.roleBit) && !g.enemy.IsEmpty() && g.returned;
            Proposal step;
            HazardZone const* zone = nullptr;
            bool outOfReach = false;
            if (!FindMove(bot, world, HazardZones::Get(world), ctx, gaveUp, step, zone, outOfReach))
                return 0.0f;
            // ... and one the arbiter keeps (benefit > cost): a healer's walk costs its healing,
            // the step was dropped after each break, the heal started again and was broken 2 s
            // later, so no heal landed on the dying tank for 7 s (rivendare-20261129-151545).
            if (step.valued && step.benefit <= step.cost)
                return 0.0f;
        }
        float benefit = waiting.points;
        bool const lethal = waiting.damage >= float(ctx.self->health);
        if (lethal)
            benefit += Value::DeathPenalty(*ctx.self);
        reason = lethal ? "area: staying until the cast ends kills" :
                 dodge  ? "area: dodge the area cast before mine ends" : "area: hits while finishing the cast";
        return benefit;
    }

    void PositioningBehavior::Propose(TeamBotAI const* bot, WorldModel const& world,
                                      TeamPlan const& plan, std::vector<Proposal>& out) const
    {
        // The retreat owns movement (Override tier); the pull owns it while the tank goes out
        // and brings the pack back.
        if (plan.retreat.active)
            return;
        if (plan.pull.phase == PullPhase::Approach || plan.pull.phase == PullPhase::Return)
            return;

        Player* me = bot->me;
        if (!world.InFight(me->IsInCombat()) || me->HasUnitState(UNIT_STATE_ROOT))
            return;
        Context ctx;
        ctx.roleBit = HazardZones::RoleBit(bot->GetRole());

        // A MoveTo (this module's or another's) is under way: let it finish.
        if (bot->IsMovementHeld() && me->IsMoving())
        {
            // Fix: without a proposal the original rotation runs on the next tick and its first
            // cast-time spell (a heal, a Frostbolt) stops the walk (DoCastSpell -> StopMoving):
            // the bot stood in the zone casting and only got out one tick of walking per cast.
            // Healers and ranged hold still-walking moves; score 0 loses to every valued
            // proposal of the same tier (benefit > cost), and Urgent proposals still win.
            // Other movers of healers / ranged (pull, retreat) run while this module is off;
            // a UseObject walk is valued and wins over this Hold.
            if (ctx.roleBit == HAZARD_HEALER || ctx.roleBit == HAZARD_RANGED)
            {
                Proposal hold;
                hold.tier = ProposalTier::Assigned;
                hold.score = 0.0f;
                hold.source = "position";
                // (any module's walk, not only this one's: the reason said "walking out of an
                // area" up to 2026-11-25 and read in reviews as a hazard walk)
                hold.reason = "a walk under way, keep walking";
                hold.action.type = BotActionType::KeepWalking;
                out.push_back(hold);
            }
            return;
        }
        ctx.self = world.FindMember(me->GetObjectGuid());
        if (!ctx.roleBit || !ctx.self || !ctx.self->CanAct())
            return;

        std::vector<HazardZone> const& zones = HazardZones::Get(world);

        ctx.me = me;
        ctx.map = me->GetMap();
        ctx.here.x = me->GetPositionX();
        ctx.here.y = me->GetPositionY();
        ctx.here.z = me->GetPositionZ();

        uint32 const nowMs = WorldTimer::getMSTime();
        bool const gaveUp = MeleeLike(ctx.roleBit) && MeleeGaveUp(bot->m_hazardGiveUp, zones, ctx.here, nowMs);
        if (zones.empty())
            return;

        Proposal p;
        HazardZone const* zone = nullptr;
        bool outOfReach = false;
        if (!FindMove(bot, world, zones, ctx, gaveUp, p, zone, outOfReach))
            return;
        if (outOfReach)
        {
            // Record the out-of-reach step (header "Melee out of reach").
            TeamBotAI::HazardGiveUp& g = bot->m_hazardGiveUp;
            g = TeamBotAI::HazardGiveUp();
            g.enemy = zone->enemy;
            g.spellId = zone->spellId;
            g.movedMs = nowMs;
            g.holdMs = p.action.holdMs;
        }
        out.push_back(p);
    }
}
