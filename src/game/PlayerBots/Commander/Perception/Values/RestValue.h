/*
 * PartyBot Commander layer 1 (eyes): what eating and drinking to full now is worth to a party
 * member who is not in combat (user, 2026-11-07: a caster sitting with a drink when the pull
 * starts keeps drinking while the tank's pressure is low, then heals or fights; the Commander
 * owns all resting since, Behaviors/Support/RestBehavior.h). Pure, on WorldModel facts.
 *
 * Game rules behind it: a member nobody has on a threat list is not in combat and may eat and
 * drink; a hit stands it up and puts it in combat, and in combat nobody eats or drinks. So mana
 * not drunk before its first action of the fight is not drunk until the fight ends.
 *
 * Three cases:
 *  - no fight and none planned (after a fight, travelling): resting costs nothing and nothing
 *    else is to be done; Worth::free, the behavior proposes it at Routine tier, unvalued.
 *  - a fight planned (a pull), none on yet: valued with the pull's FightLoad estimate.
 *  - the party fights: valued with the live rates; no eating (heals are the answer then).
 * Valued:
 *   seconds  the longer of: (maxMana - mana) / (drinkManaPerSec + manaRegen; manaRegen alone
 *            while drinking), (maxHealth - health) / foodHealthPerSec
 *   benefit  ManaWorth::Points of maxMana - mana (live fight, or `planned`; its scarcity makes
 *            the drink worth little while the mana is enough for the fight), plus the missing
 *            health in points when eating
 *   cost     healers 0: their heal orders compete with the drink every tick (an emergency heal
 *            is Urgent and comes first). Others: their part of the fight while sitting,
 *            Value::ContributionPerSecAt(incoming) x seconds.
 * Members without the rates (players, no pool for drinking): nothing to rest.
 * Drinking starts only below DrinkBelowShare, eating only below EatBelowShare (what the next
 * fight takes, below); the one on runs to full.
 */

#ifndef MANGOS_COMMANDER_REST_VALUE_H
#define MANGOS_COMMANDER_REST_VALUE_H

#include "Commander/Perception/Values/ManaWorth.h"
#include "Commander/Perception/Values/FightSpend.h"

namespace Commander
{
    struct WorldModel;
    struct PartyMemberFacts;

    namespace RestValue
    {
        // Mana and health at or above this share count as full (resting ends at 100%).
        static constexpr float FULL_SHARE = 0.99f;
        // The highest share a new food or drink starts below (user 2026-11-21: each sitting
        // uses one up, a sip for the last few percent wastes it); the one on goes to full.
        static constexpr float START_SHARE = 0.95f;

        // A new drink or food only when what is left will not cover the next fight (user
        // 2026-11-24 for drinks: casters drank after every open-world creature; 2026-12-02 the
        // same for food, and standing regeneration counted).
        //  need   what the next fight takes: FIGHTS_MARGIN x the average of the last fights in
        //         this kind of place (Values/FightSpend.h: mana spent; damage taken with no
        //         heals, so the one hits land on eats to live through the next fight unhealed
        //         and the others eat little), once MIN_FIGHTS were recorded there; before that
        //         the place's default (open world / dungeons and raids: mana 50% / 90%, health
        //         70% / 90%). Kept between the floor and START_SHARE.
        //  start  need minus what standing regeneration brings until the next fight
        //         (StandingSecBeforeFight), never below the floor: below the floor it always
        //         rests (MANA_FLOOR_SHARE user 2026-12-02: one escape's mana left for a creature
        //         walking by; HEALTH_FLOOR_SHARE: the damage dealers' line, a stray hit).
        static constexpr float OPEN_WORLD_DRINK_SHARE = 0.50f;
        static constexpr float DUNGEON_DRINK_SHARE = 0.90f;
        static constexpr float OPEN_WORLD_EAT_SHARE = 0.70f;
        static constexpr float DUNGEON_EAT_SHARE = 0.90f;
        static constexpr float FIGHTS_MARGIN = 1.5f;
        static constexpr uint32_t MIN_FIGHTS = 3;
        static constexpr float MANA_FLOOR_SHARE = 0.20f;
        static constexpr float HEALTH_FLOOR_SHARE = 0.70f;
        float ManaNeedShare(FightSpend::Averages const& fights, bool dungeon);
        float HealthNeedShare(FightSpend::Averages const& fights, bool dungeon);

