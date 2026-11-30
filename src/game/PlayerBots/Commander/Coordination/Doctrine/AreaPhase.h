/*
 * PartyBot Commander layer 2 (brain), situation step: the area phase (.kiro/docs/2026-11-08-aoe-phase.md).
 * Before 2026-11-08 each damage dealer bot decided its own area spells in the cerebellum
 * (AreaDamageBehavior): a mage opened Blizzard 0.8 s after the tank's line of sight hide
 * ended (three enemies the tank had not touched), the tank was sent off a patrol's path in the
 * middle of the channel and seven enemies came to the mage (strat-20261108-161025). Now the
 * brain decides who, which spell, where and what first; AreaDamageBehavior only carries it out.
 *
 * Not while: no fight, a retreat, the pull's Approach / Return, Settle while the damage
 * dealers hold or the tank waits for the pack or hides from casters (PullPlan).
 * Tanks sent elsewhere (TeamPlan::fightSpot moving: the tank takes the pile to another spot;
 * read as FightSpotAssigner left it this refresh) take nothing back: AggroTurnCost::Options::busyTanks.
 *
 * Several casters (user 2026-11-15: with two mages only one ever cast Blizzard and put its Ice
 * Barrier up first): every area dealer bot has its own part of the plan (TeamPlan::AreaPlan:
 * casts, waits, preps, reservations, room casters). The casts are planned one after another,
 * the best first; each later one is valued with the damage the earlier ones put on the same
 * enemies (AreaValue "Others") and the tank's wait with their threat too. A second spell on
 * the same pile only goes when it still pays.
 *
 * One caster's spells (user 2026-11-29, rivendare-20261129-151545: Blizzard for 1400 mana, net
 * 36, beat Arcane Explosion, net 30, on two full skeletons; a second Arcane Explosion 1.5 s
 * later kills them for less): its best paying candidate is the one with the most score per
 * second it keeps the caster busy (AreaValue::Result::busySec + the walk there, walk cost /
 * ContributionPerSec). Between casters the order stays by score.
 * Commitment (flamelash-20261130-153119: Arcane Explosion, Blizzard and Flamestrike took turns
 * every refresh, the mage walked in for one and out again): the caster's spell of the last
 * refresh (same spell, centre and aim) gets STICKY_POINTS on its score and its rate times
 * STICKY_RATE_FACTOR; another spell of that caster takes over only when its rate is that
 * much better, or the kept one no longer pays.
 *
 * 1. Each bot channelling an area spell (PartyMemberFacts::areaChannel): its spell is its channel
 *    (step Channel), valued by AreaValue on the ticks left (paid). endCost = its net now -
 *    its net with every tank busy (what sending the tank away costs, Stragglers pays it).
 * 2. Then, over and over, every other damage dealer bot, every ready area spell (AreaSpellFacts), every centre
 *    (ground spell: each acting enemy within range; else around the caster), valued by
 *    AreaValue for the whole spell (never "start and stop after a few ticks"):
 *      here   cast from where it stands (in range);
 *      spot   ground channels: AreaPlace.h (doc .kiro/docs/2026-11-12-mage-hold.md 3.2). Nothing
 *             runs at the caster: the best place of the position field (AreaSpot.h) and the
 *             centre moved to the near side of what it covers; its net - the walk. Enemies
 *             run at it: one candidate, ahead of the first of them, from here, only when the
 *             ticks before it arrives pay. The cerebellum checks sight and path to
 *             AreaPlan::spots in order and casts from where it stands when none is usable
 *             (netHere); the spell goes to the ground point AreaPlan::centrePos;
 *      shield its own shield first (SelfShield, Ice Barrier) whenever it is ready and not up
 *             (user 2026-11-12, doc .kiro/docs/2026-11-12-mage-hold.md 3.6: on cooldown
 *             before every area spell); the value is with the absorb, the score adds
 *             max(0, net with - net without - LostAction(GCD) - ManaWorth(its mana)).
 *    The best positive net wins (the caster's spell of the last refresh gets STICKY_POINTS);
 *    its caster is done, the others go round again until none pays.
 *    Coming (Rivendare script doc 3.2, user 2026-11-29): enemies running at the members within
 *    StandLoss::GUARD_YD of the caster (Runners::TargetOf: a boss module's EnemyFacts::heading
 *    too) are judged where they will be once they came (AreaValue::Request::inSec = when each
 *    arrives, COMING_*): the spell around the caster, a ground spell on the member most of them
 *    run at. Its rate counts the wait as busy time filled with its usual output (score +
 *    Value::ContributionPerSec x wait) / (busy + wait): a late kill, not time stood idle. Its
 *    best one later: an AreaWait::Coming (no prep, no shield step); meanwhile its rotation's
 *    casts that end before the wait do (Constraints::LongCastHeld) and AreaRoomBehavior keeps
 *    no room from the enemies it waits for.
 * 3. Or that caster waits (2026-11-12, doc .kiro/docs/2026-11-11-aoe-threat.md 4.3 / 4.4;
 *    AreaPlan::waits, no spell for it): when starting later is worth more than now, a wait of `sec`
 *    costing net(later) x sec / the spell's length:
 *      Tank    every enemy it would turn is on the main tank: later nobody turns (net + turn
 *              loss), sec = their ThreatRunway shortfalls through the spell / ThreatGap::
 *              FillRate (the tank goes for them: TankTargets values the same runways, ThreatRisk).
 *              Not when their total did not shrink for TANK_STALL_MS.
 *      Shield  its shield is on cooldown: later with it (as the shield step), sec = the cooldown.
 *    Meanwhile its spot is the prep spot below (it walks there while it waits).
 * While the pull holds the party (the "not while" above, not a retreat), the
 * casters get ready (AreaPlan::preps; doc 4.4, 4.5, 8, user 2026-11-12: stand there first, a
 * turn predicted is too late):
 *   who     under the Area tactic every caster it counts on (DoctrinePlan::areaThreat); before
 *           the fight (no tactic yet) the area dealers when the pull expects at least
 *           TacticalDoctrine::AREA_MIN enemies (AreaIntent::PlannedCasters);
 *   centre  the enemy on the main tank nearest it, else the planned fight spot (PullPlan::
 *           PlannedFightSpot);
 *   spot    AreaSpot for that centre (AreaValue only with enemies there);
 *   shield  whenever it is ready and not up (doc mage-hold 3.6), worth the health it takes
 *           (before the fight too).
 * Both: a healer bot's Power Word: Shield (SurvivalAbility Absorb, not self only, ready, in
 *   range, the caster without Weakened Soul) when net with it - net without > LostAction(healer,
 *   GCD) + ManaWorth(healer, mana) (user 2026-11-08: the party protects the caster).
 *   tauntReserve = net - net without the tanks' taunts (RescueAssigner charges it to a taunt
 *   spent on an enemy outside the area).
 * Room (AreaPlan::roomCasters, doc .kiro/docs/2026-11-12-mage-hold.md 3.3.1, 3.4): the area
 *   casters keep their own room from what runs at them (AreaRoomBehavior): the casters of the
 *   phase, waiting or getting ready, and the last refresh's while an enemy is on them; none of
 *   them: the ones the tactic counts on; each a bot that can hold enemies around itself (a flee
 *   stop with a radius: Frost Nova).
 * Reservation (AreaPlan::reserved, 2026-11-13, a 预约: the condition is checked every
 *   refresh, the caster gets ready now): each caster of a spell to start (Move, Shield, Cast),
 *   of a wait or of the prep; one this refresh does not name keeps the last one for
 *   RESERVE_HOLD_MS while it can act and has an area spell ready. Not during its channel (that is its spell).
 *   It starts no spell with a cast or channel time but its area spells (TeamPlan::
 *   ForbidsLongCast): the step is re-judged every refresh and dropped for one or a few now and
 *   then; a 2.5 s Frostbolt the rotation began in such a gap went on while the brain wanted
 *   the Blizzard (a cast is never re-judged), twice in strat-20261113-235712 (4.6 s).
 * Calculation trace: scope "area" (label = what came of it, data = the plan and the
 *   reservation), one "areacand" per step 2 candidate with its value or why it has none.
 * Pure (facts and plan).
 */

