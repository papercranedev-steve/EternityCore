#include "Commander/Behaviors/Support/HealPlanBehavior.h"
#include "Commander/Behaviors/Support/HealPlan.h"
#include "Commander/Behaviors/Support/HotPlan.h"
#include "Commander/Behaviors/Support/ManaBudgetBehavior.h"
#include "Commander/Behaviors/Combat/ThreatBehavior.h"
#include "Commander/Perception/Values/ValueModel.h"
#include "Shared/CastTimes.h"
#include "Commander/Perception/Values/ManaWorth.h"
#include "Commander/Perception/Values/SurvivalValue.h"
#include "Commander/Perception/Forecast/ChainHealForecast.h"
#include "Commander/Perception/Forecast/IncomingTimeline.h"
#include "Commander/Perception/Forecast/PartyHealForecast.h"
#include "Commander/Perception/Forecast/CastPushback.h"
#include "Commander/Perception/Forecast/ThreatView.h"
#include "Commander/Perception/Values/ShieldValue.h"
#include "Commander/Perception/Values/HotCover.h"
#include "Commander/Perception/WorldModel.h"
#include "Commander/Coordination/TeamPlan.h"
#include "Commander/BotDirectives.h"
#include "Commander/Classes/ClassKit.h"
#include "Commander/CommanderMgr.h"
#include "Commander/Trace/Trace.h"
#include "TeamBotAI.h"
#include "HealSpells.h"
#include "Map.h"
#include "Spell.h"
#include "SpellEntry.h"
#include "SpellMgr.h"
#include "Timer.h"
#include <algorithm>
#include <cmath>
#include <functional>

namespace Commander
{
    namespace
    {
        struct Candidate
        {
            Unit* unit = nullptr;
            // A member, or an ally the party protects (AllyFacts::protect, boss doc G3).
            ObjectGuid guid;
            float healthPct = 0.0f;
            float deathPenalty = 0.0f;      // Value::DeathPenalty of the member or ally
            // Healed after the players (a pet), unless it holds an enemy for the party (an
            // off-tank, doctrine OffTank.h).
            bool last = false;
            HotPlan::HotTarget hotTarget = HotPlan::HotTarget::Member;     // its HoT rank (HotPlan::PickHot)
            HealPlan::Target target;
            HealPlan::Assessment assessment;
            std::vector<HealPlan::Option> options;
            std::vector<SpellEntry const*> spells;      // same index as options
            // Pure HoT ranks the healer may put on (none of its own is up), see HotPlan.h.
            std::vector<HotPlan::HotOption> hots;
            std::vector<SpellEntry const*> hotSpells;   // same index as hots
            // HotPlan ranks by mana per health (priest Renew on a member that keeps losing
            // health, header "Steady"), not the biggest that fits.
            bool hotsByMana = false;
            // Priest Renew ranks for HotPlan: its HoTs only while the healer heals steadily
            // (header "Steady"), moved into `hots` then.
            std::vector<HotPlan::HotOption> steadyHots;
            std::vector<SpellEntry const*> steadyHotSpells;
            // At full health now: a candidate only while the healer heals steadily.
            bool full = false;
            HotPlan::Eat eat;
            // A member whose gap does not grow by surprise: no tank, no pet, no enemy on it
            // (HealUse::SettledOnly heals; party heal doc).
            bool settled = false;
            // Its health now; target.health of a settled member also counts the HoT ticks still
            // to come that its damage does not eat (header), so no heal goes on a gap a HoT fills.
            float rawHealth = 0.0f;

            float Missing() const { return std::max(0.0f, target.maxHealth - target.health); }
            float RawMissing() const { return std::max(0.0f, target.maxHealth - rawHealth); }
        };

        // An enemy that is not controlled has `guid` as its victim.
        bool EnemyOn(WorldModel const& world, ObjectGuid guid)
        {
            return std::any_of(world.enemies.begin(), world.enemies.end(), [guid](EnemyFacts const& e)
                { return !e.crowdControlled && e.victim == guid; });
        }

        // HoT healing still to come on `m` beyond the damage over the HoTs' time: what they fill
        // of its gap (HotCover::Surplus; out of combat the same sum: RestTopUp).
        float HotSurplus(WorldModel const& world, PartyMemberFacts const& m)
        {
            return HotCover::Surplus(m.hots, Value::TakenDps(world, m.guid));
        }

        // The eatable HoT on the member (HotPlan::Eat: Swiftmend takes the one with the least
        // time left, anyone's). Empty when the bot has no eat spell or there is none.
        HotPlan::Eat EatOf(TeamBotAI const* bot, Unit* unit, PartyMemberFacts const& m)
        {
            HotPlan::Eat e;
            ClassKit const& kit = bot->Kit();
            SpellEntry const* eat = kit.HotConsumer();
            if (!eat)
                return e;
            PartyHot const* eaten = nullptr;
            uint32 ticks = 0;
            for (PartyHot const& h : m.hots)
            {
                SpellEntry const* spell = sSpellMgr.GetSpellEntry(h.spellId);
                uint32 const n = spell ? kit.HotConsumeTicks(spell) : 0;
                if (!n)
                    continue;
                if (!eaten || h.remainingMs < eaten->remainingMs)
                {
                    eaten = &h;
                    ticks = n;
                }
            }
            if (!eaten)
                return e;

            Player* me = bot->me;
            int32 const cooldownMs = me->GetSpellCooldownLeft(eat);
            e.known = true;
            e.cooldownSec = cooldownMs < 0 ? HealPlan::NO_LIMIT : float(cooldownMs) / 1000.0f;
            e.ready = cooldownMs == 0 && bot->CanTryToCastSpell(unit, eat);
            e.heal = HealSpells::EstimateDirectWithBase(me, unit, eat, eaten->perTick * float(ticks));
            e.ticksLeft = eaten->TicksLeft();
            e.lost = eaten->perTick * float(e.ticksLeft);
            if (e.ticksLeft)
                e.untilLastTickSec = float(eaten->nextTickMs + (e.ticksLeft - 1) * eaten->periodMs) / 1000.0f;
            return e;
        }

        // Calculation trace (Commander/Trace/Trace.h; review -Trace): what the module saw and
        // valued, so an overheal can be read instead of worked back from the decision points.
        char const* NeedText(HealPlan::Need need)
        {
            switch (need)
            {
                case HealPlan::Need::Rest:      return "rest";
                case HealPlan::Need::Lift:      return "lift";
                case HealPlan::Need::Chain:     return "chain";
                case HealPlan::Need::Emergency: return "emergency";
                default:                        return "none";
            }
        }

        float TraceSec(float sec)
        {
            return std::min(sec, 999.0f);   // HealPlan::NO_LIMIT
        }

        // "heal": one target, its need and every option as it would land (EffectiveAtLanding).
        void TraceCandidate(Candidate const& c)
        {
            std::string opts;
            for (size_t i = 0; i < c.options.size(); ++i)
            {
                HealPlan::Option const& o = c.options[i];
                opts += Trace::Format("%s{\"s\":%u,\"heal\":%.0f,\"eff\":%.0f,\"other\":%.0f,\"otherEff\":%.0f,"
                                      "\"cast\":%.2f,\"mana\":%.0f,\"hot\":%.1f%s%s%s}",
                                      opts.empty() ? "" : ",", c.spells[i]->Id, o.heal, HealPlan::EffectiveAtLanding(c.target, o),
                                      o.otherHeal, o.otherEffective, o.castSec, o.mana, o.hotSec,
                                      o.emergencyOnly ? ",\"emergencyOnly\":true" : "", o.pulls ? ",\"pulls\":true" : "",
                                      o.freeOnly ? ",\"freeOnly\":true" : "");
            }
            HealPlan::Assessment const& a = c.assessment;
            Trace::Emit("heal", Trace::Format("%s: %s, missing %.0f, intake %.0f/s", c.unit->GetName(), NeedText(a.need),
                                              c.Missing(), c.target.intake),
                        Trace::Format("{\"g\":\"%s\",\"hp\":%.0f,\"max\":%.0f,\"missing\":%.0f,\"intake\":%.1f,\"burst\":%.0f,"
                                      "\"need\":\"%s\",\"deficit\":%.0f,\"reserve\":%.0f,\"ttd\":%.1f,\"worstTtd\":%.1f,\"ttr\":%.1f,"
                                      "\"chained\":%s,\"cantWait\":%s,\"banked\":%s,\"bankSec\":%.1f,\"opts\":[%s]}",
                                      Trace::Guid(c.guid).c_str(), c.target.health, c.target.maxHealth, c.Missing(),
                                      c.target.intake, c.target.burst, NeedText(a.need), a.deficit, a.reserve,
                                      TraceSec(a.timeToDie), TraceSec(a.worstTimeToDie), TraceSec(a.timeToReserve),
                                      c.target.chained ? "true" : "false", a.cantWait ? "true" : "false",
                                      a.banked ? "true" : "false", a.bankWindowSec, opts.c_str()));
        }

