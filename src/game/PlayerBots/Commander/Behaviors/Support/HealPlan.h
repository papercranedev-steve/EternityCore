/*
 * PartyBot Commander: heal rhythm of one healer, pure arithmetic (no game objects).
 * Used by Behaviors/Support/HealPlanBehavior. Design: .kiro/docs/2026-11-01-heal-plan.md.
 *
 * Per target:
 *   reserve   health kept for a spike: max(MIN_RESERVE_PCT, biggest recent spike x BURST_SAFETY),
 *             at most MAX_RESERVE_PCT of max health
 *   emergency being hit and (health <= reserve, or time to die < EMERGENCY_TTD_SEC, or the
 *             worst case time to die before the fastest heal started now lands: its cast +
 *             LANDING_MARGIN_SEC + one bot tick; 2026-11-17, the hits one by one; or, with a
 *             lockout of the healer ahead that a heal started now still lands before, before
 *             the first heal after the lockout lands: Healer::NextChanceSec, boss doc G7):
 *             of the heals that land in time, the cheapest (CastCost) that brings the target
 *             back above its reserve and keeps it there until the next heal, cast right after
 *             it, can land (user 2026-11-29, rivendare-20261129-191909: "the biggest that
 *             lands in time" spent two thirds of the priest's mana on Greater Heal rank 5);
 *             none does: the biggest that lands in time. One that does not pull aggro if any
 *             lands in time
 *   urgent    (Assessment::cantWait, user 2026-11-29) being hit and the worst case time to die
 *             before the fastest heal lands when the healer first spends one global cooldown
 *             on something else (NextChanceSec(GCD_SEC + its cast)); also an emergency. Only
 *             this heal order is ProposalTier::Urgent, above the other actions of the tick. An
 *             emergency that can wait one global cooldown (below the reserve, or sinking fast
 *             against a high damage boss while the heals keep up) is first among the heal
 *             targets and picks its heal as an emergency, but is Assigned: a shield, a dispel
 *             or a potion competes with it by value (rivendare-20261129-131621: the tank at
 *             32%, below the reserve, ruled out the priest's own Power Word: Shield all fight).
 *   deficit   missing health at which a lift starts:
 *               min = the heal of the most mana-efficient option (one heal fills it)
 *               max = max health - reserve - incoming x (that heal's cast + one bot tick)
 *               deficit = min + (max - min) x manaWeight
 *             Mana plentiful (weight 0): heal as soon as one efficient heal fits. Mana scarce
 *             (weight 1): let the target sink to the reserve, then lift it in one go and rest
 *             longer (fewer five second rule restarts, more spirit regeneration).
 *             A heal boost ready (Target::boostDeficit, Inner Focus, Divine Favor): at least
 *             the boosted biggest heal x (1 - OVERHEAL_MAX) when that is at most max
 *             (2026-11-14, Divine Favor 2026-11-15). A HoT Swiftmend is about to eat
 *             (Target::waitDeficit): at least its deficit, at most max.
 *   chain     the last heal went to this target and ended just now: keep healing it while the
 *             health missing now is at least the efficient heal x (1 - OVERHEAL_MAX) (the
 *             deficit's min), then rest until the deficit. User 2026-11-30,
 *             angerforge-20261130-160625: with "until the next heal would overheal", the incoming
 *             damage during each cast kept a near-full boss tank chained for 8 s in a lift + rest
 *             fight (rest window 6 s), Greater Heal after Greater Heal at 230-300 missing.
 *             A steady healer: the chain only orders the targets (below).
 *
 * Emergency-only options (Option::emergencyOnly) count only for an emergency: not for the
 * deficit, a lift, a chain or a non-instant boost.
 * Rank of a lift or chain heal: options that do not pull aggro, overheal at most OVERHEAL_MAX
 * when they land, and lift the missing health within LIFT_MAX_SEC against the incoming damage.
 * Those that land without overheal (at most FILL_OVERHEAL) come first: a rank that leaves 400
 * missing beats one that overheals by 100 (user 2026-11-30, angerforge-20261130-160625: Greater
 * Heal rank 1 1075 for an 877 gap beat Heal rank 3 877, their mana rates tied and the bigger
 * heal won the tie). The cycle rate below counts the heal, not its effective part, so it did not
 * see the overheal. Within the group the lowest net mana per second over one lift + rest cycle:
 *   cycle deficit Dc = max(deficit, missing), net = heal per second - incoming
 *   cast time tc = Dc / net, rest time tr = Dc / incoming
 *   mana spent = mana per second while casting x tc
 *   regained   = regen inside the rule x (tc + min(5, tr)) + regen outside x max(0, tr - 5)
 *   rate       = (spent - regained) / (tc + tr)
 * Nothing hits the target: the least mana per health healed. None qualifies: the fastest heal
 * that does not overheal; none of those either: no heal (topped up, or every heal pulls aggro).
 * A heal that also heals others (Option::otherHeal, Chain Heal; 2026-11-15): the overheal is
 * judged on all of it, and only effective / (effective + otherEffective) of its mana spent counts
 * for this target: the same mana also bought the rest elsewhere. The lift itself (LIFT_MAX_SEC) is the target's own.
 * Mana per health uses CastCost: the mana plus the spirit regeneration the cast takes away
 * (user 2026-11-28; fewer, bigger casts win a near tie).
 * A pure HoT on a settled gap (Option::hotSec, priest Renew, user 2026-11-28; party heal doc
 * .kiro/docs/2026-11-28-party-heal-renew.md) competes in a lift like the direct heals: its
 * ticks against the gap plus HOT_INTAKE_SHARE of the damage over its duration, its heal per
 * second over that duration, no LIFT_MAX_SEC. Never for an emergency or a boost.
 *
 * Banked heal (user 2026-11-30: "the tank sank to 50%, no heal yet, the priest sat on full mana;
 * one heal first, then wait for the mana to come back"). Not steady, being hit, resting before its
 * lift (not a boost or HoT wait): the lift is still bankWindowSec away (the gap to the deficit /
 * the damage, at most the time to the reserve), and the target's heal buys that much more
 * (its effective health / the damage). While resting the mana regenerates only up to the pool: at
 * the cap it is thrown away. A heal is banked when the mana it spends is back by the end of that
 * time plus BANK_SLACK_SEC, compared with idling (BankFits: min(pool, mana + regeneration out of
 * the five second rule) against the pool after the cast + regeneration after its own rule).
 * Not by the mana level: with the pool below the cap the idle regeneration is not wasted and the
 * check fails; with a long fight ahead nothing changes either (the mana is back by then or the
 * heal is not cast). Need::Lift with Assessment::banked; Pick takes only the banked options, by
 * mana per health healed (no LIFT_MAX_SEC: it starts the gap, the lift finishes it), and a banked
 * heal starts no chain (BotAction::banked): the next one is checked again with the mana it left.
 *
 * Steady healer (Healer::steady, ClassKit::HealsSteadily: paladin, user 2026-11-16; resting
 * regains it little, so the lift + rest cycle only left it idle and favoured one big Holy Light
 * over Flash of Light, strat-20261116-005955):
 *   deficit   the most efficient heal x (1 - OVERHEAL_MAX), compared with the health missing
 *             when that heal lands (missing + incoming x its cast): it starts before the hits,
 *             also on a full target being hit. Mana weight does not delay it. A ready boost
 *             (boostDeficit, Divine Favor; user 2026-11-16: "save up a big one") does, on a
 *             target being hit whose safe deficit holds it: that one sinks until the boosted big
 *             heal fills it, the others get the steady heals. A target nobody hits is not held
 *             (its gap would not grow). A chain waits for the deficit too (the chain only
 *             orders the targets).
 *   rank      the least mana per health healed (no regeneration term) among the ranks that
 *             hold the target: out-heal the damage, or keep it above its reserve for
 *             STEADY_HOLD_SEC while casting them back to back. No "lift it in one go" (user
 *             2026-11-16: two Flash of Light rank 1 instead of one rank 6; a tank at 60% needs
 *             no Holy Light, strat-20261116-215832). Rank 1 while the target is high; as it
 *             sinks toward the reserve the cheaper ranks stop holding it and a bigger one takes
 *             over (Holy Light only when no Flash of Light rank holds). None holds: the fastest.
 *   cancel    a heal that would land mostly as overheal is cancelled just before it lands
 *             (CastWatch, snipe): no mana is spent on a cancelled cast.
 *   deficit   (Assess, steady) the most efficient direct heal: a HoT (Renew) lands at once and
 *             would never let a cast start before the hits.
 * Steady by facts (user 2026-11-29, rivendare-20261129-191909; RestWindowSec): any healer heals
 * steadily while a lift + rest rhythm would not rest long enough for spirit regeneration. Each
 * member being hit needs a lift every LiftDeficit / its damage per second (the deficit capped at
 * its safe deficit: past it, it is an emergency); the members reach theirs on their own clocks,
 * so the lifts of all of them come at lifts = sum of damage per second / deficit, and casting
 * them takes busy = sum of damage per second / the heal per second of their efficient direct
 * heal of the time. The average rest between two lifts is (1 - busy) / lifts. Below
 * FIVE_SECOND_RULE_SEC the rule rarely ends: resting buys little regeneration, only bigger gaps
 * and bigger heals. The paladin heals steadily always.
 * That fight (damage per second over its first 68 s: tank 171, rogue 122, player 75, priest 53;
 * Greater Heal rank 5 the efficient heal at ~914/s): busy 0.47, lifts 0.20/s, rest 2.6 s, steady;
 * the priest's casts left one gap of 5 s in 68 s. Taking the shortest single cycle instead, as if
 * all lifts came together, gave 7-8 s and lift + rest.
 */

