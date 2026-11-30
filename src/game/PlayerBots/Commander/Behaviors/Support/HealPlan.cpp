#include "Commander/Behaviors/Support/HealPlan.h"
#include <algorithm>
#include <cmath>

namespace Commander
{
namespace HealPlan
{
    namespace
    {
        // Seconds the option's healing takes: a pure HoT its duration, else its cast (one GCD
        // at least).
        float Busy(Option const& o)
        {
            if (o.hotSec > 0.0f)
                return o.hotSec;
            return std::max(GCD_SEC, o.castSec);
        }

        float Missing(Target const& t)
        {
            return std::max(0.0f, t.maxHealth - t.health);
        }

        bool Tie(float a, float b)
        {
            return std::fabs(a - b) <= TIE_FRACTION * std::max(std::max(std::fabs(a), std::fabs(b)), 1.0f);
        }

        // The most mana-efficient option (heal per CastCost: a cheap low rank pays the five
        // second rule like a big one; 2026-11-28), -1 if none heals. `directOnly`: no HoT
        // (the steady deficit, the rest window: a HoT lands at once).
        int MostEfficient(std::vector<Option> const& options, Healer const& h, bool directOnly)
        {
            int best = -1;
            float bestPerMana = 0.0f;
            for (size_t i = 0; i < options.size(); ++i)
            {
                Option const& o = options[i];
                if (o.heal <= 0.0f || o.emergencyOnly || o.freeOnly || (directOnly && o.hotSec > 0.0f))
                    continue;
                float const cost = CastCost(h, o);
                float const perMana = cost > 0.0f ? o.heal / cost : NO_LIMIT;
                if (best < 0)
                {
                    best = int(i);
                    bestPerMana = perMana;
                    continue;
                }
                if (perMana > bestPerMana)
                {
                    best = int(i);
                    bestPerMana = perMana;
                }
            }
            return best;
        }

        // Net mana per second over one lift + rest cycle (header). `share`: the part of the
        // mana spent that is this target's (a chained heal heals others with the same mana).
        float CycleManaRate(Target const& t, Healer const& h, Option const& o, float cycleDeficit, float share)
        {
            float const busy = Busy(o);
            float const net = o.heal / busy - t.intake;
            float const castTime = cycleDeficit / net;
            float const restTime = cycleDeficit / t.intake;
            float const spent = o.mana / busy * castTime * share;
            float const regained = h.regenCasting * (castTime + std::min(FIVE_SECOND_RULE_SEC, restTime)) +
                                   h.regen * std::max(0.0f, restTime - FIVE_SECOND_RULE_SEC);
            return (spent - regained) / (castTime + restTime);
        }

        // The lift + rest deficit (header "deficit") with `e` as the efficient heal: min, max and
        // the mana weight's point between them.
        void LiftBounds(Target const& t, Healer const& h, Option const& e, float reserve,
                        float& minDeficit, float& maxDeficit)
        {
            minDeficit = std::min(e.heal, t.maxHealth);
            float const lead = t.intake * (e.castSec + h.tickSec);
            maxDeficit = std::max(minDeficit, t.maxHealth - reserve - lead);
        }
    }

    float ManaWeight(float tension, float manaPct)
    {
        float const lowMana = 1.0f - std::max(0.0f, std::min(100.0f, manaPct)) / 100.0f;
        return std::max(0.0f, std::min(1.0f, std::max(tension, lowMana)));
    }

    float Coming(Target const& t, Option const& o)
    {
        return o.coming >= 0.0f ? o.coming : t.intake * o.castSec;
    }

    float EffectiveAtLanding(Target const& t, Option const& o)
    {
        float const coming = o.hotSec > 0.0f ? t.intake * o.hotSec * HOT_INTAKE_SHARE : Coming(t, o);
        float const atLanding = std::min(t.maxHealth, Missing(t) + coming);
        return std::max(0.0f, std::min(o.heal, atLanding));
    }

    float CastCost(Healer const& h, Option const& o)
    {
        // A steady healer does not rest: the rule never ends either way (header "Steady by facts").
        if (h.steady)
            return o.mana;
        float const lost = FIVE_SECOND_RULE_SEC - std::max(0.0f, h.fiveSecondLeftSec - o.castSec);
        return o.mana + std::max(0.0f, h.regen - h.regenCasting) * std::max(0.0f, lost);
    }