#ifndef MANGOS_COMMANDER_AREA_PHASE_H
#define MANGOS_COMMANDER_AREA_PHASE_H

#include "Commander/Coordination/IAssigner.h"

namespace Commander
{
    struct AreaPlan;

    class AreaPhaseAssigner : public IAssigner
    {
    public:
        static constexpr float STICKY_POINTS = 1.0f;
        // Header "Commitment": the last refresh's spell of a caster, its rate times this.
        static constexpr float STICKY_RATE_FACTOR = 1.3f;
        // The Tank wait gives up when the total shortfall did not shrink by TANK_PROGRESS_MIN
        // threat for TANK_STALL_MS (no rage, nothing reaches, someone keeps adding threat).
        static constexpr uint32 TANK_STALL_MS = 3000;
        static constexpr float TANK_PROGRESS_MIN = 1.0f;
        // Reservation (header): kept this long after the last refresh that named the caster
        // (one global cooldown: a refresh or a few without a phase do not free it).
        static constexpr uint32 RESERVE_HOLD_MS = 1500;
        // Header 2 "Coming": enemies arriving in COMING_MIN_SEC .. COMING_MAX_SEC count; waits
        // closer than COMING_STEP_SEC are one, at most COMING_WAITS judged (a cast of the
        // rotation that ends AreaWaitPlan::CAST_MARGIN_SEC before the wait is over is not held).
        static constexpr float COMING_MIN_SEC = 0.5f;
        static constexpr float COMING_MAX_SEC = 8.0f;
        static constexpr float COMING_STEP_SEC = 0.5f;
        static constexpr uint32 COMING_WAITS = 4;

        // Same id as AreaDamageBehavior: `.partybot ai module aoe off` switches both.
        char const* GetId() const override { return "aoe"; }
        AssignStage GetStage() const override { return AssignStage::Situation; }
        void Assign(WorldModel const& world, TeamPlan& plan) const override;
        void Clear(TeamPlan& plan) const override;

    private:
        // Steps 1-3 and the prep (header); `prev` = the last refresh's plan. Returns what came
        // of it (the calculation trace's label).
        static char const* Plan(WorldModel const& world, TeamPlan& plan, AreaPlan const& prev);
    };
}

#endif