#ifndef MANGOS_COMMANDER_HEAL_PLAN_H
#define MANGOS_COMMANDER_HEAL_PLAN_H

#include "Common.h"
#include <vector>

namespace Commander
{
namespace HealPlan
{
    static constexpr float BURST_SAFETY = 1.25f;
    static constexpr float MIN_RESERVE_PCT = 30.0f;
    static constexpr float MAX_RESERVE_PCT = 70.0f;
    static constexpr float LIFT_MAX_SEC = 8.0f;
    static constexpr float STEADY_HOLD_SEC = 10.0f;
    static constexpr float OVERHEAL_MAX = 0.2f;
    // A lift or chain heal "lands without overheal" (Pick's first pass) up to this share.
    static constexpr float FILL_OVERHEAL = 0.02f;
    static constexpr float EMERGENCY_TTD_SEC = 4.0f;
    static constexpr float LANDING_MARGIN_SEC = 0.5f;
    static constexpr float FIVE_SECOND_RULE_SEC = 5.0f;
    static constexpr float GCD_SEC = 1.5f;
    static constexpr float TIE_FRACTION = 0.05f;
    static constexpr float NO_LIMIT = 1.0e9f;
    // A pure HoT option (Option::hotSec): the part of the damage over its duration its ticks
    // are counted against (as HotPlan::MATCH_SHARE).
    static constexpr float HOT_INTAKE_SHARE = 0.8f;
    // A banked heal's mana must be back this long after the lift would start (header "Banked").
    static constexpr float BANK_SLACK_SEC = 10.0f;

