/*
 * PartyBot Commander layer 2: kill priority of enemies (Evaluate) and must-kill intercepts.
 * Design: .kiro/docs/2026-11-01-focus-assignment.md
 * Since 2026-11-07 the party focus is chosen by TargetAssigner (TargetAssigner.h), together with
 * every bot's target; this module offers the intercepts and provides the scores below.
 *
 * Focus (TeamPlan::focus): one enemy the damage dealers kill first. Kill order follows
 * Smith's rule (weighted shortest job first): highest harm rate / kill time first.
 *   harm rate (points/s) = Value::HitDps on its victim
 *                        + heal and mana drain spells: CastValues::Evaluate points / repeat interval
 *                        + one-off bonuses / ONE_OFF_HORIZON_SEC (about to flee, support summon,
 *                          summon that dies in a few hits)
 *   kill time (s)        = health / party damage per second (whole party on it)
 *   score                = harm rate / kill time
 * Swapping two kills i (focus) before j (current) saves w_i * t_j - w_j * t_i points, which
 * is what FocusBehavior uses as the benefit of a switch (times the bot's share of damage).
 *
 * Intercepts (TeamPlan::intercepts): enemies one bot kills at once without moving the party
 * focus (walking bombs, summons running at a healer). Combat scenarios 8 and 11. Also (since
 * 2026-11-26) an enemy casting something worth stopping that one candidate kills alone before
 * the cast ends (CastKillSec within castRemainingMs; worth the cast x CAST_KILL_SHARE, skipped
 * while an interrupter is primary on it: DutyKeyKind::CastStopped).
 * Since 2026-11-03 offered to DutyAllocator (one primary duty per bot, shared with interrupts):
 * candidates are ranged damage dealers within INTERCEPT_RANGE and melee within
 * MELEE_INTERCEPT_RANGE (ranged within PATROL_INTERCEPT_RANGE for patrol casters), ranked by the
 * lowest switch cost (Perception/Values/SwitchCost.h; the previous interceptor gets
 * INTERCEPT_STICKY_YARDS of walking off), and only if the intercept is worth more than the switch.
 * A summon on a non-tank member or a protected ally (a loose enemy, the tank's rescue is the
 * other way): each candidate is worth what its own kill saves the victim, the hits between its
 * kill time (CastKillSec) and ONE_OFF_HORIZON_SEC; a kill that takes longer is worth nothing
 * (since 2026-11-29, wyrmthalak-20261129-184601: before, the summon's whole 10 s of hits, so a
 * mage "intercepted" a 13,920 health elite on the player, pulled it onto itself and kept the
 * tank's Taunt away).
 * Until then: ranged first, then melee, nearest first.
 * A hostile totem near the party (WorldModel::targeted with `listed`, WorldModelBuilder::ListTotems:
 * it has no threat list, so it is never in `enemies`) is an intercept too (since 2026-11-30,
 * jammalan-20261130-163124): its spell's harm per second (CastValues::TotemHarmRate) over
 * ONE_OFF_HORIZON_SEC, each candidate worth the part after its own kill time.
 */

#ifndef MANGOS_COMMANDER_FOCUS_ASSIGNER_H
#define MANGOS_COMMANDER_FOCUS_ASSIGNER_H

#include "Commander/Coordination/IAssigner.h"
#include <string>

namespace Commander
{
    struct EnemyFacts;
    struct PartyMemberFacts;

    // Kill priority of one enemy (see file comment).
    struct FocusScore
    {
        float harmRate = 0.0f;      // points per second it costs us while alive
        float killSec = 0.0f;       // seconds the whole party needs to kill it
        float score = 0.0f;         // harmRate / killSec
        std::string reason;         // which parts contributed, for `.partybot ai plan`
    };

