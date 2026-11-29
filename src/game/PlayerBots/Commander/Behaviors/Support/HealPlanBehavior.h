/*
 * PartyBot Commander layer 3: whom a healer bot heals, when, and with which rank ("heal" module).
 * Design: .kiro/docs/2026-11-01-heal-plan.md. Arithmetic: Behaviors/Support/HealPlan.h.
 *
 * Healer bots while the party fights (a party enemy), also before the healer is in combat
 * itself (2026-11-07; before, an out of combat healer healed with the original out of combat
 * rotation, past the pull's healing hold). Out of combat the order is cast after the Commander
 * hook (PartyBotAI::UpdateAI); while the pull holds healing (PullPlan::HoldsWaiting) only
 * emergencies. While the module runs, the rotation's own heal
 * choice is off (TeamBotAI::FindAndHealInjuredAlly / FindAndPreHealTarget): at its heal step
 * the rotation casts this module's HealOrder of the tick, or nothing (rest). Fade (RescueBehavior),
 * dispels and the rest of the rotation keep their order; while the order is Urgent (an
 * emergency that cannot wait a global cooldown) only control effects are dispelled before it (VetoChecks::IsDispelVetoed). ThreatBehavior's healer branch and
 * ManaBudgetBehavior's heal veto stand down; aggro is checked here (ThreatBehavior::HealPullLoss)
 * and mana through HealPlan::ManaWeight.
 *
 * Rhythm (user, 2026-11-01): wait until a target misses a deficit the healer can lift quickly,
 * chain heals until it is topped up, then rest (no heal, no HoT) so the five second rule ends and
 * spirit regeneration runs. Hybrid heals count their direct part plus
 * HealSpells::HOT_INCOMING_SHARE of the expected damage for the HoT part. The class kit says
 * which heals are used (ClassKit::CombatHealUse, user 2026-11-15): druid Regrowth and paladin
 * Holy Shock (instant, valued by the heal it triggers: HealSpells::HealingPart; 2026-11-15)
 * only in an emergency. Chain Heal counts its jumps on the others too (ChainHealForecast,
 * HealPlan::Option::otherHeal; 2026-11-15). The target's intake is the damage the HoTs on it
 * do not cover (PartyMemberFacts::hots).
 *
 * Settled gaps (party heal doc .kiro/docs/2026-11-28-party-heal-renew.md, user 2026-11-28): a
 * member that is no tank and no pet, with no enemy on it, has a gap that does not grow by
 * surprise. Only there priest Renew is used (HealUse::SettledOnly; never in combat 2026-11-15
 * to 28): its ranks are options of the lift like the direct heals (HealPlan::Option::hotSec),
 * so a low rank wins on a small gap by mana per health. On such a member the HoT ticks still to
 * come beyond its damage count as healed already (target health), so no heal lands on a gap a
 * HoT fills.
 *
 * Party heal (same doc): before the single-target heals, unless someone needs an emergency
 * heal. Each castable rank of a heal around the healer (Prayer of Healing, rank 1 too) is
 * valued by PartyHealForecast: at least PARTY_MIN_HURT targets missing health when it lands,
 * overheal on those at most HealPlan::OVERHEAL_MAX, nobody it reaches sinking to its reserve
 * before it lands, no aggro pulled (ThreatBehavior::HealPullLossOf on the total). Of those the
 * least HealPlan::CastCost per health healed (a tie: the bigger heal); cast when that beats
 * every single-target heal on the members it reaches by more than TIE_FRACTION. No member has
 * to reach its own deficit first: several small gaps together are enough.
 * With a heal boost ready (Inner Focus; user 2026-11-28): the ranks that cost at least the
 * mana of the biggest single heal on a hurt member (the one the boost otherwise goes to) are
 * valued boosted (every target's heal x the crit factor, capped at its missing health); the
 * biggest boosted heal that passes the rules above is cast with the boost (no comparison with
 * the single heals: it is free). None passes yet, but PARTY_MIN_HURT of the biggest such rank's
 * targets miss its boosted heal x (1 - OVERHEAL_MAX) within PARTY_BOOST_WAIT_SEC at the damage
 * they take: unboosted party heals wait (logged as a dropped order); single heals go on.
 *
 * HoTs and Swiftmend (Behaviors/Support/HotPlan.h, user 2026-11-15): the healer's HoT
 * (Rejuvenation) on a member being hit that has none of its own, the rank by HotPlan::PickHot;
 * before a lift's heal on that target, else when nobody needs a lift (most damage taken first).
 * Swiftmend: in an emergency first; else right before the eaten HoT's last tick when the
 * target misses its heal (or with two ticks left instead of a lift's cast). The lift of a target
 * whose HoT is about to be eaten waits for that deficit. A pure HoT starts no heal chain.
 *
 * Targets (alive, healable from here: line of sight, a heal whose own range reaches them;
 * until 2026-11-29 a flat 30 yd, short of the 40 yd heals), in this order:
 *  1. emergencies (being hit and at the reserve or dying within HealPlan::EMERGENCY_TTD_SEC),
 *     soonest death first;
 *  2. lifts and the target of a running chain, by time until they reach their reserve (members
 *     nobody hits come last; the healer itself is one of them when nothing hits it), then the
 *     chain, then health percent. Pets after players. (Until 2026-11-02 the chain came before
 *     every lift: strat-20261102-012937.)
 * The first target with a usable heal gets the order. Emergencies take a heal that pulls aggro
 * only when no other lands in time; their order is Urgent only when it cannot wait one global
 * cooldown (HealPlan.h "urgent", user 2026-11-29), else Assigned like a lift. Below ThreatBehavior::HEAL_IGNORE_THREAT_PCT
 * aggro is not checked.
 *
 * Value of a heal order (user 2026-11-29, party heal doc "Mana in the score"): benefit = the
 * health it restores (Value::Points), + the death penalty when the target would not last until
 * the next chance; cost = the overheal + its mana (ManaWorth::Points, as the shield and every
 * other mana spender; a free boost: none). Until 2026-11-29 heals were charged no mana and the
 * shield its mana, so the shield nearly never won. The mana is Proposal::manaCost: it ranks the
 * order against the shield and the other actions of the tick, but the arbiter does not drop a
 * heal for it (HealPlan's mana weight already decided the heal is due).
 *
 * Power Word: Shield (2026-11-03, taken over from the rotation with the heals; valued since
 * 2026-11-28, party heal doc "Pushback"): on the member that casts (ShieldValue::TypicalCastSec:
 * the healer itself, a caster) where it pays most: benefit = ShieldValue::Of (the hits it takes
 * within its horizon + Value::LostAction of the casting time their pushback would cost), cost =
 * its mana (ManaWorth, as the heals; heals are not charged their cast time either). A heal order next to the
 * heal of the tick, the arbiter takes the better; not while the pull holds. Not on Weakened Soul
 * or an active shield. Also on a member whose heals are reduced (SPELL_AURA_MOD_HEALING_PCT,
 * Mortal Strike; user 2026-11-29), valued by what it absorbs the same way: the heal orders on it
 * count their reduced heal (HealSpells::Estimate), the shield's absorb is not reduced. (Until 2026-11-28: only on itself below 50% health before a cast heal,
 * valued by the absorb alone.) The rotation's own shield casts stand down.
 *
 * Pull heal (Rivendare script doc 3.1, user 2026-11-29): a member the boss module stamped
 * MEMBER_PULL_HEAL (the tank Rivendare's skeletons hit): a heal on it turns them to the healer,
 * where the ranged's area spells wait for them. Every direct heal with effective healing on it
 * (HealPlan::EffectiveAtLanding; no HoT, its threat only comes with the ticks) and the shield on
 * it (its flat spell_threat; a non-caster too) gain DoctrineMember::pullPoints per enemy on it
 * that the cast turns (ThreatView::PredictCastThreat, WouldPullAggro), below the heal line too.
 * One more heal order next to the others. Turning an enemy whose EnemyFacts::heading is the
 * healer is no aggro loss (ThreatBehavior::HealPullLossOf).
 *
 * Pushback (same doc): the hits on the healer (CastPushback::Hits) lengthen its cast heals: each
 * option's cast time is the time it takes to land with them (the landing, the emergency's "in
 * time", the heal per second, the party heal's landing). A shield for someone about to die is the team
 * rescue's (2026-11-07: RescueAssigner compares it with Shield Wall, Lay on Hands and the rest,
 * so a priest does not shield a tank that walls); until then this module also shielded an
 * emergency its heal would not reach in time.
 *
 * Heal boosts (ClassKit::HealBoosts, cooldown doc .kiro/docs/2026-11-14-cooldowns.md 7.1,
 * user 2026-11-14): Inner Focus and Divine Favor wait for a deficit one big heal fills
 * (HealPlan::PickBoosted), then go on right before that heal (BotAction::prepSpell). While
 * one is ready the lifts themselves wait for that deficit (Target::boostDeficit; Divine Favor
 * too since 2026-11-15, its crit counted: x HealPlan::CRIT_MULT), on targets whose safe deficit
 * holds it, so the gap comes;
 * Nature's Swiftness makes the biggest heal instant in an emergency the picked heal would not
 * reach in time. The rotations' own Inner Focus and Divine Favor stand down while this module
 * decides heals.
 *
 * Free self heal (ClassKit::FreeSelfHeal, Desperate Prayer; user 2026-11-14): when the bot is hit
 * and misses at least its amount x (1 - OVERHEAL_MAX), it is cast first (a Replace proposal),
 * unless another member needs an emergency heal. Also for bots that are not healers (shadow
 * priests: ControlsSelfHealOf); nothing else of this module runs for them. Not among the
 * heals Pick chooses from.
 *
 * Steady (ClassKit::HealsSteadily, paladin, user 2026-11-16; any healer by facts, user
 * 2026-11-29, rivendare-20261129-191909): no lift + rest rhythm, a heal starts once the
 * efficient one lands on a deficit (full targets being hit included), the rank by mana per
 * health; with Divine Favor ready a target being hit is held for the boosted big heal
 * (HealPlan.h); CastWatch cancels one about to land as overheal (snipe: every order of a steady
 * healer is BotAction::preCast). A healer that is not always steady heals steadily while the
 * rest a lift + rest rhythm would get between lifts is shorter than the five second rule
 * (HealPlan::RestWindowSec over the members being hit, full ones too; pets that hold no enemy
 * do not count): resting would regain nothing. Trace "healsteady". While steady, priest Renew
 * also goes on any member (a tank too) that keeps losing health, a full one too: HotPlan's
 * rule that the ticks fit within the damage over its duration, the rank by mana per health
 * (HotPlan::PickHot byMana; a tank not below TANK_MIN_RANK_SHARE). Not in the lift + rest
 * rhythm: there its five second rule cost (HealPlan::CastCost) outweighs the low rank's mana.
 *
 * Emergency heal (user 2026-11-29): the cheapest that brings the target back above its reserve
 * until the next heal lands, the biggest only when none does (HealPlan.h "emergency").
 *
 * Inner Focus and mana (user 2026-11-29): with a free boost ready, the heals that cost more
 * mana than the healer has are options too (HealPlan::Option::freeOnly, Prayer of Healing ranks
 * likewise), only for the boosted heal (BotAction::prepResets: the boost goes up first, the heal
 * is checked after it). While the mana does not last the fight (ManaBudget tension > 1) the
 * boost does not wait for the biggest heal's gap (no Target::boostDeficit, no party heal hold):
 * it goes on the most expensive heal that fits now (HealPlan::Boost::spendNow).
 *
 * Aggro mid-cast: a heal order says whether it took a pull knowingly (BotAction::pullAccepted:
 * an emergency's pulling heal, a pull heal); CastWatch then does not cancel it, and checks the
 * others by this module's measure (ThreatBehavior::HealPullLossOf).
 *
 * Inputs: Value::TakenDps (measured damage or the enemy melee prediction, whichever is larger),
 * PartyMemberFacts::takenBurst for the reserve, mana regeneration and the ManaBudget tension.
 */