        // "healorder": the order of a proposal and its value terms.
        void TraceOrder(Unit const* target, Proposal const& p, float heal, float effective, float castSec)
        {
            if (!Trace::On())
                return;
            Trace::Emit("healorder", Trace::Format("%s spell %u: %s, %.0f of %.0f lands, benefit %.2f cost %.2f",
                                                   target ? target->GetName() : "?", p.action.spell ? p.action.spell->Id : 0,
                                                   p.reason, effective, heal, p.benefit, p.cost),
                        Trace::Format("{\"g\":\"%s\",\"s\":%u,\"heal\":%.0f,\"eff\":%.0f,\"cast\":%.2f,\"benefit\":%.2f,"
                                      "\"cost\":%.2f,\"mana\":%.2f,\"tier\":%u}",
                                      Trace::Guid(p.action.target).c_str(), p.action.spell ? p.action.spell->Id : 0, heal,
                                      effective, castSec, p.benefit, p.cost, p.manaCost, uint32(p.tier)));
        }

        // A heal order's value (header "Value"): benefit against the overheal and the mana it
        // spends (ManaWorth, as the shield and every other mana spender; user 2026-11-29). The
        // mana ranks it, it does not drop it (Proposal::manaCost). `mana` 0: free (a free boost).
        void SetHealValue(Proposal& p, WorldModel const& world, PartyMemberFacts const* self,
                          float benefit, float overheal, float mana)
        {
            float const manaPoints = self && mana > 0.0f ? ManaWorth::Points(world, *self, mana) : 0.0f;
            p.SetValue(benefit, Value::Points(world, overheal) + manaPoints);
            p.manaCost = manaPoints;
        }

        // Swiftmend on the target (HotPlan::Decide said how). A heal order like the heals.
        void ProposeEat(TeamBotAI const* bot, WorldModel const& world, Candidate const& c,
                        HotPlan::EatUse use, float tickSec, std::vector<Proposal>& out)
        {
            bool const emergency = use == HotPlan::EatUse::Emergency;
            float const effective = std::min(c.eat.heal, c.RawMissing());
            Proposal p;
            p.kind = ProposalKind::HealOrder;
            p.tier = emergency && c.assessment.cantWait ? ProposalTier::Urgent : ProposalTier::Assigned;
            p.source = "heal";
            p.reason = emergency ? "emergency: eat HoT, instant heal" :
                       use == HotPlan::EatUse::Free ? "HoT's last tick: eat it, nearly free" :
                                                      "lift: eat HoT instead of a cast";
            p.action.type = BotActionType::Cast;
            p.action.target = c.guid;
            p.action.spell = bot->Kit().HotConsumer();
            float benefit = Value::Points(world, effective);
            if (emergency && c.assessment.timeToDie < HealPlan::GCD_SEC + tickSec * 2.0f)
                benefit += c.deathPenalty;
            // Cost: the overheal, the ticks the HoT still had, the mana.
            SetHealValue(p, world, world.FindMember(bot->me->GetObjectGuid()), benefit,
                         c.eat.heal - effective + c.eat.lost, HealSpells::ManaCost(bot->me, p.action.spell));
            out.push_back(p);
        }

        // The healer's HoT on a member being hit (HotPlan::PickHot). False = none fits. A pet
        // that holds no enemy for the party gets none while mana is scarce (HealPlan::ManaWeight
        // at PET_HOT_MAX_MANA_WEIGHT or more): its health matters least.
        bool ProposeHot(TeamBotAI const* bot, WorldModel const& world, Candidate const& c, float manaWeight,
                        std::vector<Proposal>& out)
        {
            if (c.hots.empty() || c.target.intake <= 0.0f)
                return false;
            if (c.hotTarget == HotPlan::HotTarget::Pet && manaWeight >= HealPlanBehavior::PET_HOT_MAX_MANA_WEIGHT)
                return false;
            int const index = HotPlan::PickHot(c.hots, c.hotTarget, c.hotsByMana);
            if (index < 0)
                return false;
            HotPlan::HotOption const& o = c.hots[index];
            float const effective = std::min(o.total, o.need);
            Proposal p;
            p.kind = ProposalKind::HealOrder;
            p.tier = ProposalTier::Assigned;
            p.source = "heal";
            p.reason = c.hotsByMana ? "keeps losing health, no own HoT: low-rank HoT" : "being hit, no own HoT: HoT";
            p.action.type = BotActionType::Cast;
            p.action.target = c.guid;
            p.action.spell = c.hotSpells[index];
            SetHealValue(p, world, world.FindMember(bot->me->GetObjectGuid()), Value::Points(world, effective),
                         o.total - effective, HealSpells::ManaCost(bot->me, p.action.spell));
            out.push_back(p);
            return true;
        }

        // The least CastCost per health of a single-target heal on `c` now: options that heal
        // (no emergency-only ones) and overheal at most OVERHEAL_MAX when they land.
        // HealPlan::NO_LIMIT = none.
        float BestSingleRate(HealPlan::Healer const& healer, Candidate const& c)
        {
            float best = HealPlan::NO_LIMIT;
            for (HealPlan::Option const& o : c.options)
            {
                if (o.heal <= 0.0f || o.emergencyOnly || o.freeOnly)
                    continue;
                float const effective = HealPlan::EffectiveAtLanding(c.target, o);
                if (effective <= 0.0f || o.heal - effective > HealPlan::OVERHEAL_MAX * o.heal)
                    continue;
                best = std::min(best, HealPlan::CastCost(healer, o) / effective);
            }
            return best;
        }

        // One castable rank of a party heal and what it does (PartyHealForecast).
        struct PartyRank
        {
            SpellEntry const* spell = nullptr;
            HealPlan::Option cast;      // mana and cast time only
            PartyHealForecast::Result r;
            bool freeOnly = false;      // costs more mana than the healer has: only with a free boost
        };

        // `r` with every heal scaled by `factor` (a boost's crit), capped again at the missing
        // health.
        PartyHealForecast::Result Scaled(PartyHealForecast::Result const& r, float factor)
        {
            PartyHealForecast::Result s = r;
            s.heal = s.effective = s.hurtHeal = 0.0f;
            for (PartyHealForecast::Reach& t : s.targets)
            {
                t.heal *= factor;
                t.effective = std::min(t.heal, t.missing);
                s.heal += t.heal;
                s.effective += t.effective;
                if (t.missing > 0.0f)
                    s.hurtHeal += t.heal;
            }
            return s;
        }

        // The party heal's own rules (header "Party heal"): hurt targets, overheal on them.
        bool PartyQualifies(PartyHealForecast::Result const& r)
        {
            return r.hurt >= HealPlanBehavior::PARTY_MIN_HURT && r.effective > 0.0f &&
                   r.hurtHeal - r.effective <= HealPlan::OVERHEAL_MAX * r.hurtHeal;
        }

        // A free heal boost (Inner Focus) is up or castable now: heals that cost more mana than
        // the bot has become castable with it (HealPlan::Option::freeOnly).
        bool FreeBoostReady(TeamBotAI const* bot)
        {
            Player* me = bot->me;
            for (HealBoostSpell const& s : bot->Kit().HealBoosts())
                if (s.spell && s.free && !s.instant &&
                    (me->HasAura(s.spell->Id) || (me->IsSpellReady(s.spell) && bot->CanTryToCastSpell(me, s.spell))))
                    return true;
            return false;
        }

        // `spell` is held back only by its mana: castable on `target` if it were free.
        bool CastableIfFree(TeamBotAI const* bot, Unit const* target, SpellEntry const* spell)
        {
            Player* me = bot->me;
            if (Powers(spell->powerType) != POWER_MANA || spell == bot->Kit().FreeSelfHeal())
                return false;
            uint32 const cost = Spell::CalculatePowerCost(spell, me);
            if (cost <= me->GetPower(POWER_MANA))
                return false;
            return bot->CanTryToCastSpellAs(target, spell, me->GetShapeshiftForm(), cost) &&
                   bot->PassesPartyCastChecks(target, spell);
        }

        // A non-instant heal boost castable now (Inner Focus), as PickBoost checks it.
        bool ReadyBoost(TeamBotAI const* bot, SpellEntry const*& spell, HealPlan::Boost& boost)
        {
            Player* me = bot->me;
            for (HealBoostSpell const& s : bot->Kit().HealBoosts())
            {
                if (!s.spell || s.instant)
                    continue;
                if (!me->HasAura(s.spell->Id) && (!me->IsSpellReady(s.spell) || !bot->CanTryToCastSpell(me, s.spell)))
                    continue;
                spell = s.spell;
                boost.free = s.free;
                boost.critChance = s.critChance;
                return true;
            }
            return false;
        }

        // The mana a single-target boost would save: the biggest heal on a hurt member (the one
        // HealPlan::PickBoosted casts with it).
        float SingleBoostMana(std::vector<Candidate> const& all)
        {
            float mana = 0.0f;
            for (Candidate const& c : all)
            {
                if (c.Missing() <= 0.0f)
                    continue;
                HealPlan::Option const* big = nullptr;
                for (HealPlan::Option const& o : c.options)
                    if (!o.emergencyOnly && o.hotSec <= 0.0f && o.heal > 0.0f && (!big || o.heal > big->heal))
                        big = &o;
                if (big)
                    mana = std::max(mana, big->mana);
            }
            return mana;
        }