    float ReserveHealth(Target const& t)
    {
        float const reserve = std::max(t.maxHealth * MIN_RESERVE_PCT / 100.0f, t.burst * BURST_SAFETY);
        return std::min(reserve, t.maxHealth * MAX_RESERVE_PCT / 100.0f);
    }

    float Healer::NextChanceSec(float castSec) const
    {
        float const now = castSec + LANDING_MARGIN_SEC + tickSec;
        if (lockoutStartSec < 0.0f || lockoutEndSec <= lockoutStartSec)
            return now;
        // A heal started now is cut by the lockout: nothing to plan around it.
        if (castSec + LANDING_MARGIN_SEC > lockoutStartSec)
            return now;
        // Another heal after this one still lands before the lockout: not the last chance yet.
        if (std::max(castSec, GCD_SEC) + now <= lockoutStartSec)
            return now;
        return lockoutEndSec + now;
    }

    bool BankFits(Target const& t, Healer const& h, Assessment const& a, Option const& o)
    {
        if (h.maxMana <= 0.0f || t.intake <= 0.0f || o.heal <= 0.0f || o.hotSec > 0.0f || o.emergencyOnly ||
            o.freeOnly || o.pulls || o.mana > h.mana)
            return false;
        float const effective = EffectiveAtLanding(t, o);
        float const total = o.heal + o.otherHeal;
        if (effective <= 0.0f || total - effective - o.otherEffective > OVERHEAL_MAX * total)
            return false;
        // The heal also buys time before the lift is due; then BANK_SLACK_SEC more.
        float const horizon = a.bankWindowSec + effective / t.intake + BANK_SLACK_SEC;
        // Idling: spirit regeneration once the rule ends, up to the pool.
        float const idle = h.regen * std::max(0.0f, horizon - h.fiveSecondLeftSec);
        float const without = std::min(h.maxMana, h.mana + idle);
        // Casting: the rule runs from the landing; regeneration inside it, then outside.
        float const ruleEnd = o.castSec + FIVE_SECOND_RULE_SEC;
        float const after = h.regenCasting * std::min(horizon, ruleEnd) + h.regen * std::max(0.0f, horizon - ruleEnd);
        float const with = std::min(h.maxMana, h.mana - o.mana + after);
        return with >= without - 0.5f;
    }