    struct Target
    {
        float health = 0.0f;
        float maxHealth = 0.0f;
        float intake = 0.0f;        // damage per second expected (Value::TakenDps)
        float burst = 0.0f;         // biggest recent spike (PartyMemberFacts::takenBurst)
        bool chained = false;       // the healer's last heal went here and just ended
        // The lift waits until this much is missing (a HoT about to be eaten by Swiftmend,
        // HotPlan::WaitDeficit), but never past the safe deficit (max health - reserve -
        // incoming during the heal). 0 = no wait.
        float waitDeficit = 0.0f;
        // A heal boost that makes the next heal bigger or free is ready (Inner Focus, Divine
        // Favor; users 2026-11-14 / 2026-11-15): the lift waits until this much is missing, so
        // one boosted big heal (crit counted) fills it. Only when it is within the safe deficit:
        // a target too small for it is lifted as without the boost (until 2026-11-15 the wait
        // was capped at the safe deficit, where PickBoosted then still found the gap too small).
        float boostDeficit = 0.0f;
        // From the hits coming one by one (Perception/Forecast/IncomingTimeline.h, its HoT
        // ticks counted), filled by the caller; < 0 = not known: health / intake.
        //   timeToDie       expected hits
        //   worstTimeToDie  every hit high, the biggest one a crit
        //   timeToReserve   expected hits down to ReserveHealth
        float timeToDie = -1.0f;
        float worstTimeToDie = -1.0f;
        float timeToReserve = -1.0f;
    };

