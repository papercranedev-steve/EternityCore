/*
 * PartyBot Commander layer 1 (eyes): which heals a healer tops a member up with out of combat
 * instead of the member eating (user 2026-12-02: a healer in the team saves food; rather a
 * little less health than an overheal; the heals with the most healing per mana; a few casts,
 * not seven low ranks in a row). Pure.
 *
 * Of the options (one per castable spell rank, a HoT counted whole):
 *   fits      its heal is at most the missing health (no overheal, expected heal, no crit)
 *   instant   only instant ones when asked (the healer is walking: a cast would stop it)
 *   efficient healing per mana at least MIN_PER_MANA_SHARE of the best option that fits
 * the combination of up to `maxCasts` of them (a direct heal may repeat, a HoT counts once:
 * a second one refreshes the first) whose heals add up closest to the missing health without
 * going over; on a tie the one costing less mana. The biggest cast first.
 *
 * The brain plans with the healers' own rates (PartyMemberFacts::healRates, Coordination/
 * Duties/RestAssigner.h); the healer casts with its real options on the member
 * (Behaviors/Support/RestTopUp.h). The same choice both times.
 */

#ifndef MANGOS_COMMANDER_TOP_UP_PLAN_H
#define MANGOS_COMMANDER_TOP_UP_PLAN_H

#include <cstdint>
#include <vector>

namespace Commander
{
namespace TopUpPlan
{
    static constexpr float MIN_PER_MANA_SHARE = 0.8f;
    static constexpr uint32_t MAX_CASTS = 3;

    struct Cast
    {
        float heal = 0.0f;
        float mana = 0.0f;
        bool instant = false;
        bool periodic = false;      // a HoT: once in a combination
    };

    struct Request
    {
        float missing = 0.0f;
        uint32_t maxCasts = 1;
        bool instantOnly = false;
    };

    struct Result
    {
        std::vector<size_t> casts;  // indexes into the options, the biggest first
        float heal = 0.0f;
        float mana = 0.0f;
        bool Any() const { return !casts.empty(); }
    };

    Result Choose(std::vector<Cast> const& options, Request const& request);
}
}

#endif