        // A ready boost waits for this rank boosted (header "Party heal", Inner Focus): at least
        // PARTY_MIN_HURT of its targets miss the boosted heal x (1 - OVERHEAL_MAX) within
        // PARTY_BOOST_WAIT_SEC at the damage they take.
        bool BoostGapComing(WorldModel const& world, PartyHealForecast::Result const& boosted)
        {
            uint32 soon = 0;
            for (PartyHealForecast::Reach const& t : boosted.targets)
            {
                float const need = t.heal * (1.0f - HealPlan::OVERHEAL_MAX) - t.missing;
                if (need <= 0.0f)
                {
                    ++soon;
                    continue;
                }
                float const dps = Value::TakenDps(world, t.guid);
                if (dps > 0.0f && need / dps <= HealPlanBehavior::PARTY_BOOST_WAIT_SEC)
                    ++soon;
            }
            return soon >= HealPlanBehavior::PARTY_MIN_HURT;
        }

        // Someone is dying and a heal boost is ready or up (Inner Focus; user 2026-11-29: "if the
        // tank is in danger while the priest holds the big party heal, cast it now: it is free,
        // better than reading a Greater Heal"). The boosted party heal goes now when it reaches
        // every dying member and lands before each would die; its value counts their deaths it
        // prevents, as the single emergency heal does, and the mana the boost saves, so the
        // arbiter takes it over a paid single heal that saves no more. False = none: the dying
        // one's own heal (the single-target loop).
        bool ProposeEmergencyPartyHeal(TeamBotAI const* bot, WorldModel const& world, HealPlan::Healer const& healer,
                                       std::vector<Candidate> const& all, bool checkAggro,
                                       std::function<float(float)> const& landSec, std::vector<Proposal>& out)
        {
            Player* me = bot->me;
            ClassKit const& kit = bot->Kit();
            SpellEntry const* boostSpell = nullptr;
            HealPlan::Boost boost;
            if (!ReadyBoost(bot, boostSpell, boost))
                return false;
            PartyMemberFacts const* self = world.FindMember(me->GetObjectGuid());
            if (!self)
                return false;
            float const factor = 1.0f + std::min(1.0f, std::max(0.0f, boost.critChance)) * (HealPlan::CRIT_MULT - 1.0f);
            SpellEntry const* best = nullptr;
            PartyHealForecast::Result bestR;
            float bestPenalty = 0.0f;
            float bestMana = 0.0f;
            bool bestFreeOnly = false;
            // Urgent only when a dying member cannot wait a global cooldown (HealPlan.h "urgent").
            bool const cantWait = std::any_of(all.begin(), all.end(), [](Candidate const& c)
                { return c.assessment.need == HealPlan::Need::Emergency && c.assessment.cantWait; });
            for (SpellEntry const* spell : bot->m_spellListDirectHeal)
            {
                if (!PartyHealForecast::IsPartyHeal(spell) || kit.CombatHealUse(spell) == HealUse::Never)
                    continue;
                // A free boost also casts the ranks that cost more than the mana left.
                bool const freeOnly = !bot->CanTryToCastHeal(me, spell);
                if (freeOnly && !(boost.free && CastableIfFree(bot, me, spell)))
                    continue;
                float const castSec = landSec(BotShared::CastTimes::Sec(me, spell));     // with the pushback
                PartyHealForecast::Result const r = Scaled(PartyHealForecast::Of(bot, world, spell, castSec), factor);
                if (r.effective <= 0.0f)
                    continue;
                // Every dying member: reached, and still alive when it lands.
                bool saves = true;
                float penalty = 0.0f;
                float const nextChanceSec = std::max(HealPlan::GCD_SEC, castSec) + healer.tickSec * 2.0f;
                for (Candidate const& c : all)
                {
                    if (c.assessment.need != HealPlan::Need::Emergency)
                        continue;
                    bool const reached = std::any_of(r.targets.begin(), r.targets.end(),
                        [&c](PartyHealForecast::Reach const& t) { return t.guid == c.guid && t.effective > 0.0f; });
                    if (!reached || castSec + HealPlan::LANDING_MARGIN_SEC >= c.assessment.timeToDie)
                    {
                        saves = false;
                        break;
                    }
                    if (c.assessment.timeToDie < nextChanceSec)
                        penalty += c.deathPenalty;
                }
                if (!saves || (best && r.effective <= bestR.effective))
                    continue;
                if (checkAggro && ThreatBehavior::HealPullLossOf(bot, world, me, spell, r.effective) > 0.0f)
                    continue;
                best = spell;
                bestR = r;
                bestPenalty = penalty;
                bestMana = HealSpells::ManaCost(me, spell);
                bestFreeOnly = freeOnly;
            }
            if (!best)
                return false;
            Proposal p;
            p.kind = ProposalKind::HealOrder;
            p.tier = cantWait ? ProposalTier::Urgent : ProposalTier::Assigned;
            p.source = "heal";
            p.reason = "emergency: boost, party heal now";
            p.action.type = BotActionType::Cast;
            p.action.target = me->GetObjectGuid();
            p.action.spell = best;
            p.action.prepSpell = boostSpell;
            p.action.prepResets = bestFreeOnly;     // castable once the boost is up
            // A free boost: no mana (it used to be its mana added to the benefit, the same net).
            SetHealValue(p, world, self, Value::Points(world, bestR.effective) + bestPenalty,
                         bestR.heal - bestR.effective, boost.free ? 0.0f : bestMana);
            TraceOrder(me, p, bestR.heal, bestR.effective, 0.0f);
            out.push_back(p);
            return true;
        }