    Assessment Assess(Target const& t, Healer const& h, std::vector<Option> const& options)
    {
        Assessment a;
        float const missing = Missing(t);
        // A steady healer looks at a full target being hit too (it heals before the hits).
        bool const steadyHit = h.steady && t.intake > 0.0f;
        if ((missing <= 0.0f && !steadyHit) || t.maxHealth <= 0.0f || options.empty())
            return a;

        a.reserve = ReserveHealth(t);
        if (t.timeToDie >= 0.0f)
        {
            a.timeToDie = std::min(NO_LIMIT, t.timeToDie);
            a.worstTimeToDie = std::min(NO_LIMIT, t.worstTimeToDie >= 0.0f ? t.worstTimeToDie : t.timeToDie);
            a.timeToReserve = std::min(NO_LIMIT, t.timeToReserve >= 0.0f ? t.timeToReserve : t.timeToDie);
        }
        else if (t.intake > 0.0f)
        {
            a.timeToDie = t.health / t.intake;
            a.worstTimeToDie = a.timeToDie;
            a.timeToReserve = std::max(0.0f, t.health - a.reserve) / t.intake;
        }
        bool const hit = t.intake > 0.0f || a.timeToDie < NO_LIMIT;
        float fastest = NO_LIMIT;
        for (Option const& o : options)
            if (o.heal > 0.0f && o.hotSec <= 0.0f && !o.freeOnly)     // a HoT saves nobody in time
                fastest = std::min(fastest, o.castSec);
        bool const outrun = fastest < NO_LIMIT && a.worstTimeToDie < h.NextChanceSec(fastest);
        // One global cooldown spent on something else first, and the fastest heal lands too late
        // (header "urgent").
        a.cantWait = hit && fastest < NO_LIMIT && a.worstTimeToDie < h.NextChanceSec(GCD_SEC + fastest);
        if (hit && (t.health <= a.reserve || a.timeToDie < EMERGENCY_TTD_SEC || outrun || a.cantWait))
        {
            a.need = Need::Emergency;
            return a;
        }

        // Only emergency heals (or none that heals): nothing to lift with.
        int const efficient = MostEfficient(options, h, h.steady);
        if (efficient < 0)
            return a;
        Option const& e = options[efficient];
        float minDeficit = 0.0f;
        float maxDeficit = 0.0f;
        LiftBounds(t, h, e, a.reserve, minDeficit, maxDeficit);
        if (h.steady)
        {
            // As soon as the efficient heal lands on a deficit it fills (header).
            a.deficit = minDeficit * (1.0f - OVERHEAL_MAX);
            if (t.waitDeficit > 0.0f)
                a.deficit = std::max(a.deficit, std::min(t.waitDeficit, maxDeficit));
            // A ready boost: a target being hit whose safe deficit holds it is let sink until
            // one boosted big heal fills it (else steady healing never leaves a gap that big).
            if (t.boostDeficit > 0.0f && t.intake > 0.0f && t.boostDeficit <= maxDeficit &&
                t.boostDeficit > a.deficit)
            {
                a.deficit = t.boostDeficit;
                a.boostHeld = true;
            }
            // A chain too waits for the deficit: steady heals keep the target chained, so a
            // chain that skipped it never let the boost's gap come, and pre-cast the longest
            // cast on a full target (strat-20261116-212207: Holy Light rank 2 on the tank).
            float const atLanding = std::min(t.maxHealth, missing + Coming(t, e));
            if (atLanding < a.deficit)
                a.need = Need::Rest;
            else
                a.need = t.chained ? Need::Chain : Need::Lift;
            return a;
        }
        a.deficit = minDeficit + (maxDeficit - minDeficit) * h.manaWeight;
        if (t.waitDeficit > 0.0f)
            a.deficit = std::max(a.deficit, std::min(t.waitDeficit, maxDeficit));
        if (t.boostDeficit > 0.0f && t.boostDeficit <= maxDeficit && t.boostDeficit > a.deficit)
        {
            a.deficit = t.boostDeficit;
            a.boostHeld = true;
        }

        // A chain goes on only while the gap now still takes one efficient heal (header "chain").
        if (t.chained && missing >= minDeficit * (1.0f - OVERHEAL_MAX))
            a.need = Need::Chain;
        else
            a.need = missing >= a.deficit ? Need::Lift : Need::Rest;

        // Resting before a plain lift, being hit: a heal whose mana is regenerated before the
        // lift is due costs nothing (header "Banked").
        if (a.need == Need::Rest && !a.boostHeld && t.waitDeficit <= 0.0f && t.intake > 0.0f)
        {
            a.bankWindowSec = std::max(0.0f, std::min((a.deficit - missing) / t.intake, a.timeToReserve));
            for (Option const& o : options)
            {
                if (BankFits(t, h, a, o))
                {
                    a.banked = true;
                    a.need = Need::Lift;
                    break;
                }
            }
        }
        return a;
    }

    bool LiftDeficit(Target const& t, Healer const& h, std::vector<Option> const& options,
                     float& deficit, float& efficientHps)
    {
        int const efficient = MostEfficient(options, h, true);
        if (efficient < 0 || t.maxHealth <= 0.0f)
            return false;
        Option const& e = options[efficient];
        float minDeficit = 0.0f;
        float maxDeficit = 0.0f;
        float const reserve = ReserveHealth(t);
        LiftBounds(t, h, e, reserve, minDeficit, maxDeficit);
        // Past the safe deficit the target is an emergency: it needs its heal by then anyway.
        float const safe = std::max(0.0f, t.maxHealth - reserve - t.intake * (e.castSec + h.tickSec));
        deficit = std::min(minDeficit + (maxDeficit - minDeficit) * h.manaWeight, safe);
        efficientHps = e.heal / Busy(e);
        return true;
    }