        // Seconds `member` still stands before the next fight: the average gap between its
        // last fights here minus the time since the last one ended. Only with a real player
        // leading (he starts the next fight when he wants, nobody waits for the bot's rest);
        // a team of bots decides that itself and waits for its members (HuntAssigner, the
        // pull's WaitReady): 0. 0 too while the gap is unknown.
        float StandingSecBeforeFight(WorldModel const& world, PartyMemberFacts const& member);
        float DrinkStartShare(WorldModel const& world, PartyMemberFacts const& member);
        float EatStartShare(WorldModel const& world, PartyMemberFacts const& member);

        // What a pull waiting for the party wants from a member (PullPlanner::ReadyShares;
        // 0 = nothing): it drinks and eats up to that too, the pull would wait for mana and
        // health it did not rest for otherwise.
        struct Ready
        {
            float mana = 0.0f;
            float health = 0.0f;
        };

        // The share below which `member` drinks / eats now: to full while the drink / food is
        // on, else the higher of its start share and the pull's.
        float DrinkBelowShare(WorldModel const& world, PartyMemberFacts const& member, float pullReadyShare);
        float EatBelowShare(WorldModel const& world, PartyMemberFacts const& member, float pullReadyShare);

        struct Worth
        {
            bool eat = false;       // health below full, eating allowed now
            bool drink = false;     // mana below full
            bool free = false;      // no fight on or planned: rest, nothing else to do
            float sec = 0.0f;
            float mana = 0.0f;
            float health = 0.0f;
            float benefit = 0.0f;
            float cost = 0.0f;
            bool Any() const { return eat || drink; }
            bool Pays() const { return Any() && (free || benefit > cost); }
        };

        // `planned`: the pull's estimate (sec 0 = none), used while no damage comes in yet.
        // `ready`: DrinkBelowShare's and EatBelowShare's. `eatHeld`: no new food (a healer
        // tops it up instead, TeamPlan::restTopUps).
        Worth Of(WorldModel const& world, PartyMemberFacts const& member, ManaWorth::Fight const& planned,
                 Ready const& ready, bool eatHeld = false);

        // Seconds eating and drinking from `health` and `mana` to full take: the longer of the
        // two (both run at once). Eating assumed allowed.
        float SecondsToFull(PartyMemberFacts const& member, float health, float mana);

        // Seconds until `member` has `mana` / `health` (absolute), sitting with its drink / food
        // from now (the one on, or a new one; spirit regeneration counted for mana; without a
        // drink spirit regeneration alone). 0 already there, < 0 never (nothing restores it).
        float SecondsToMana(PartyMemberFacts const& member, float mana);
        float SecondsToHealth(PartyMemberFacts const& member, float health);

        // Seconds of resting one health-to-mana cast (warlock Life Tap, tapManaPerCast) saves
        // before sitting down (user 2026-11-16: mana empty, health full -> tap until the two
        // take about as long, then eat and drink). 0 when it saves nothing: a fight on (no
        // eating, the health is not won back), no tap, its mana does not fit, the health does
        // not pay it, already eating or drinking (user 2026-11-26: it sat down in each tap's
        // global cooldown and stood up for the next tap, a drink thrown away each time).
        float TapSavesSec(WorldModel const& world, PartyMemberFacts const& member);

        // The reverse (user 2026-11-27, every class with a self-heal): seconds of resting one
        // heal of `heal` on itself for `mana` saves before sitting down (mana full, health low
        // -> heal until the two take about as long, then eat and drink together). The heal
        // counts up to the missing health. Same conditions as TapSavesSec; the caller weighs it
        // against the cast's busy time (max(cast, global cooldown)).
        float SelfHealSavesSec(WorldModel const& world, PartyMemberFacts const& member, float heal, float mana);
    }
}

#endif