        // A party heal around the healer (Prayer of Healing, every rank; header "Party heal").
        bool ProposePartyHeal(TeamBotAI const* bot, WorldModel const& world, HealPlan::Healer const& healer,
                              std::vector<Candidate> const& all, bool checkAggro, bool manaShort,
                              std::function<float(float)> const& landSec, std::vector<Proposal>& out)
        {
            Player* me = bot->me;
            ClassKit const& kit = bot->Kit();
            for (Candidate const& c : all)
                if (c.assessment.need == HealPlan::Need::Emergency)
                    // The dying one first: by its own heal, or by the boosted party heal when it
                    // lands in time on every dying one (ProposeEmergencyPartyHeal).
                    return ProposeEmergencyPartyHeal(bot, world, healer, all, checkAggro, landSec, out);

            // The castable ranks (with a free boost ready also those that cost more than the
            // mana left, for the boosted heal only); one that someone it reaches would not last
            // for is out (that one's own heal first).
            bool const freeBoost = FreeBoostReady(bot);
            std::vector<PartyRank> ranks;
            for (SpellEntry const* spell : bot->m_spellListDirectHeal)
            {
                if (!PartyHealForecast::IsPartyHeal(spell) || kit.CombatHealUse(spell) == HealUse::Never)
                    continue;
                bool const freeOnly = !bot->CanTryToCastHeal(me, spell);
                if (freeOnly && !(freeBoost && CastableIfFree(bot, me, spell)))
                    continue;
                PartyRank k;
                k.spell = spell;
                k.freeOnly = freeOnly;
                k.cast.castSec = landSec(BotShared::CastTimes::Sec(me, spell));     // with the pushback
                k.cast.mana = HealSpells::ManaCost(me, spell);
                k.r = PartyHealForecast::Of(bot, world, spell, k.cast.castSec);
                if (k.r.targets.empty())
                    continue;
                bool late = false;
                for (PartyHealForecast::Reach const& t : k.r.targets)
                    for (Candidate const& c : all)
                        if (c.guid == t.guid && t.missing > 0.0f &&
                            c.assessment.timeToReserve < k.cast.castSec + HealPlan::LANDING_MARGIN_SEC)
                            late = true;
                if (Trace::On() && k.r.hurt > 0)
                {
                    // "healparty": a rank, its targets as it lands, the rules it passes.
                    std::string targets;
                    for (PartyHealForecast::Reach const& t : k.r.targets)
                        targets += Trace::Format("%s{\"g\":\"%s\",\"heal\":%.0f,\"missing\":%.0f,\"eff\":%.0f}",
                                                 targets.empty() ? "" : ",", Trace::Guid(t.guid).c_str(), t.heal, t.missing,
                                                 t.effective);
                    bool const ok = PartyQualifies(k.r);
                    float const rate = k.r.effective > 0.0f ? HealPlan::CastCost(healer, k.cast) / k.r.effective : -1.0f;
                    Trace::Emit("healparty", Trace::Format("spell %u: %.0f of %.0f lands, %u hurt, %.2f mana/health%s",
                                                           spell->Id, k.r.effective, k.r.heal, k.r.hurt, rate,
                                                           late ? ", too late for someone" : ok ? "" : ", fails the hurt/overheal rule"),
                                Trace::Format("{\"s\":%u,\"cast\":%.2f,\"mana\":%.0f,\"castCost\":%.1f,\"heal\":%.0f,\"eff\":%.0f,"
                                              "\"hurtHeal\":%.0f,\"hurt\":%u,\"rate\":%.3f,\"qualifies\":%s,\"late\":%s,\"t\":[%s]}",
                                              spell->Id, k.cast.castSec, k.cast.mana, HealPlan::CastCost(healer, k.cast),
                                              k.r.heal, k.r.effective, k.r.hurtHeal, k.r.hurt, rate, ok ? "true" : "false",
                                              late ? "true" : "false", targets.c_str()));
                }
                if (!late)
                    ranks.push_back(k);
            }
            if (ranks.empty())
                return false;

            // Inner Focus (user 2026-11-28): on the party heal when that saves more mana than the
            // single heal it would otherwise wait for, and the boosted heal fills its targets.
            SpellEntry const* boostSpell = nullptr;
            HealPlan::Boost boost;
            if (ReadyBoost(bot, boostSpell, boost))
            {
                float const factor = 1.0f + std::min(1.0f, std::max(0.0f, boost.critChance)) * (HealPlan::CRIT_MULT - 1.0f);
                float const singleMana = SingleBoostMana(all);
                PartyRank const* pick = nullptr;
                PartyHealForecast::Result pickR;
                PartyRank const* waitFor = nullptr;     // the biggest rank worth the boost
                for (PartyRank const& k : ranks)
                {
                    if (k.cast.mana < singleMana || (k.freeOnly && !boost.free))
                        continue;
                    PartyHealForecast::Result const s = Scaled(k.r, factor);
                    if (!waitFor || k.cast.mana > waitFor->cast.mana)
                        waitFor = &k;
                    if (!PartyQualifies(s) || (pick && s.effective <= pickR.effective))
                        continue;
                    if (checkAggro && ThreatBehavior::HealPullLossOf(bot, world, me, k.spell, s.effective) > 0.0f)
                        continue;
                    pick = &k;
                    pickR = s;
                }
                PartyMemberFacts const* self = world.FindMember(me->GetObjectGuid());
                if (pick && self)
                {
                    Proposal p;
                    p.kind = ProposalKind::HealOrder;
                    p.tier = ProposalTier::Assigned;
                    p.source = "heal";
                    p.reason = "party hurt: boost, big party heal";
                    p.action.type = BotActionType::Cast;
                    p.action.target = me->GetObjectGuid();
                    p.action.spell = pick->spell;
                    p.action.prepSpell = boostSpell;
                    p.action.prepResets = pick->freeOnly;   // castable once the boost is up
                    SetHealValue(p, world, self, Value::Points(world, pickR.effective), pickR.heal - pickR.effective,
                                 boost.free ? 0.0f : pick->cast.mana);
                    TraceOrder(me, p, pickR.heal, pickR.effective, pick->cast.castSec);
                    out.push_back(p);
                    return true;
                }
                // The big gap is coming: no small party heal fills it first (the single heals
                // still go by their own rules). Written to the decision log as a dropped order.
                // Not while the mana does not last the fight (HealPlan::Boost::spendNow): the
                // boost goes on the next heal that fits instead.
                if (!manaShort && waitFor && BoostGapComing(world, Scaled(waitFor->r, factor)))
                {
                    Proposal p;
                    p.kind = ProposalKind::HealOrder;
                    p.tier = ProposalTier::Assigned;
                    p.source = "heal";
                    p.reason = "heal boost ready: party heal held until the boosted big one fills";
                    p.action.type = BotActionType::Cast;
                    p.action.target = me->GetObjectGuid();
                    p.action.spell = waitFor->spell;
                    p.SetValue(0.0f, 0.0f);
                    out.push_back(p);
                    return false;
                }
            }

            PartyRank const* bestRank = nullptr;
            float bestRate = 0.0f;
            for (PartyRank const& k : ranks)
            {
                PartyHealForecast::Result const& r = k.r;
                if (k.freeOnly || !PartyQualifies(r))
                    continue;
                float const rate = HealPlan::CastCost(healer, k.cast) / r.effective;
                if (bestRank && (rate > bestRate || (std::fabs(rate - bestRate) <= HealPlan::TIE_FRACTION * bestRate &&
                                                     r.effective <= bestRank->r.effective)))
                    continue;
                if (checkAggro && ThreatBehavior::HealPullLossOf(bot, world, me, k.spell, r.effective) > 0.0f)
                    continue;
                bestRank = &k;
                bestRate = rate;
            }
            if (!bestRank)
                return false;
            SpellEntry const* bestSpell = bestRank->spell;
            PartyHealForecast::Result const& best = bestRank->r;

            // Cheaper per health than any single heal on the members it reaches.
            float single = HealPlan::NO_LIMIT;
            ObjectGuid singleOn;
            for (PartyHealForecast::Reach const& t : best.targets)
                for (Candidate const& c : all)
                    if (c.guid == t.guid)
                    {
                        float const rate = BestSingleRate(healer, c);
                        if (rate < single)
                        {
                            single = rate;
                            singleOn = c.guid;
                        }
                    }
            bool const singleCheaper = single < HealPlan::NO_LIMIT && bestRate >= single * (1.0f - HealPlan::TIE_FRACTION);
            if (Trace::On())
                Trace::Emit("healpartypick", Trace::Format("spell %u at %.2f mana/health vs single heal %s: %s", bestSpell->Id,
                                                           bestRate, single < HealPlan::NO_LIMIT ? Trace::Format("%.2f", single).c_str() : "none fits",
                                                           singleCheaper ? "single heals" : "party heal"),
                            Trace::Format("{\"s\":%u,\"rate\":%.3f,\"single\":%.3f,\"singleOn\":\"%s\",\"party\":%s}",
                                          bestSpell->Id, bestRate, single < HealPlan::NO_LIMIT ? single : -1.0f,
                                          Trace::Guid(singleOn).c_str(), singleCheaper ? "false" : "true"));
            if (singleCheaper)
                return false;

            Proposal p;
            p.kind = ProposalKind::HealOrder;
            p.tier = ProposalTier::Assigned;
            p.source = "heal";
            p.reason = "party hurt: party heal";
            p.action.type = BotActionType::Cast;
            p.action.target = me->GetObjectGuid();
            p.action.spell = bestSpell;
            SetHealValue(p, world, world.FindMember(me->GetObjectGuid()), Value::Points(world, best.effective),
                         best.heal - best.effective, bestRank->cast.mana);
            TraceOrder(me, p, best.heal, best.effective, bestRank->cast.castSec);
            out.push_back(p);
            return true;
        }

        bool IsMoreUrgent(Candidate const& a, Candidate const& b)
        {
            bool const ea = a.assessment.need == HealPlan::Need::Emergency;
            bool const eb = b.assessment.need == HealPlan::Need::Emergency;
            if (ea != eb)
                return ea;
            if (ea)
                return a.assessment.timeToDie < b.assessment.timeToDie;
            // A banked heal ahead of its lift comes after every heal that is due.
            if (a.assessment.banked != b.assessment.banked)
                return !a.assessment.banked;
            if (a.last != b.last)
                return !a.last;
            // A chain and a lift by who reaches the reserve first: until 2026-11-02 a chain came
            // before every lift, and the priest topped up a rogue at 65% while the tank sank from
            // 53% into an emergency (strat-20261102-012937). The chain only breaks ties.
            if (a.assessment.timeToReserve != b.assessment.timeToReserve)
                return a.assessment.timeToReserve < b.assessment.timeToReserve;
            bool const ca = a.assessment.need == HealPlan::Need::Chain;
            bool const cb = b.assessment.need == HealPlan::Need::Chain;
            if (ca != cb)
                return ca;
            return a.healthPct < b.healthPct;
        }

        // Header "Pull heal": what casting `spell` on `target` gains by turning the enemies
        // hitting it to the healer (MEMBER_PULL_HEAL's points x how many it turns). 0 without
        // the stamp.
        float PullGain(TeamBotAI const* bot, WorldModel const& world, TeamPlan const& plan, Unit* target,
                       SpellEntry const* spell)
        {
            float const per = plan.doctrine.PullHealPoints(target->GetObjectGuid());
            if (per <= 0.0f || !spell)
                return 0.0f;
            Player* me = bot->me;
            std::vector<ThreatView::EnemyThreatDelta> deltas;
            ThreatView::PredictCastThreat(me, target, spell, deltas);
            // (the heal's part and the flat part come as two deltas per enemy)
            std::vector<ThreatView::EnemyThreatDelta> summed;
            for (ThreatView::EnemyThreatDelta const& d : deltas)
            {
                auto it = std::find_if(summed.begin(), summed.end(),
                                       [&d](ThreatView::EnemyThreatDelta const& s) { return s.enemy == d.enemy; });
                if (it == summed.end())
                    summed.push_back(d);
                else
                    it->added += d.added;
            }
            uint32 turned = 0;
            for (ThreatView::EnemyThreatDelta const& d : summed)
            {
                EnemyFacts const* e = world.FindEnemy(d.enemy);
                if (e && d.added > 0.0f && e->victim == target->GetObjectGuid() &&
                    ThreatView::WouldPullAggro(*e, me->GetObjectGuid(), d.added))
                    ++turned;
            }
            return per * float(turned);
        }