    float RestWindowSec(std::vector<RestDemand> const& demands)
    {
        float lifts = 0.0f;     // lifts per second, all members together
        float busy = 0.0f;      // share of the time spent casting them
        for (RestDemand const& d : demands)
        {
            if (d.intake <= 0.0f)
                continue;
            if (d.efficientHps <= 0.0f || d.deficit <= 0.0f)
                return 0.0f;
            lifts += d.intake / d.deficit;
            busy += d.intake / d.efficientHps;
        }
        if (lifts <= 0.0f)
            return NO_LIMIT;
        return std::max(0.0f, 1.0f - busy) / lifts;
    }

    int Pick(Target const& t, Healer const& h, Assessment const& a, std::vector<Option>& options)
    {
        for (Option& o : options)
            o.effective = EffectiveAtLanding(t, o);

        int best = -1;
        if (a.need == Need::Emergency)
        {
            // Of the heals that land in time, the cheapest that brings the target back above its
            // reserve until the next heal, cast right after it, can land; none does: the biggest
            // (ties: less mana). Heals that do not pull aggro first (the reserve can be well
            // above the threat module's floor). Header "emergency".
            for (int pass = 0; pass < 2 && best < 0; ++pass)
            {
                int enough = -1;
                float enoughCost = 0.0f;
                for (size_t i = 0; i < options.size(); ++i)
                {
                    Option const& o = options[i];
                    if (o.effective <= 0.0f || o.hotSec > 0.0f || o.freeOnly ||
                        o.castSec + LANDING_MARGIN_SEC >= a.timeToDie || (pass == 0 && o.pulls))
                        continue;
                    float const nextLandsSec = o.castSec + std::max(GCD_SEC, o.castSec) + LANDING_MARGIN_SEC + h.tickSec;
                    float const held = t.health + o.effective - t.intake * nextLandsSec;
                    if (held >= a.reserve)
                    {
                        float const cost = CastCost(h, o);
                        if (enough < 0 || cost < enoughCost ||
                            (Tie(cost, enoughCost) && o.effective > options[enough].effective))
                        {
                            enough = int(i);
                            enoughCost = cost;
                        }
                    }
                    if (best < 0 || (!Tie(o.effective, options[best].effective) && o.effective > options[best].effective) ||
                        (Tie(o.effective, options[best].effective) && o.mana < options[best].mana))
                        best = int(i);
                }
                if (enough >= 0)
                    best = enough;
            }
            if (best >= 0)
                return best;
            // None lands in time: the fastest.
            for (size_t i = 0; i < options.size(); ++i)
            {
                Option const& o = options[i];
                if (o.effective <= 0.0f || o.hotSec > 0.0f || o.freeOnly)
                    continue;
                if (best < 0 || o.castSec < options[best].castSec ||
                    (o.castSec == options[best].castSec && o.effective > options[best].effective))
                    best = int(i);
            }
            return best;
        }

        if (a.need != Need::Lift && a.need != Need::Chain)
            return -1;

        float const missing = Missing(t);
        // On all the healing (the jumps of a chained heal too).
        auto overhealOk = [](Option const& o)
        {
            float const total = o.heal + o.otherHeal;
            return total - o.effective - o.otherEffective <= OVERHEAL_MAX * total;
        };
        // The mana also bought healing elsewhere (header).
        auto shared = [](Option const& o) { return o.effective / (o.effective + o.otherEffective); };

        auto fills = [](Option const& o)
        {
            float const total = o.heal + o.otherHeal;
            return total - o.effective - o.otherEffective <= FILL_OVERHEAL * total;
        };

        // First the heals that land without overheal, then (none qualifies) those within
        // OVERHEAL_MAX (header "rank": user 2026-11-30).
        float bestRate = 0.0f;
        for (int pass = 0; pass < 2 && best < 0; ++pass)
        for (size_t i = 0; i < options.size(); ++i)
        {
            Option const& o = options[i];
            if (o.pulls || o.emergencyOnly || o.freeOnly || o.effective <= 0.0f || !overhealOk(o) ||
                (pass == 0 && !fills(o)))
                continue;
            // A banked heal: only what costs no mana that would not come back (header "Banked").
            if (a.banked && !BankFits(t, h, a, o))
                continue;
            float const hps = o.heal / Busy(o);
            bool const hot = o.hotSec > 0.0f;
            float rate;
            if (a.banked)
                rate = CastCost(h, o) / (o.effective + o.otherEffective);   // mana per health healed
            else if (t.intake > 0.0f)
            {
                float const net = hps - t.intake;
                if (h.steady)
                {
                    // Holds the target: out-heals the damage, or keeps it above its reserve for
                    // STEADY_HOLD_SEC; a steady healer does not rest, so mana per health (header).
                    float const above = std::max(0.0f, t.health - a.reserve);
                    if (net < 0.0f && above < -net * STEADY_HOLD_SEC)
                        continue;
                    rate = CastCost(h, o) / (o.effective + o.otherEffective);
                }
                else
                {
                    // A HoT on a settled gap (nobody hits the target): slow is fine, it only
                    // has to out-heal the damage it still takes (an area aura).
                    if (net <= 0.0f || (!hot && missing / net > LIFT_MAX_SEC))
                        continue;
                    rate = CycleManaRate(t, h, o, std::max(a.deficit, missing), shared(o));
                }
            }
            else
                rate = CastCost(h, o) / (o.effective + o.otherEffective);   // mana per health healed

            if (best >= 0)
            {
                float const bestHps = options[best].heal / Busy(options[best]);
                bool const better = Tie(rate, bestRate) ? hps > bestHps : rate < bestRate;
                if (!better)
                    continue;
            }
            best = int(i);
            bestRate = rate;
        }
        if (best >= 0 || a.banked)
            return best;

        // Nothing lifts in time: the fastest heal that does not overheal or pull.
        for (size_t i = 0; i < options.size(); ++i)
        {
            Option const& o = options[i];
            if (o.pulls || o.emergencyOnly || o.freeOnly || o.effective <= 0.0f || !overhealOk(o))
                continue;
            if (best < 0 || o.heal / Busy(o) > options[best].heal / Busy(options[best]))
                best = int(i);
        }
        return best;
    }

