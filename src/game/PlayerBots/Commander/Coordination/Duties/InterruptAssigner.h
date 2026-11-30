/*
 * PartyBot Commander layer 2: who interrupts which enemy (step 4).
 * Design: .kiro/docs/2026-11-01-interrupt-assignment.md
 *
 * Duties module (2026-11-03): one need per enemy worth an interrupter, one candidate per usable
 * ability of each bot, ranked by the SCORE_* below; value = benefit - InterruptActionCost
 * (the cooldown is weighed for the whole team through OfferReserves, 2026-11-17). DutyAllocator picks the primary and the
 * backup (DutyAllocator.h), so a bot primary for another duty kind is not primary here.
 *
 * The doctrine's stamps first (2026-11-13): an ability whose control ends on the next hit
 * (InterruptAbility::breaksOnDamage, Gouge) is not offered on an enemy stamped NoMez (the
 * area pile, fodder, cleanup), the same rule as CrowdControlAssigner; logged as rejected.
 */

#ifndef MANGOS_COMMANDER_INTERRUPT_ASSIGNER_H
#define MANGOS_COMMANDER_INTERRUPT_ASSIGNER_H

#include "Commander/Coordination/IAssigner.h"

namespace Commander
{
    class InterruptAssigner : public IAssigner
    {
    public:
        static constexpr float RANGE_SLACK = 2.0f;          // yards added to spell range for "in range"
        static constexpr float SCORE_IN_RANGE = 2.0f;
        static constexpr float SCORE_PER_YARD_OUT = 0.1f;   // penalty per yard outside range
        static constexpr float SCORE_PER_COOLDOWN_SEC = 0.05f;
        static constexpr float SCORE_ALREADY_ON_TARGET = 1.0f;
        static constexpr float SCORE_STICKY = 1.5f;         // keep last assignment
        // The same in points, on the candidate's value (benefit - cost; DutyAllocator weighs
        // whole allocations by it, the SCORE_* only order the candidates of one enemy).
        static constexpr float STICKY_POINTS = 0.5f;
        static constexpr float SCORE_TANK = -0.5f;          // tanks prefer holding threat
        // Not ready: planning, or on a live cast its cooldown ends before the cast does
        // (InterruptAbility::readyInMs + REACTION_SEC).
        static constexpr float SCORE_NOT_READY = -3.0f;
        // Ranged ability without line of sight to the live caster (EnemyFacts::outOfSight):
        // never primary, last choice as backup.
        static constexpr float SCORE_NO_SIGHT = -5.0f;
        // The bot keeps failing to cast this ability on this enemy (PartyMemberFacts::
        // IsFailingCast): never primary, last choice as backup, until a cast of it goes out or
        // the failures are BotDirectives::CAST_FAILURE_MEMORY_MS old.
        static constexpr float SCORE_FAILING = -5.0f;
        // Out of range: primary only for a bot that walks in (not the tank: InterruptBehavior
        // "go to caster" for melee, "step in" for ranged) and only if walking in plus this
        // reaction time ends before the cast does: the time left of a live cast, the planned
        // cast's whole cast time (InterruptDuty::plannedCastSec; unknown: no limit). Planned,
        // a ranged damage dealer counts as in reach (RangedStanceBehavior keeps the caster in
        // its range). It can still be backup.
        static constexpr float REACTION_SEC = 0.5f;

        char const* GetId() const override { return "interrupt"; }
        AssignStage GetStage() const override { return AssignStage::Duties; }
        void Offer(WorldModel const& world, TeamPlan const& plan, std::vector<DutyNeed>& out) const override;
        // Team cooldown budget (2026-11-17): every expected later cast (CastValues::ExpectedCasts)
        // with the ready bot abilities that could stop it. Not offered when one of them is back
        // from its cooldown before the cast can come (spending it loses nothing).
        void OfferReserves(WorldModel const& world, TeamPlan const& plan, std::vector<DutyReserve>& out) const override;
        void Apply(WorldModel const& world, std::vector<DutyResult> const& results, TeamPlan& plan) const override;
        void Clear(TeamPlan& plan) const override;
    };
}

#endif
