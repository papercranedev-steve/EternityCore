/*
 * PartyBot Commander layer 2 (brain): out of combat, which healer bot tops which member up
 * instead of the member eating ("rest" assigner, user 2026-12-02; TeamPlan::restTopUps). A
 * heal costs no food, and the healer's mana comes back with her own regeneration or the drink
 * she takes anyway: with a healer bot in the team most food is saved.
 *
 * Out of combat only (no party enemy, nothing targeted, no member in combat); a fight clears
 * the plan. Members (players and bots, not pets; not eating, not in combat), by health:
 *   at or above max(TOUCH_BELOW_SHARE, its eat line)   nothing (regeneration)
 *   below that, above its eat line                     a touch: one cast
 *   below its eat line (RestValue::EatBelowShare)      up to TopUpPlan::MAX_CASTS casts that
 *                                                      lift it over the line, else it eats
 *   players (no eat line): up to MAX_CASTS casts below TOUCH_BELOW_SHARE
 * and none when its own regeneration fills it within WAIT_SEC (HealthRegen; RestTopUp's).
 * The missing health is net of the HoTs on it (HotCover).
 *
 * Healers: healer bots (HealsTeam, healRates) able to act, out of combat, not eating or
 * drinking (getting up would throw the food or drink away), not themselves the member (their
 * own health: RestBehavior's self-heals). The casts from TopUpPlan on their rates, within
 * RANGE_YD. Their mana budget, so a top-up never costs the healer one more sitting:
 *   above her drink line (RestValue::DrinkBelowShare, a waiting pull's share included): what
 *   is over the line; below it (she drinks anyway): what one drink still fills
 *   (PartyMemberFacts::drinkMana), none without a drink.
 * Food-replacing top-ups first (least mana first: the most food saved for the mana), then the
 * players', then the touches; each from the healer it costs least, within her budget.
 *
 * A duty lasts until the member is at or above the touch line, or no sign of it came for
 * TIMEOUT_MS (the healer casting, the member's health rising; each cast must come within it),
 * then the member is settled until the next fight: a member below its eat line eats
 * (default: the other roles fail, the bot covers it). Just after the fight new rests wait
 * RestTopUpPlan::HOLD_MS for the plan.
 * RestTopUp casts the duties with the healer's real options (TopUpPlan again, instant ones
 * while walking); RestBehavior holds the member's food while it has a duty.
 */

#ifndef MANGOS_COMMANDER_REST_ASSIGNER_H
#define MANGOS_COMMANDER_REST_ASSIGNER_H

#include "Commander/Coordination/IAssigner.h"

namespace Commander
{
    class RestAssigner : public IAssigner
    {
    public:
        static constexpr float TOUCH_BELOW_SHARE = 0.95f;
        static constexpr float WAIT_SEC = 8.0f;
        static constexpr float RANGE_YD = 30.0f;
        static constexpr uint32 TIMEOUT_MS = 6000;

        char const* GetId() const override { return "rest top-up"; }
        AssignStage GetStage() const override { return AssignStage::Tasks; }
        void Assign(WorldModel const& world, TeamPlan& plan) const override;
        void Clear(TeamPlan& plan) const override;
    };
}

#endif