    float BoostedHeal(Option const& o, Boost const& b)
    {
        return o.heal * (1.0f + std::min(1.0f, std::max(0.0f, b.critChance)) * (CRIT_MULT - 1.0f));
    }

    int PickBoosted(Target const& t, Assessment const& a, std::vector<Option> const& options, int picked,
                    Boost const& b)
    {
        bool const emergency = a.need == Need::Emergency;
        if (!emergency && a.need != Need::Lift && a.need != Need::Chain)
            return -1;

        auto const usable = [&](Option const& o)
        {
            return !o.pulls && o.heal > 0.0f && o.hotSec <= 0.0f && !(b.instant && o.castSec <= 0.0f) &&
                   !(o.emergencyOnly && !emergency) && !(o.freeOnly && !b.free);
        };
        auto const fits = [&](Option const& o)
        {
            if (emergency && o.castSec + LANDING_MARGIN_SEC >= a.timeToDie)
                return false;
            float const missingAtLanding = std::min(t.maxHealth, Missing(t) + Coming(t, o));
            return missingAtLanding >= BoostedHeal(o, b) * (1.0f - OVERHEAL_MAX);
        };

        // The mana does not last the fight: the most expensive heal that fits now (header).
        if (b.free && b.spendNow && !b.instant)
        {
            int pick = -1;
            for (size_t i = 0; i < options.size(); ++i)
                if (usable(options[i]) && fits(options[i]) && (pick < 0 || options[i].mana > options[pick].mana))
                    pick = int(i);
            return pick;
        }

        // The biggest heal that does not pull (with a cast time for an instant boost).
        int big = -1;
        for (size_t i = 0; i < options.size(); ++i)
        {
            Option const& o = options[i];
            if (!usable(o))
                continue;
            if (big < 0 || o.heal > options[big].heal)
                big = int(i);
        }
        if (big < 0)
            return -1;
        Option const& o = options[big];

        if (b.instant)
        {
            if (!emergency)
                return -1;
            bool const pickedInTime = picked >= 0 &&
                options[picked].castSec + LANDING_MARGIN_SEC < a.timeToDie;
            return pickedInTime ? -1 : big;
        }

        return fits(o) ? big : -1;
    }
}
}
