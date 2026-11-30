/*
 * PartyBot Commander layer 2 (brain), situation: the fight is lost, keep the way back (user
 * 2026-11-15, "protect the embers": when nobody can run for the door, keep someone who rises
 * and resurrects the others once the enemies have gone home).
 *
 * Called (TeamPlan::wipe.active, kept until the fight is over or it is not lost any more) when,
 * while the party fights:
 *   - the contingency has no bearable option (TeamPlan::crisis: the tank or the healers gone,
 *     its best option not FightLoad::Bearable, or none) for LOSE_CONFIRM_MS; or
 *   - a stand-in already took over (TeamPlan::emergencyRoles) and the fight as it is now
 *     ends with the tank dead (FightLoad::FromWorld, tankDies) for LOSE_CONFIRM_MS; or
 *   - the player ran and the retreat could not start (RetreatPlan::declineNoted).
 * Then, every refresh:
 *   revivers  members (players too) that rise by themselves and resurrect others
 *             (PartyMemberFacts::selfRes and resurrects): nothing to do but die where they
 *             stand; CorpseRun keeps the body and rises once it is safe, then the bots
 *             resurrect the others out of combat (TeamBotAI).
 *   stone     no reviver: a warlock bot with a Soulstone ready (soulstoneItem) puts it on a
 *             member who resurrects (bots that heal the team first, then bots, then players:
 *             Duties/SoulstoneAssigner::TargetRank); WipeBehavior.
 *   hiders    bots that are not revivers with a "wipe" threat drop ready (Feign Death, Vanish:
 *             ThreatDropAbility::wipe) drop out of the fight and stay out until it is over
 *             (WipeBehavior holds them; no target, no heal). Not at the call: they fight on
 *             until it is time (user 2026-11-30: the call is often too pessimistic, the rogue
 *             vanishing and the hunter feigning at once lost fights that could be won):
 *               - last standing: every other living member (pets aside) is a hider off every
 *                 threat list or a bot that could drop out too (so the last two drop together);
 *               - about to die: SurvivalValue worstTtd < HIDE_TTD_SEC.
 *             A hider stays one while it is off every threat list, or while its drop is still
 *             ready and it is still time; back on one (the stealth broke) with the drop spent,
 *             it fights on.
 * Not lost any more (2026-11-29, kromcrush-20261129-213515: the call for a run kept the rogue
 * hidden 90 s while the player fought on): for LOSE_CONFIRM_MS none of the reasons above holds
 * (for the player's run: he is alive, on the map, not running and within BACK_IN_FIGHT_YD of
 * the fight): the call ends with a note, the hiders fight on (their drop may be spent). The
 * same decline of a retreat (RetreatPlan::declinedAtMs) does not call it again, a new one does.
 * Aftermath: the fight ends while called and every living member is a hider, with a player in
 * the team: the call stays (WipePlan::aftermath), the hiders stay hidden (Takeover::Stealth,
 * WipeBehavior) until someone else stands again; a new fight ends it. Before, the rogue left
 * his stealth at once next to the summoned Reaver and died alone (kromcrush-20261129-213738).
 * The leader gets one note per change: what is lost, who rises, "don't release".
 * Pure.
 */

#ifndef MANGOS_COMMANDER_WIPE_ASSIGNER_H
#define MANGOS_COMMANDER_WIPE_ASSIGNER_H

#include "Commander/Coordination/IAssigner.h"

namespace Commander
{
    class WipeAssigner : public IAssigner
    {
    public:
        static constexpr uint32 LOSE_CONFIRM_MS = 3000;
        // A call for the player's run ends once he stands this close to the fight again
        // (LeaderRunFacts::fromFightYd), not running, alive.
        static constexpr float BACK_IN_FIGHT_YD = 25.0f;
        // A hider drops out once it would die within this in the worst case (header "hiders").
        // Untested guess: SurvivalValue::DANGER_SEC, the worst case for the refresh delay.
        static constexpr float HIDE_TTD_SEC = 4.0f;

        char const* GetId() const override { return "wipe"; }
        void Assign(WorldModel const& world, TeamPlan& plan) const override;
        void Clear(TeamPlan& plan) const override;
    };
}

#endif