    class FocusAssigner : public IAssigner
    {
    public:
        // Keep the current focus while its score is at least this share of the best one.
        static constexpr float STICKY_SHARE = 0.7f;
        // Enemies seen for less than this are left to the tank first (same window as
        // ThreatBehavior::NEW_ENEMY_SETTLE_SEC).
        static constexpr float NEW_ENEMY_SETTLE_SEC = 3.0f;
        // One-off bonuses (points) are spread over this many seconds to become a harm rate:
        // "lost within the next ~10 s if it is not dead by then".
        static constexpr float ONE_OFF_HORIZON_SEC = 10.0f;
        // Intercept result detail: the target switch is Urgent (a bomb, a patrol's caster, a
        // summon whose victim dies within the horizon: Value::SurviveAllSec). Else Assigned
        // (2026-11-12; before every intercept was Urgent, whatever its points).
        static constexpr uint8 DETAIL_URGENT = 1;
        // About to flee (health within FleePredictor::WINDOW_PCT above its flee line) or
        // running: what having the party on it saves, FleeFacts::FocusSaves (the whole run's
        // joiners minus a focused kill's, Perception/Forecast/FleePredictor.h). Nothing to call: no
        // bonus. Since 2026-11-08; before that a flat 10 points. A runner stays eligible
        // (EnemyFacts::HitWhileControlled).
        // Summon the party kills within this many seconds ("a few hits").
        static constexpr float QUICK_KILL_SEC = 2.0f;
        static constexpr float QUICK_KILL_POINTS = 3.0f;
        // Shortest kill time used in the score, so a 1 hp add does not get an infinite score.
        static constexpr float MIN_KILL_SEC = 0.5f;

        // Intercepts: who may take one. Ranged bots within INTERCEPT_RANGE of the enemy,
        // melee bots only when the enemy is already close (no running across the room).
        static constexpr float INTERCEPT_RANGE = 40.0f;
        static constexpr float MELEE_INTERCEPT_RANGE = 10.0f;
        // Caster in a patrol's path (PatrolGuardPlan::kill): ranged only, within spell range
        // (the chase into the path is blocked, they cannot walk closer).
        static constexpr float PATROL_INTERCEPT_RANGE = 30.0f;
        static constexpr float INTERCEPT_STICKY_YARDS = 5.0f;   // previous interceptor counts as this much closer

        // Switch cost reach (Perception/Values/SwitchCost.h): spell range of a ranged bot, melee reach.
        static constexpr float RANGED_REACH = 30.0f;
        static constexpr float MELEE_REACH = 5.0f;

        // Duties module (2026-11-03): intercepts are offered as needs, Apply writes them.
        AssignStage GetStage() const override { return AssignStage::Duties; }
        char const* GetId() const override { return "focus"; }
        void Offer(WorldModel const& world, TeamPlan const& plan, std::vector<DutyNeed>& out) const override;
        void Apply(WorldModel const& world, std::vector<DutyResult> const& results, TeamPlan& plan) const override;
        void Clear(TeamPlan& plan) const override;

        // Kill before its cast ends (intercept, since 2026-11-26): the need is worth the cast's
        // InterruptBenefit x this, so a kick on the same cast goes first. Untested guess (the
        // kill time is an estimate, a kick is not).
        static constexpr float CAST_KILL_SHARE = 0.8f;
        // Seconds `m` alone needs to kill `e`: SwitchCost::SWITCH_SEC + the walk of `walkYd`
        // (into range, <= 0: none) at CastValues::RUN_YARDS_PER_SEC + health / soloDps.
        // Infinity without a damage estimate (soloDps 0: pets, healer bots).
        static float CastKillSec(PartyMemberFacts const& m, EnemyFacts const& e, float walkYd);

        // Kill priority of `enemy` (TargetAssigner: focus and every bot's kill order).
        static FocusScore Evaluate(WorldModel const& world, EnemyFacts const& enemy);
        // Can be the party focus: acting, not controlled, not a fresh enemy the tank has not settled.
        // Enemies only fighting an ally (onAllyOnly) are excluded unless `allowAllyOnly`.
        static bool IsEligible(WorldModel const& world, EnemyFacts const& enemy, bool allowAllyOnly = false);
    };
}

#endif
