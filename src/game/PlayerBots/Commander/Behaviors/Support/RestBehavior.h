/*
 * PartyBot Commander layer 3: eating and drinking ("rest"). Replaces the original PartyBot
 * eat and drink (TeamBotAI::DrinkAndEat, deleted 2026-11-07).
 * (user, 2026-11-07: pulls start once healers have the mana the fight needs; a caster still
 * sitting with a drink keeps drinking while the tank's pressure is low, to full, then heals or
 * fights; healers first take their places for the planned fight, then drink there.)
 *
 * PartyBotAI::UpdateAI runs the Commander hook out of combat whenever health or mana is missing
 * (TeamBotAI::NeedsRest) or the bot rests, and no longer stands a resting bot up itself (except
 * for a resurrection). A bot that is not in combat, has no victim and is not casting proposes
 * Rest (TeamBotAI::StartResting: eat what health is missing, drink what mana is), valued by
 * Perception/Values/RestValue.h:
 *  - no fight on or planned (after a fight, travelling): Routine tier, unvalued: anything else
 *    a module wants comes first, otherwise rest;
 *  - a pull planned or the party fighting: tier Assigned, benefit / cost of RestValue.
 * What it competes with each tick:
 *  - a healer's heal order (HealPlanBehavior): a routine heal of a lower score stands down,
 *    an emergency (Urgent) always comes first and the heal step stands the healer up;
 *  - walking to its place (stance modules): not while a walk is under way. While a fight is on
 *    or planned, a healer rests only in heal range (HealerStanceBehavior::HEAL_RANGE, in sight)
 *    of the main tank, or before the fight of the planned fight spot (PullPlan::
 *    PlannedFightSpot); a ranged damage dealer before the fight only in cast range
 *    (RangedStanceBehavior::CAST_RANGE, in sight) of the planned fight spot. Elsewhere it walks
 *    there first. When its stance module reports no way to a place for the planned fight
 *    (PartyMemberFacts::placeUnreachableMs, PLACE_UNREACHABLE_MS; magmus 2026-11-30: priest and
 *    mage at 50% mana stood 80 s on the far side of the idle boss) it rests where it stands;
 *  - a damage dealer's target: TargetAssigner holds out a damage dealer whose rest pays (same
 *    RestValue), so it gets no target while resting.
 * The pull does not hold a resting bot (PullBehavior): it is waiting already.
 * The leader walking away (no fight on or planned): no rest until the bot has caught up
 * (TeamBotAI::HoldsOffRest, Behaviors/Movement/RestCatchUp.h; the bot stands up there).
 * A new food only below RestValue::EatBelowShare, a new drink only below RestValue::
 * DrinkBelowShare (what the next fight takes less the standing regeneration until then, or
 * what a waiting pull wants); the one on runs to full.
 * Health to mana first (ClassKit::HealthToMana, warlock Life Tap; user 2026-11-16): while one
 * tap shortens the rest by more than a global cooldown (RestValue::TapSavesSec: eating and
 * drinking run at once, the rest lasts the longer of the two), it proposes the tap in the
 * rest's place (same tier and value), waiting out each tap's global cooldown standing (Hold);
 * then it sits down. Only with no fight on (no eating then), and never once a food or a drink
 * is on (the tap would stand it up and waste the item).
 * Mana to health first, the tap's reverse (user 2026-11-27, every class with a self-heal):
 * of its self-heals (TeamBotAI::RestSelfHeals) the one whose saved rest time
 * (RestValue::SelfHealSavesSec, on its live health and mana) beats its busy time by the most,
 * cast in the rest's place, each global cooldown waited out standing; then it sits down and
 * eats and drinks together. Same conditions as the tap.
 * In bear or cat form (user 2026-11-27): only eating counts (no drink there; mana alone is no
 * reason to leave the form). The rest is proposed only when it may leave the form
 * (TeamBotAI::MayLeaveFormOutOfCombat: its mana pays the form back or a drink waits, nothing
 * would catch it out of form); StartResting leaves it, and the rotation keeps caster form until
 * the rest is over (TeamBotAI::HoldsFormForRest).
 * Out-of-combat work first, then one rest (user 2026-11-28): a bot not seated yet does not sit
 * down while its out-of-combat AI (resurrection, dispel, buffs, top-up heal) cast something
 * within WORK_SETTLE_MS (or while that cast's global cooldown runs, WORK_GCD_MAX_MS), or,
 * within RES_ANSWER_WAIT_MS, while a resurrection waits for its answer. It stands (Hold) and
 * spends its mana on that work; with no mana left the casts stop and it sits after
 * WORK_SETTLE_MS. Not with the party fighting.
 * Not while the retreat runs, while casting, or in combat (a hit stands the bot up and puts it
 * in combat; the game does not allow eating or drinking then).
 */

#ifndef MANGOS_COMMANDER_REST_BEHAVIOR_H
#define MANGOS_COMMANDER_REST_BEHAVIOR_H

#include "Commander/Behaviors/IBehavior.h"

namespace Commander
{
    class RestBehavior : public IBehavior
    {
    public:
        static constexpr float LOS_EYE_HEIGHT = 2.0f;
        // Its out-of-combat work settled: no cast for this long (longer than RestTopUp::
        // STABLE_MS, the wait of a heal gap after a buff changed max health). Under a second
        // (user 2026-11-30: standing 4 s before every drink was too slow); a row of buffs is
        // covered by the global cooldown wait below, not by a longer settle time.
        static constexpr uint32 WORK_SETTLE_MS = 1000;
        // While the global cooldown of its last cast still runs, the next buff may follow: it
        // keeps standing, up to this long after that cast.
        static constexpr uint32 WORK_GCD_MAX_MS = 2000;
        // A resurrection waiting for its answer holds the rest at most this long after the
        // last cast (a human may leave the request open).
        static constexpr uint32 RES_ANSWER_WAIT_MS = 15000;
        // The stance module found no way to its place for this long: it rests where it stands.
        static constexpr uint32 PLACE_UNREACHABLE_MS = 1000;

        char const* GetId() const override { return "rest"; }
        bool AppliesTo(TeamBotAI const* bot) const override;
        void Propose(TeamBotAI const* bot, WorldModel const& world,
                     TeamPlan const& plan, std::vector<Proposal>& out) const override;
    };
}

#endif