        // Header "Pull heal": the best direct heal on each stamped member, its turned enemies on
        // top of the health it restores; a heal order next to the others.
        void ProposePullHeal(TeamBotAI const* bot, WorldModel const& world, TeamPlan const& plan,
                             PartyMemberFacts const& self, std::vector<Candidate> const& all, std::vector<Proposal>& out)
        {
            for (Candidate const& c : all)
            {
                if (plan.doctrine.PullHealPoints(c.guid) <= 0.0f)
                    continue;
                int best = -1;
                float bestNet = 0.0f;
                float bestBenefit = 0.0f;
                float bestEffective = 0.0f;
                for (size_t i = 0; i < c.options.size(); ++i)
                {
                    HealPlan::Option const& o = c.options[i];
                    if (o.hotSec > 0.0f || o.heal <= 0.0f || o.emergencyOnly || o.freeOnly)
                        continue;
                    float const effective = HealPlan::EffectiveAtLanding(c.target, o);
                    if (effective <= 0.0f)
                        continue;
                    float const pull = PullGain(bot, world, plan, c.unit, c.spells[i]);
                    if (pull <= 0.0f)
                        continue;
                    float const benefit = Value::Points(world, effective) + pull;
                    float const net = benefit - Value::Points(world, o.heal - effective) -
                                      ManaWorth::Points(world, self, o.mana);
                    if (best < 0 || net > bestNet)
                    {
                        best = int(i);
                        bestNet = net;
                        bestBenefit = benefit;
                        bestEffective = effective;
                    }
                }
                if (best < 0)
                    continue;
                Proposal p;
                p.kind = ProposalKind::HealOrder;
                p.tier = ProposalTier::Assigned;
                p.source = "heal";
                p.reason = "pull heal: brings the enemies on it to me";
                p.action.type = BotActionType::Cast;
                p.action.target = c.guid;
                p.action.spell = c.spells[best];
                p.action.pullAccepted = true;   // the pull is the point (CastWatch)
                SetHealValue(p, world, &self, bestBenefit, c.options[best].heal - bestEffective, c.options[best].mana);
                out.push_back(p);
            }
        }

        // Power Word: Shield on a member that casts (header "Shield"): the healer itself or a
        // caster being hit, valued by ShieldValue (the hits it takes + the casting time their
        // pushback would cost), and on a member stamped MEMBER_PULL_HEAL (header "Pull heal")
        // what it turns; cost: its mana. The best one, a heal order next to the heals (the
        // arbiter takes the better). False = none pays.
        bool ProposeShield(TeamBotAI const* bot, WorldModel const& world, TeamPlan const& plan,
                           PartyMemberFacts const& self, std::vector<Proposal>& out)
        {
            SpellEntry const* shield = bot->Kit().AllyShield();
            if (!shield)
                return false;
            Player* me = bot->me;
            // The spell's base amount (as SelfShieldFacts; +healing on it is not counted).
            float absorb = 0.0f;
            for (uint32 i = 0; i < MAX_EFFECT_INDEX; ++i)
                if (shield->EffectApplyAuraName[i] == SPELL_AURA_SCHOOL_ABSORB)
                    absorb = float(std::max(0, shield->CalculateSimpleValue(SpellEffectIndex(i))));
            if (absorb <= 0.0f)
                return false;
            float const cost = ManaWorth::Points(world, self, HealSpells::ManaCost(me, shield));

            PartyMemberFacts const* best = nullptr;
            float bestNet = 0.0f;
            ShieldValue::Result bestValue;
            bool bestPulls = false;
            bool bestReduced = false;
            for (PartyMemberFacts const& m : world.party)
            {
                if (m.isPet || !m.alive || m.charmed)
                    continue;
                Unit* unit = me->GetMap()->GetUnit(m.guid);
                if (!unit)
                    continue;
                bool const caster = ShieldValue::TypicalCastSec(m) > 0.0f;
                // Heals on it are reduced (Mortal Strike; user 2026-11-29): the shield is not, so
                // it is valued by what it absorbs like on a caster, the heal orders it competes
                // with by their reduced heal (HealSpells::Estimate).
                bool const reduced = unit->GetMaxNegativeAuraModifier(SPELL_AURA_MOD_HEALING_PCT) < 0;
                if (!caster && !reduced && plan.doctrine.PullHealPoints(m.guid) <= 0.0f)
                    continue;
                // Weakened Soul gives shield immunity; one shield at a time. In sight (as the
                // heal targets): out of it the shield failed every 0.6 s for 3 s
                // (rivendare-20261129-151545).
                if (unit->IsImmuneToMechanic(MECHANIC_SHIELD) || unit->HasAura(shield->Id) ||
                    (unit != me && !me->IsWithinLOSInMap(unit)) || !bot->CanTryToCastSpell(unit, shield))
                    continue;
                ShieldValue::Result v = caster || reduced ? ShieldValue::Of(world, m, absorb) : ShieldValue::Result();
                float const pull = PullGain(bot, world, plan, unit, shield);
                v.benefit += pull;
                float const net = v.benefit - cost;
                if (net > bestNet)
                {
                    best = &m;
                    bestNet = net;
                    bestValue = v;
                    bestPulls = pull > 0.0f;
                    bestReduced = reduced && !caster;
                }
            }
            if (!best)
                return false;

            Proposal p;
            p.kind = ProposalKind::HealOrder;
            p.tier = ProposalTier::Assigned;
            p.source = "heal";
            p.reason = bestPulls ? "pull heal: shield it, brings the enemies on it to me" :
                       bestReduced ? "heals on it are reduced: shield it" :
                       best->guid == self.guid ? "hits push my casts back: shield myself"
                                               : "hits push a caster back: shield it";
            p.action.type = BotActionType::Cast;
            p.action.target = best->guid;
            p.action.spell = shield;
            p.SetValue(bestValue.benefit, cost);
            p.manaCost = cost;      // all mana; only one that pays is proposed (bestNet > 0)
            out.push_back(p);
            return true;
        }

        // The free self heal (Desperate Prayer, see the header): hit, and missing at least about
        // its amount. Not while another member needs an emergency heal (it takes a GCD).
        bool ProposeFreeSelfHeal(TeamBotAI const* bot, WorldModel const& world, PartyMemberFacts const& self,
                                 bool otherEmergency, std::vector<Proposal>& out)
        {
            SpellEntry const* spell = bot->Kit().FreeSelfHeal();
            if (!spell || otherEmergency || !self.CanAct())
                return false;
            Player* me = bot->me;
            if (Value::TakenDps(world, self.guid) <= 0.0f)
                return false;
            // (from Shadowform: the arbiter leaves the form first, TeamBotAI::DoCastWithStance)
            if (!me->IsSpellReady(spell) || !bot->CanCastWithStance(me, spell))
                return false;
            float const heal = HealSpells::Estimate(me, me, spell).direct;
            float const missing = float(me->GetMaxHealth()) - float(me->GetHealth());
            if (heal <= 0.0f || missing < heal * (1.0f - HealPlan::OVERHEAL_MAX))
                return false;

            Proposal p;
            p.tier = SurvivalValue::Of(world, self).InDanger() ? ProposalTier::Urgent : ProposalTier::Assigned;
            p.source = "heal";
            p.reason = "hit, free self heal fits";
            p.action.type = BotActionType::Cast;
            p.action.target = self.guid;
            p.action.spell = spell;
            float const effective = std::min(heal, missing);
            p.SetValue(Value::Points(world, effective), Value::Points(world, heal - effective));
            out.push_back(p);
            return true;
        }

        // A heal boost that makes the next heal bigger or free is ready (Inner Focus, Divine
        // Favor; user 2026-11-15: Divine Favor as Inner Focus): the deficit the lift waits for,
        // so the boosted biggest heal (crit counted) fills it (HealPlan::Target::boostDeficit).
        // Not Nature's Swiftness (instant: emergencies only). 0 = none ready. A free boost while
        // the mana does not last the fight (`manaShort`, HealPlan::Boost::spendNow): no wait.
        float BoostWait(TeamBotAI const* bot, std::vector<HealPlan::Option> const& options, bool manaShort)
        {
            Player* me = bot->me;
            for (HealBoostSpell const& s : bot->Kit().HealBoosts())
            {
                if (!s.spell || s.instant || (s.free && manaShort))
                    continue;
                // Ready for the coming heal: the global cooldown of the heal before does not
                // count (it ended the wait in every tick between two heals).
                if (!me->HasAura(s.spell->Id) &&
                    (!me->IsSpellReady(s.spell) ||
                     !bot->CanTryToCastSpellBesidesTimers(me, s.spell, me->GetShapeshiftForm(),
                                                          me->GetPower(Powers(s.spell->powerType)))))
                    continue;
                HealPlan::Boost b;
                b.free = s.free;
                b.critChance = s.critChance;
                // The heals PickBoosted takes outside an emergency.
                float biggest = 0.0f;
                for (HealPlan::Option const& o : options)
                    if (!o.emergencyOnly && o.hotSec <= 0.0f && (!o.freeOnly || b.free))   // HealPlan::PickBoosted
                        biggest = std::max(biggest, HealPlan::BoostedHeal(o, b));
                return biggest * (1.0f - HealPlan::OVERHEAL_MAX);
            }
            return 0.0f;
        }