    struct Healer
    {
        float regen = 0.0f;         // mana per second outside the five second rule
        float regenCasting = 0.0f;  // inside it
        float tickSec = 1.0f;       // bot update interval
        float manaWeight = 0.0f;    // ManaWeight: 0 plentiful .. 1 scarce
        // Heals steadily, no lift + rest rhythm (ClassKit::HealsSteadily, paladin; see header).
        bool steady = false;
        // The healer will be controlled from lockoutStartSec to lockoutEndSec (IncomingTimeline
        // Lockout: Ground Tremor, an area fear), < 0 = none: no heal of its lands in between.
        float lockoutStartSec = -1.0f;
        float lockoutEndSec = -1.0f;
        // Seconds left in the five second rule (PartyMemberFacts::fiveSecondRuleMs, 0 = spirit
        // regeneration runs): what a cast now takes from the rest (CastCost).
        float fiveSecondLeftSec = 0.0f;
        // The mana pool now and at most (maxMana 0 = unknown: nothing is banked).
        float mana = 0.0f;
        float maxMana = 0.0f;

        // When a heal of `castSec` started now, or the first one after the lockout, can land
        // last: the next chance to save a target (Assess's outrun, the death penalty).
        float NextChanceSec(float castSec) const;
    };

    struct Option
    {
        float heal = 0.0f;          // expected healing (direct + the counted part of a HoT)
        float mana = 0.0f;
        float castSec = 0.0f;
        bool pulls = false;         // the heal would turn an enemy on the healer
        bool emergencyOnly = false; // only for an emergency (ClassKit::CombatHealUse: Regrowth)
        // Healing on other members (Chain Heal's jumps, Perception/Forecast/ChainHealForecast.h):
        // expected and, of it, what they miss when it lands. Counted in a lift's overheal and
        // mana rate, not in an emergency (only the dying target counts there).
        float otherHeal = 0.0f;
        float otherEffective = 0.0f;
        // > 0: a pure HoT whose ticks land over this many seconds (HealUse::SettledOnly, priest
        // Renew; party heal doc). `heal` is all its ticks. Not for an emergency or a boost; it
        // lands on the health missing plus HOT_INTAKE_SHARE of the damage over hotSec; a lift
        // with it needs its heal per second above the damage, not LIFT_MAX_SEC.
        float hotSec = 0.0f;
        // Costs more mana than the healer has: castable only with a free boost (Inner Focus;
        // user 2026-11-29: Inner Focus took Greater Heal rank 1 at 501 mana, rank 5 costs 603).
        // Only PickBoosted with Boost::free takes it.
        bool freeOnly = false;
        // Damage expected on the target before this heal lands (direct heals: the hits one by
        // one, IncomingTimeline::Timeline::ExpectedLossBy(castSec), swing timers included);
        // < 0 = not known: Target::intake x castSec (Coming). With the average rate a Greater
        // Heal started just after a boss swing counted 1.8 swings in its cast where 1 came, and
        // overhealed by half (angerforge-20261130-160625).
        float coming = -1.0f;
        // Filled by Pick.
        float effective = 0.0f;     // heal capped at the health missing when it lands
    };

    enum class Need : uint8
    {
        None,       // full health, or no usable heal
        Rest,       // hurt, but less than the deficit
        Lift,
        Chain,
        Emergency,
    };

    struct Assessment
    {
        Need need = Need::None;
        float reserve = 0.0f;
        float deficit = 0.0f;
        float timeToDie = NO_LIMIT;
        float worstTimeToDie = NO_LIMIT;
        float timeToReserve = NO_LIMIT;  // seconds until health reaches the reserve
        bool boostHeld = false;          // the deficit is Target::boostDeficit (a ready boost waits)
        // Header "urgent": the heal cannot wait one global cooldown (an Emergency then too).
        bool cantWait = false;
        // Header "Banked": a Lift that is not due yet; its seconds until the due lift.
        bool banked = false;
        float bankWindowSec = 0.0f;
    };

    // tension: ManaBudget tension of the fight (0 if unknown). Low mana counts on its own:
    // a short fight at 40% mana still means drinking longer afterwards.
    float ManaWeight(float tension, float manaPct);

    float ReserveHealth(Target const& t);