#ifndef MANGOS_COMMANDER_HEAL_PLAN_BEHAVIOR_H
#define MANGOS_COMMANDER_HEAL_PLAN_BEHAVIOR_H

#include "Commander/Behaviors/IBehavior.h"

namespace Commander
{
    class HealPlanBehavior : public IBehavior
    {
    public:
        // A chain goes on when the next heal starts within the bot interval + this after the
        // previous one ended.
        static constexpr uint32 CHAIN_GAP_MS = 500;
        // A pet that holds no enemy gets no HoT from this mana weight on (HealPlan::ManaWeight,
        // 0 plentiful .. 1 scarce).
        static constexpr float PET_HOT_MAX_MANA_WEIGHT = 0.5f;
        // A party heal needs this many targets that miss health when it lands (user 2026-11-28:
        // "3 or 4 hurt").
        static constexpr uint32 PARTY_MIN_HURT = 3;
        // A ready Inner Focus holds the small party heals while its boosted big one fills within
        // this (header "Party heal").
        static constexpr float PARTY_BOOST_WAIT_SEC = 10.0f;

        char const* GetId() const override { return "heal"; }
        bool AppliesTo(TeamBotAI const* bot) const override;
        bool TakesOver(Takeover what, TeamBotAI const* bot, WorldModel const& world, TeamPlan const& plan) const override;
        void Propose(TeamBotAI const* bot, WorldModel const& world,
                     TeamPlan const& plan, std::vector<Proposal>& out) const override;

        // The module is on and decides this healer's heals now (other modules check this).
        static bool ControlsHealingOf(TeamBotAI const* bot, WorldModel const& world);
        // The module is on and decides this bot's free self heal now (any role).
        static bool ControlsSelfHealOf(TeamBotAI const* bot, WorldModel const& world);
    };
}

#endif