        // A ready heal boost that suits this heal (HealPlan::PickBoosted): the option to cast
        // with it, and the boost; -1 = none.
        int PickBoost(TeamBotAI const* bot, Candidate const& c, int picked, bool manaShort,
                      SpellEntry const*& boostSpell, HealPlan::Boost& boost)
        {
            Player* me = bot->me;
            for (HealBoostSpell const& s : bot->Kit().HealBoosts())
            {
                if (!s.spell)
                    continue;
                // Already on (put up in a tick whose heal did not go out): counts as ready.
                if (!me->HasAura(s.spell->Id) && (!me->IsSpellReady(s.spell) || !bot->CanTryToCastSpell(me, s.spell)))
                    continue;
                HealPlan::Boost b;
                b.free = s.free;
                b.critChance = s.critChance;
                b.instant = s.instant;
                b.spendNow = s.free && manaShort;
                int const index = HealPlan::PickBoosted(c.target, c.assessment, c.options, picked, b);
                if (index < 0)
                    continue;
                boostSpell = s.spell;
                boost = b;
                return index;
            }
            return -1;
        }

        char const* ReasonOf(HealPlan::Need need)
        {
            switch (need)
            {
                case HealPlan::Need::Emergency: return "emergency heal";
                case HealPlan::Need::Chain:     return "continue heal chain";
                default:                        return "deficit reached, lift";
            }
        }
    }

    bool HealPlanBehavior::AppliesTo(TeamBotAI const* bot) const
    {
        // (heals the team: a healer, or a bot given the heal function because nobody else heals)
        return bot->GetRole() == ROLE_HEALER || bot->HealsForTeam() || bot->Kit().FreeSelfHeal();
    }

    bool HealPlanBehavior::ControlsSelfHealOf(TeamBotAI const* bot, WorldModel const& world)
    {
        return sCommanderMgr.IsEnabled() && sCommanderMgr.IsModuleEnabled("heal") &&
               world.HasPartyEnemy();
    }

    bool HealPlanBehavior::TakesOver(Takeover what, TeamBotAI const* bot, WorldModel const& world,
                                     TeamPlan const& /*plan*/) const
    {
        return what == Takeover::Healing && ControlsHealingOf(bot, world);
    }

    bool HealPlanBehavior::ControlsHealingOf(TeamBotAI const* bot, WorldModel const& world)
    {
        if (!sCommanderMgr.IsEnabled() || !sCommanderMgr.IsModuleEnabled("heal") || !world.HasPartyEnemy())
            return false;
        // Heals the team by function (PartyMemberFacts::HealsTeam: a healer, or nobody else heals).
        PartyMemberFacts const* self = world.FindMember(bot->me->GetObjectGuid());
        return self ? self->HealsTeam() : bot->GetRole() == ROLE_HEALER;
    }