    // What a cast of `o` started now costs in mana: its mana plus the spirit regeneration it
    // takes away (user 2026-11-28, party heal doc): the five second rule then runs from its
    // landing, so (regen - regenCasting) x (5 - the part of the rule still left at landing).
    // A steady healer: its mana only (it does not rest, the rule never ends either way; user
    // 2026-11-29: with the term, two heals of the same cast time differed by a fixed regen
    // charge and Greater Heal rank 5 beat the cheaper ranks).
    // The lift + rest cycle (CycleManaRate) counts the rest on its own and does not use it.
    float CastCost(Healer const& h, Option const& o);
    // `o`'s heal capped at the health missing when it lands (a pure HoT: when its ticks land,
    // Option::hotSec). Pick fills Option::effective with it.
    float EffectiveAtLanding(Target const& t, Option const& o);
    // Damage on `t` before the direct heal `o` lands (Option::coming, else intake x cast).
    float Coming(Target const& t, Option const& o);

    // Header "Banked": `o` now costs no mana that would not have been regenerated anyway
    // (a.bankWindowSec filled). Option::pulls as filled by the caller.
    bool BankFits(Target const& t, Healer const& h, Assessment const& a, Option const& o);

    Assessment Assess(Target const& t, Healer const& h, std::vector<Option> const& options);

    // The missing health at which a lift + rest healer starts a lift on `t` (header "deficit",
    // not steady), and the heal per second of the efficient direct heal it would cast; false =
    // no direct heal to lift with.
    bool LiftDeficit(Target const& t, Healer const& h, std::vector<Option> const& options,
                     float& deficit, float& efficientHps);

    // One member being hit, for RestWindowSec.
    struct RestDemand
    {
        float intake = 0.0f;        // damage per second
        float deficit = 0.0f;       // LiftDeficit
        float efficientHps = 0.0f;  // LiftDeficit
    };
    // Header "Steady by facts": the rest a lift + rest rhythm would get between lifts, seconds
    // (NO_LIMIT = nobody is hit, 0 = the healing does not keep up).
    float RestWindowSec(std::vector<RestDemand> const& demands);

    // Index of the heal to cast, -1 = none. Fills Option::effective.
    int Pick(Target const& t, Healer const& h, Assessment const& a, std::vector<Option>& options);

    // A heal boost that is ready (ClassKit::HealBoostSpell, cooldown doc
    // .kiro/docs/2026-11-14-cooldowns.md 7.1). Heal crits are x CRIT_MULT.
    struct Boost
    {
        bool free = false;          // no mana (Inner Focus)
        float critChance = 0.0f;    // added crit chance (Inner Focus 0.25, Divine Favor 1)
        bool instant = false;       // the heal lands at once (Nature's Swiftness)
        // The healer's mana does not last the fight (ManaBudget tension > 1; user 2026-11-29):
        // a free boost goes on the most expensive heal that fits now instead of waiting for the
        // biggest one's gap (rivendare-20261129-191909: held 58 s, then it saved 314 mana).
        bool spendNow = false;
    };
    static constexpr float CRIT_MULT = 1.5f;

    // The heal to cast with the boost, -1 = keep the boost for later. After Pick (`picked`, its
    // choice; options' `effective` and `pulls` filled). Only heals that do not pull aggro.
    //   instant  only in an emergency the picked heal does not reach in time (it lands at
    //            timeToDie - LANDING_MARGIN_SEC or later, or none was picked): the biggest heal
    //            with a cast time, landing now.
    //   other    the biggest heal; only when the health missing when it lands is at least its
    //            boosted amount (heal x (1 + min(1, critChance) x (CRIT_MULT - 1))) x
    //            (1 - OVERHEAL_MAX): the boost waits for a deficit that one big heal fills
    //            (user 2026-11-14: Inner Focus waits for a big gap, then one big heal). In an
    //            emergency also only when it lands in time; otherwise only for a lift or chain.
    //            A free boost with spendNow: the heal of the most mana whose boosted amount fits
    //            that way now. Free-only options (Option::freeOnly) only with a free boost.
    int PickBoosted(Target const& t, Assessment const& a, std::vector<Option> const& options, int picked,
                    Boost const& b);
    // Expected heal of `o` with the boost's crit chance.
    float BoostedHeal(Option const& o, Boost const& b);
}
}

#endif