    void HealPlanBehavior::Propose(TeamBotAI const* bot, WorldModel const& world,
                                   TeamPlan const& plan, std::vector<Proposal>& out) const
    {
        Player* me = bot->me;
        PartyMemberFacts const* myFacts = world.FindMember(me->GetObjectGuid());
        if (!myFacts)
            return;
        if (!ControlsHealingOf(bot, world))
        {
            // A bot that is not a healer: only its free self heal (user 2026-11-14).
            if (ControlsSelfHealOf(bot, world))
                ProposeFreeSelfHeal(bot, world, *myFacts, false, out);
            return;
        }

        // Still out of combat while the tank goes out (PullPlan::HoldsWaiting): emergencies only.
        // Once the pack is on the way the heals' own threat check below decides (user 2026-11-29).
        bool const heldByPull = !me->IsInCombat() && plan.pull.HoldsWaiting(true);
        SpellEntry const* freeSelfHeal = bot->Kit().FreeSelfHeal();

        uint32 const now = WorldTimer::getMSTime();
        uint32 const tickMs = sCommanderMgr.GetBotUpdateInterval();

        HealPlan::Healer healer;
        healer.regen = myFacts->manaRegen;
        healer.regenCasting = myFacts->manaRegenCasting;
        healer.tickSec = tickMs / 1000.0f;
        ManaBudgetBehavior::Budget budget;
        float const tension = ManaBudgetBehavior::ComputeBudget(bot, world, budget) ? budget.tension : 0.0f;
        float const manaPct = myFacts->maxMana ? float(myFacts->mana) * 100.0f / float(myFacts->maxMana) : 100.0f;
        healer.manaWeight = HealPlan::ManaWeight(tension, manaPct);
        // Always for the paladin; for the others once the targets are known (header "Steady").
        healer.steady = bot->Kit().HealsSteadily();
        healer.fiveSecondLeftSec = float(myFacts->fiveSecondRuleMs) / 1000.0f;
        healer.mana = float(myFacts->mana);
        healer.maxMana = float(myFacts->maxMana);
        // The mana does not last the fight: a free boost is spent now (HealPlan::Boost::spendNow).
        bool const manaShort = tension > 1.0f;
        // Heals that cost more than the mana left are options for a free boost (Option::freeOnly).
        bool const freeBoost = FreeBoostReady(bot);
        // The healer's own coming lockout (an area stun on the party): the last heal before it
        // must carry its targets through it (HealPlan::Healer::NextChanceSec).
        if (IncomingTimeline::Lockout const* lockout = IncomingTimeline::Of(world, *myFacts).NextLockout())
        {
            healer.lockoutStartSec = lockout->startSec;
            healer.lockoutEndSec = lockout->endSec;
        }

        BotDirectives const& directives = bot->Directives();
        ClassKit const& kit = bot->Kit();
        // The hits on the healer push its casts back (CastPushback.h, user 2026-11-28): a heal's
        // cast time is the time it takes to land with them (its absorbs take hits first).
        std::vector<CastPushback::Hit> const myHits = CastPushback::Hits(world, *myFacts, IncomingTimeline::HORIZON_SEC);
        auto const landSec = [&myHits, myFacts](float castSec)
        {
            float absorb = myFacts->absorb;
            return castSec + CastPushback::DelaySec(myHits, 0.0f, castSec, absorb);
        };
        std::vector<Candidate> all;
        // Castable heals on `c` (ChooseHeal's options): direct heals into options, pure HoTs into
        // hots. `m`: the member (Chain Heal's jumps), null for an ally.
        auto const addOptions = [&](Candidate& c, HealChoice const& choice, PartyMemberFacts const* m)
        {
            for (HealSpells::Option const& o : choice.options)
            {
                // The free self heal has its own rule (ProposeFreeSelfHeal).
                HealUse const use = kit.CombatHealUse(o.spell);
                if (o.spell == freeSelfHeal || use == HealUse::Never)
                    continue;
                if (use == HealUse::SettledOnly)
                {
                    if (o.amount.direct > 0.0f || o.amount.periodic <= 0.0f || o.amount.periodicSec <= 0.0f)
                        continue;
                    {
                        // Any member (a tank too) that keeps losing health: a low rank by HotPlan
                        // (the ticks within the damage), only while the healer heals steadily
                        // (header "Steady", user 2026-11-29).
                        HotPlan::HotOption h;
                        h.total = o.amount.periodic;
                        h.need = c.Missing() + c.target.intake * o.amount.periodicSec * HotPlan::MATCH_SHARE;
                        h.mana = o.mana;    // steady: no five second rule cost (HealPlan::CastCost)
                        c.steadyHots.push_back(h);
                        c.steadyHotSpells.push_back(o.spell);
                    }
                    if (!c.settled)
                        continue;
                    // A pure HoT on a settled gap: also valued with the direct heals (HealPlan.h).
                    HealPlan::Option p;
                    p.heal = o.amount.periodic;
                    p.mana = o.mana;
                    p.castSec = o.castSec;
                    p.hotSec = o.amount.periodicSec;
                    c.options.push_back(p);
                    c.spells.push_back(o.spell);
                    continue;
                }
                if (o.amount.direct <= 0.0f)
                {
                    // A pure HoT (ProposeHot).
                    if (use != HealUse::Normal || o.amount.periodic <= 0.0f)
                        continue;
                    HotPlan::HotOption h;
                    h.total = o.amount.periodic;
                    h.need = c.Missing() + c.target.intake * o.amount.periodicSec * HotPlan::MATCH_SHARE;
                    // Its mana with the regeneration the cast takes away (HealPlan::CastCost).
                    HealPlan::Option cast;
                    cast.mana = o.mana;
                    cast.castSec = o.castSec;
                    h.mana = HealPlan::CastCost(healer, cast);
                    c.hots.push_back(h);
                    c.hotSpells.push_back(o.spell);
                    continue;
                }
                HealPlan::Option p;
                p.heal = o.amount.direct;
                if (o.amount.periodic > 0.0f)
                    p.heal += std::min(o.amount.periodic,
                                       c.target.intake * o.amount.periodicSec * HealSpells::HOT_INCOMING_SHARE);
                p.mana = o.mana;
                p.castSec = landSec(o.castSec);
                p.emergencyOnly = use == HealUse::EmergencyOnly;
                // Chain Heal: what its jumps heal on the others (2026-11-15).
                if (m)
                {
                    ChainHealForecast::Jumps const jumps = ChainHealForecast::Of(bot, world, *m, o.spell, o.castSec);
                    p.otherHeal = jumps.heal;
                    p.otherEffective = jumps.effective;
                }
                c.options.push_back(p);
                c.spells.push_back(o.spell);
            }
        };
        // With a free boost ready: the direct heals ChooseHeal left out only for their mana
        // (HealPlan::Option::freeOnly; user 2026-11-29). No Chain Heal jumps (no free boost).
        auto const addFreeOnly = [&](Candidate& c)
        {
            if (!freeBoost)
                return;
            for (SpellEntry const* spell : bot->m_spellListDirectHeal)
            {
                if (!HealSpells::IsSingleTargetHeal(spell) ||
                    std::find(c.spells.begin(), c.spells.end(), spell) != c.spells.end())
                    continue;
                HealUse const use = kit.CombatHealUse(spell);
                if (use != HealUse::Normal && use != HealUse::EmergencyOnly)
                    continue;
                if (!CastableIfFree(bot, c.unit, spell))
                    continue;
                HealSpells::Amount const amount = HealSpells::Estimate(me, c.unit, spell);
                if (amount.direct <= 0.0f)
                    continue;
                HealPlan::Option p;
                p.heal = amount.direct;
                if (amount.periodic > 0.0f)
                    p.heal += std::min(amount.periodic, c.target.intake * amount.periodicSec * HealSpells::HOT_INCOMING_SHARE);
                p.mana = HealSpells::ManaCost(me, spell);
                p.castSec = landSec(BotShared::CastTimes::Sec(me, spell));
                p.emergencyOnly = use == HealUse::EmergencyOnly;
                p.freeOnly = true;
                c.options.push_back(p);
                c.spells.push_back(spell);
            }
        };
        for (PartyMemberFacts const& m : world.party)
        {
            if (!m.alive || m.charmed)
                continue;
            Unit* unit = me->GetMap()->GetUnit(m.guid);
            // Full targets too: a steady healer heals before the hits (HealPlan.h); for the
            // others they only count for the rest window and are dropped below (header
            // "Steady"). As far as its heals reach (ChooseHeal checks each one's range): the 30
            // yd of the old rotations left a tank 37 yd off unhealed for 35 s while the healer
            // stood out of Unholy Aura in its real 40 yd range (rivendare-20261129-151545).
            if (!unit || !bot->IsValidHealTarget(unit, 101.0f, CombatBotBaseAI::HEAL_SEARCH_YD))
                continue;

            // Castable single-target heals; a HoT of the healer's own that is up is left out
            // (CombatBotBaseAI::ChooseHeal: not refreshed early, not put on twice).
            HealChoice choice;
            bot->ChooseHeal(unit, choice, false);
            if (choice.options.empty() && !freeBoost)
                continue;

            Candidate c;
            c.unit = unit;
            c.guid = m.guid;
            c.healthPct = m.healthPct;
            c.deathPenalty = Value::DeathPenalty(m);
            bool const offTank = !plan.doctrine.OffTankEnemyOf(m.guid).IsEmpty();
            c.last = m.isPet && !offTank;
            c.hotTarget = c.last ? HotPlan::HotTarget::Pet :
                          (offTank || m.role == ROLE_TANK) ? HotPlan::HotTarget::Tank : HotPlan::HotTarget::Member;
            c.target.health = float(unit->GetHealth());
            c.target.maxHealth = float(unit->GetMaxHealth());
            // Damage the HoTs already on it do not cover.
            float hotPerSec = 0.0f;
            for (PartyHot const& h : m.hots)
                hotPerSec += h.PerSec();
            c.target.intake = std::max(0.0f, Value::TakenDps(world, m.guid) - hotPerSec);
            c.target.burst = m.takenBurst;
            // The hits coming one by one, the HoT ticks on it between them (IncomingTimeline.h).
            IncomingTimeline::Timeline timeline = IncomingTimeline::Of(world, m);
            timeline.AddHots(m);
            {
                float const health = c.target.health + m.absorb;
                c.target.timeToDie = timeline.TimeToLose(health, false);
                c.target.worstTimeToDie = timeline.TimeToLose(health, true);
                c.target.timeToReserve = timeline.TimeToLose(std::max(0.0f, health - HealPlan::ReserveHealth(c.target)), false);
            }
            c.rawHealth = c.target.health;
            c.settled = c.hotTarget == HotPlan::HotTarget::Member && !EnemyOn(world, m.guid);
            if (c.settled)
                c.target.health = std::min(c.target.maxHealth, c.target.health + HotSurplus(world, m));
            c.target.chained = directives.IsHealChain(m.guid, now, tickMs + CHAIN_GAP_MS);
            c.full = c.rawHealth >= c.target.maxHealth;
            addOptions(c, choice, &m);
            addFreeOnly(c);
            if (c.options.empty() && c.hots.empty() && c.steadyHots.empty())
                continue;
            // The damage before each direct heal lands, by the swings (HealPlan::Option::coming).
            for (HealPlan::Option& o : c.options)
                if (o.hotSec <= 0.0f)
                    o.coming = std::max(0.0f, timeline.ExpectedLossBy(o.castSec));   // as intake: HoTs net, >= 0
            c.eat = EatOf(bot, unit, m);
            c.target.waitDeficit = HotPlan::WaitDeficit(c.eat);
            c.target.boostDeficit = BoostWait(bot, c.options, manaShort);
            c.assessment = HealPlan::Assess(c.target, healer, c.options);
            all.push_back(std::move(c));
        }
        // Allies the party protects (AllyFacts::protect, boss doc G3): healed like a member, by
        // the same need rules. Their intake is only the enemies on them now (Value::IncomingOn:
        // no measured rate, no timeline of casts, no HoTs or shields known on them), so the
        // time to die is health / intake, the worst case the same.
        for (AllyFacts const& a : world.allies)
        {
            if (!a.protect || !a.health)
                continue;
            Unit* unit = me->GetMap()->GetUnit(a.guid);
            if (!unit || !unit->IsAlive() || !bot->IsValidHealTarget(unit, 101.0f, CombatBotBaseAI::HEAL_SEARCH_YD))
                continue;
            HealChoice choice;
            bot->ChooseHeal(unit, choice, false);
            if (choice.options.empty() && !freeBoost)
                continue;

            Candidate c;
            c.unit = unit;
            c.guid = a.guid;
            c.healthPct = a.healthPct;
            c.deathPenalty = Value::DeathPenalty(a);
            c.hotTarget = HotPlan::HotTarget::Member;
            c.target.health = float(unit->GetHealth());
            c.target.maxHealth = float(unit->GetMaxHealth());
            c.rawHealth = c.target.health;
            c.target.intake = Value::IncomingOn(world, a);
            if (c.target.intake > 0.0f)
            {
                c.target.timeToDie = c.target.health / c.target.intake;
                c.target.worstTimeToDie = c.target.timeToDie;
                c.target.timeToReserve = std::max(0.0f, c.target.health - HealPlan::ReserveHealth(c.target)) / c.target.intake;
            }
            else
                c.target.timeToDie = c.target.worstTimeToDie = c.target.timeToReserve = HealPlan::NO_LIMIT;
            c.target.chained = directives.IsHealChain(a.guid, now, tickMs + CHAIN_GAP_MS);
            c.full = c.rawHealth >= c.target.maxHealth;
            addOptions(c, choice, nullptr);
            addFreeOnly(c);
            if (c.options.empty() && c.hots.empty() && c.steadyHots.empty())
                continue;
            c.target.boostDeficit = BoostWait(bot, c.options, manaShort);
            c.assessment = HealPlan::Assess(c.target, healer, c.options);
            all.push_back(std::move(c));
        }

        // Steady by facts (header "Steady", user 2026-11-29): the rest a lift + rest rhythm
        // would get between lifts is shorter than the five second rule, so it never regains
        // anything by resting: heal steadily instead (the heals start before the hits and are
        // cancelled just before landing when not needed, BotAction::preCast). Members being hit
        // count, pets that hold no enemy do not (their gap may wait).
        if (!healer.steady)
        {
            std::vector<HealPlan::RestDemand> demands;
            for (Candidate const& c : all)
            {
                HealPlan::RestDemand d;
                d.intake = c.target.intake;
                if (c.last || d.intake <= 0.0f || !HealPlan::LiftDeficit(c.target, healer, c.options, d.deficit, d.efficientHps))
                    continue;
                demands.push_back(d);
            }
            float const restSec = HealPlan::RestWindowSec(demands);
            bool const steady = restSec < HealPlan::FIVE_SECOND_RULE_SEC;
            if (Trace::On() && !demands.empty())
                Trace::Emit("healsteady", Trace::Format("rest between lifts %.1f s: %s", TraceSec(restSec),
                                                        steady ? "heal steadily" : "lift and rest"),
                            Trace::Format("{\"rest\":%.2f,\"members\":%u,\"steady\":%s}", TraceSec(restSec),
                                          uint32(demands.size()), steady ? "true" : "false"));
            if (steady)
            {
                healer.steady = true;
                for (Candidate& c : all)
                    c.assessment = HealPlan::Assess(c.target, healer, c.options);
            }
        }
        if (healer.steady)
        {
            // Priest Renew on a member that keeps losing health: a low rank (HotPlan by mana).
            for (Candidate& c : all)
                if (!c.steadyHots.empty() && c.hots.empty())
                {
                    c.hots = std::move(c.steadyHots);
                    c.hotSpells = std::move(c.steadyHotSpells);
                    c.hotsByMana = true;
                }
        }
        else
            all.erase(std::remove_if(all.begin(), all.end(), [](Candidate const& c) { return c.full; }), all.end());

        if (Trace::On())
            for (Candidate const& c : all)
                if (c.assessment.need != HealPlan::Need::None)
                    TraceCandidate(c);

        std::vector<Candidate*> candidates;
        for (Candidate& c : all)
        {
            if (c.assessment.need != HealPlan::Need::None && c.assessment.need != HealPlan::Need::Rest)
                candidates.push_back(&c);
            // A ready heal boost holds this target (its gap grows for one boosted big heal):
            // written to the decision log as a dropped order, nothing is cast.
            else if (c.assessment.boostHeld && c.Missing() > 0.0f && !kit.HealBoosts().empty())
            {
                Proposal p;
                p.kind = ProposalKind::HealOrder;
                p.tier = ProposalTier::Assigned;
                p.source = "heal";
                p.reason = "heal boost ready: held until one boosted big heal fills the gap";
                p.action.type = BotActionType::Cast;
                p.action.target = c.guid;
                p.action.spell = kit.HealBoosts().front().spell;
                p.SetValue(0.0f, 0.0f);
                out.push_back(p);
            }
        }
        std::stable_sort(candidates.begin(), candidates.end(),
                         [](Candidate const* a, Candidate const* b) { return IsMoreUrgent(*a, *b); });

        // The free self heal first, unless someone else needs an emergency heal (user 2026-11-14).
        bool const otherEmergency = std::any_of(candidates.begin(), candidates.end(), [me](Candidate const* c)
            { return c->unit != me && c->assessment.need == HealPlan::Need::Emergency; });
        if (!candidates.empty() && !heldByPull && ProposeFreeSelfHeal(bot, world, *myFacts, otherEmergency, out))
            return;

        bool const checkAggro = sCommanderMgr.IsModuleEnabled("threat");
        // A shield on a member whose casts the hits push back (the healer itself first of all):
        // next to the heal below, the arbiter takes the better order.
        if (!heldByPull)
        {
            ProposeShield(bot, world, plan, *myFacts, out);
            // A heal that brings the enemies on a stamped member here (header "Pull heal").
            ProposePullHeal(bot, world, plan, *myFacts, all, out);
        }
        // A party heal before the single-target heals, also when no single gap reached its
        // deficit yet (several small gaps together).
        if (!heldByPull && ProposePartyHeal(bot, world, healer, all, checkAggro, manaShort, landSec, out))
            return;
        for (Candidate* pc : candidates)
        {
            Candidate& c = *pc;
            bool const emergency = c.assessment.need == HealPlan::Need::Emergency;
            if (heldByPull && !emergency)
                continue;

            // Swiftmend first (instant; in an emergency before Nature's Swiftness), then the
            // healer's HoT on a lift target, then the heal.
            // A banked heal (HealPlan.h "Banked") is one direct heal checked against the mana it
            // may spend: no Swiftmend, HoT or boost on its account; it counts as resting there.
            bool const banked = c.assessment.banked;
            HotPlan::EatUse const eatUse = HotPlan::Decide(c.eat, c.RawMissing(),
                                                           banked ? HealPlan::Need::Rest : c.assessment.need);
            if (eatUse != HotPlan::EatUse::None)
            {
                ProposeEat(bot, world, c, eatUse, healer.tickSec, out);
                return;
            }
            if (!emergency && !banked && ProposeHot(bot, world, c, healer.manaWeight, out))
                return;
            // Emergencies prefer heals that do not pull, but take one that does (HealPlan::Pick).
            if (checkAggro && c.unit->GetHealthPercent() >= ThreatBehavior::HEAL_IGNORE_THREAT_PCT)
                for (size_t i = 0; i < c.options.size(); ++i)
                    c.options[i].pulls = ThreatBehavior::HealPullLoss(bot, world, c.unit, c.spells[i]) > 0.0f;

            int index = HealPlan::Pick(c.target, healer, c.assessment, c.options);

            // A ready heal boost that suits this heal: cast with the heal it waits for.
            SpellEntry const* boostSpell = nullptr;
            HealPlan::Boost boost;
            int const boosted = banked ? -1 : PickBoost(bot, c, index, manaShort, boostSpell, boost);
            if (boosted >= 0)
                index = boosted;
            if (index < 0)
            {
                if (Trace::On())
                    Trace::Emit("healorder", Trace::Format("%s: %s, no heal fits (overheal, aggro or too slow)",
                                                           c.unit->GetName(), NeedText(c.assessment.need)),
                                Trace::Format("{\"g\":\"%s\",\"s\":0}", Trace::Guid(c.guid).c_str()));
                continue;
            }

            HealPlan::Option const& o = c.options[index];
            float heal = o.heal;
            float effective = o.effective;
            float castSec = o.castSec;
            if (boostSpell)
            {
                castSec = boost.instant ? 0.0f : o.castSec;
                heal = HealPlan::BoostedHeal(o, boost);
                float const missing = std::max(0.0f, c.target.maxHealth - c.target.health);
                float const coming = boost.instant ? 0.0f : HealPlan::Coming(c.target, o);
                effective = std::min(heal, std::min(c.target.maxHealth, missing + coming));
            }
            Proposal p;
            p.kind = ProposalKind::HealOrder;
            // Urgent only when it cannot wait a global cooldown (HealPlan.h "urgent"); an
            // emergency that can is Assigned, against the shield, a dispel or a potion by value.
            bool const urgent = emergency && c.assessment.cantWait;
            p.tier = urgent ? ProposalTier::Urgent : ProposalTier::Assigned;
            p.source = "heal";
            p.reason = boostSpell ? (boost.instant ? "emergency: boost, instant big heal" : "big deficit: boost, big heal")
                       : emergency && !urgent ? "emergency heal, can wait a global cooldown"
                       : banked ? "banked heal: its mana is regenerated before the lift is due"
                                : ReasonOf(c.assessment.need);
            p.action.type = BotActionType::Cast;
            p.action.target = c.guid;
            p.action.spell = c.spells[index];
            p.action.prepSpell = boostSpell;
            p.action.prepResets = o.freeOnly;           // castable once the free boost is up
            p.action.preCast = healer.steady;           // CastWatch's snipe (header "Steady")
            p.action.pullAccepted = o.pulls;            // an emergency that had no other heal in time
            p.action.banked = banked;                   // starts no heal chain (BotDirectives::IsHealChain)
            // Benefit: the health it restores, plus the death it prevents when the target would
            // not last until the next chance to heal it. Cost: the overheal and the mana (none
            // with a free boost). A chained heal's jumps count on both sides (Option::otherHeal).
            heal += o.otherHeal;
            effective += o.otherEffective;
            float benefit = Value::Points(world, effective);
            float nextChanceSec = std::max(HealPlan::GCD_SEC, castSec) + healer.tickSec * 2.0f;
            if (healer.lockoutStartSec >= 0.0f)     // the last heal before the healer's lockout
                nextChanceSec = std::max(nextChanceSec, healer.NextChanceSec(castSec));
            if (emergency && c.assessment.timeToDie < nextChanceSec)
                benefit += c.deathPenalty;
            // No mana cost in the score for a free boost or a banked heal (it comes back anyway).
            SetHealValue(p, world, myFacts, benefit, heal - effective,
                         (boostSpell && boost.free) || banked ? 0.0f : o.mana);
            TraceOrder(c.unit, p, heal, effective, castSec);
            out.push_back(p);
            return;
        }

        // No lift this tick: a free Swiftmend or a HoT on whoever takes the most damage.
        if (heldByPull)
            return;
        std::vector<Candidate*> others;
        for (Candidate& c : all)
            others.push_back(&c);
        std::stable_sort(others.begin(), others.end(),
                         [](Candidate const* a, Candidate const* b)
                         {
                             // Pets after the players (Candidate::last), then most damage taken.
                             if (a->last != b->last)
                                 return !a->last;
                             return a->target.intake > b->target.intake;
                         });
        for (Candidate* pc : others)
        {
            HotPlan::EatUse const eatUse = HotPlan::Decide(pc->eat, pc->RawMissing(), pc->assessment.need);
            if (eatUse != HotPlan::EatUse::None)
            {
                ProposeEat(bot, world, *pc, eatUse, healer.tickSec, out);
                return;
            }
            if (ProposeHot(bot, world, *pc, healer.manaWeight, out))
                return;
        }
    }
}
