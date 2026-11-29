#include "Commander/Behaviors/Movement/EscapeBehavior.h"
#include "Commander/Classes/ClassKit.h"
#include "Commander/Behaviors/Movement/FleePoint.h"
#include "Commander/Behaviors/Movement/RunToTank.h"
#include "Commander/Perception/Spatial/SafeRoute.h"
#include "Commander/Perception/Tanks.h"
#include "Commander/Perception/Values/ValueModel.h"
#include "Commander/BotDirectives.h"
#include "Commander/Coordination/TeamPlan.h"
#include "Commander/Perception/Forecast/ThreatView.h"
#include "Commander/Perception/Values/ControlValue.h"
#include "Commander/Perception/Forecast/FightLoad.h"
#include "Commander/Perception/Values/ManaWorth.h"
#include "DamageSpells.h"
#include "TeamBotAI.h"
#include "SpellAuras.h"
#include "SpellMgr.h"
#include "DBCStores.h"
#include "Map.h"
#include "SpellEntry.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace Commander
{
    namespace
    {
        using EB = EscapeBehavior;
        using SafeRoute::Distance2d;

        struct Chaser
        {
            EnemyFacts const* facts;
            Unit* unit;
            bool rooted;
        };

        // Spells that stop a chaser where it stands come from the class kit
        // (ClassKit::HoldSpells); what they do (root / stun, area or single target, duration,
        // breaks on damage) is read from the spell data in HoldSec / ProposeHold.

        // Seconds `spell` keeps an enemy from reaching the bot: a stun for its duration, a root
        // (or control that ends on the next hit) at most ROOT_HOLD_SEC: other members' damage and
        // area spells break it. 0 = not a root / stun (fear, slow: not used, a feared enemy runs
        // into the next pack).
        float HoldSec(SpellEntry const* spell)
        {
            bool root = false, stun = false;
            for (uint32 i = 0; i < MAX_SPELL_EFFECTS; ++i)
            {
                if (spell->Effect[i] != SPELL_EFFECT_APPLY_AURA)
                    continue;
                root = root || spell->EffectApplyAuraName[i] == SPELL_AURA_MOD_ROOT;
                stun = stun || spell->EffectApplyAuraName[i] == SPELL_AURA_MOD_STUN;
            }
            float const sec = std::max(0, spell->GetDuration()) / 1000.0f;
            if (stun && !spell->HasAuraInterruptFlag(AURA_INTERRUPT_DAMAGE_CANCELS))
                return sec;
            if (root || stun)
                return std::min(sec, EB::ROOT_HOLD_SEC);
            return 0.0f;
        }

        float SpellRadius(SpellEntry const* spell)
        {
            float radius = 0.0f;
            for (uint32 i = 0; i < MAX_SPELL_EFFECTS; ++i)
                if (SpellRadiusEntry const* r = sSpellRadiusStore.LookupEntry(spell->EffectRadiusIndex[i]))
                    radius = std::max(radius, r->Radius);
            return radius;
        }

        // Health the bot's paid-up shields will still take: Power Word: Shield, Ice Barrier.
        // Hits they absorb cost nothing more: no health and no spell pushback (Unit::DealDamage
        // delays a cast only for damage that got through).
        float FreeAbsorb(TeamBotAI const* bot)
        {
            float absorb = 0.0f;
            for (Aura const* aura : bot->me->GetAurasByType(SPELL_AURA_SCHOOL_ABSORB))
                absorb += std::max(0.0f, aura->GetModifier()->m_amount);
            return absorb;
        }

        // FreeAbsorb plus Mana Shield as far as the mana lasts (it costs mana per point, so it
        // counts for surviving, not as free).
        float ActiveAbsorb(TeamBotAI const* bot)
        {
            Player* me = bot->me;
            float absorb = FreeAbsorb(bot);
            for (Aura const* aura : me->GetAurasByType(SPELL_AURA_MANA_SHIELD))
            {
                float amount = std::max(0.0f, aura->GetModifier()->m_amount);
                if (float const perPoint = aura->GetSpellProto()->EffectMultipleValue[aura->GetEffIndex()])
                    amount = std::min(amount, float(me->GetPower(POWER_MANA)) / perPoint);
                absorb += amount;
            }
            return absorb;
        }

        // The class kit shield (ClassKit::ReactiveShields) castable now that absorbs most,
        // `amountOut` capped by the mana for a mana-paid one (Mana Shield). Null = none.
        SpellEntry const* BestCastableShield(TeamBotAI const* bot, float& amountOut)
        {
            Player* me = bot->me;
            SpellEntry const* best = nullptr;
            amountOut = 0.0f;
            for (SpellEntry const* shield : bot->Kit().ReactiveShields())
            {
                if (!shield || !bot->CanTryToCastSpell(me, shield))
                    continue;
                float amount = float(std::max(0, shield->CalculateSimpleValue(EFFECT_INDEX_0)));
                if (float const perPoint = shield->EffectMultipleValue[EFFECT_INDEX_0])
                    amount = std::min(amount, float(me->GetPower(POWER_MANA)) / perPoint);
                if (amount > amountOut)
                {
                    best = shield;
                    amountOut = amount;
                }
            }
            return best;
        }

        Proposal MakeProposal(ProposalTier tier, char const* reason)
        {
            Proposal p;
            p.tier = tier;
            p.source = "escape";
            p.reason = reason;
            return p;
        }

        // Step 0b (review 2026-11-26): a shield with no mana per absorbed point (Ice Barrier)
        // while enemies hit the bot, melee or ranged, dangerous or not, when the hits it takes
        // before they die (HORIZON_SEC at most) are worth more than its mana and GCD. Before,
        // the mage rotation cast Ice Barrier whenever anything attacked it, unvalued.
        bool ProposeFreeShield(TeamBotAI const* bot, WorldModel const& world, PartyMemberFacts const& self, Proposal& p)
        {
            if (FreeAbsorb(bot) > 0.0f)
                return false;
            // (TakenDps: melee predicted, spells as measured; Ice Barrier takes every school)
            float const incoming = Value::TakenDps(world, self.guid);
            if (incoming <= 0.0f)
                return false;
            float horizon = 0.0f;
            for (EnemyFacts const& e : world.enemies)
                if (e.acting && !e.crowdControlled && e.victim == self.guid)
                    horizon = std::max(horizon, Value::EnemyTimeToDie(world, e));
            horizon = std::min(horizon, EB::HORIZON_SEC);
            if (horizon <= 0.0f)
                return false;

            Player* me = bot->me;
            SpellEntry const* best = nullptr;
            float bestTaken = 0.0f;
            for (SpellEntry const* shield : bot->Kit().ReactiveShields())
            {
                if (!shield || shield->EffectMultipleValue[EFFECT_INDEX_0] || !bot->CanTryToCastSpell(me, shield))
                    continue;
                float const amount = float(std::max(0, shield->CalculateSimpleValue(EFFECT_INDEX_0)));
                float const taken = std::min(amount, incoming * horizon);
                if (taken > bestTaken)
                {
                    best = shield;
                    bestTaken = taken;
                }
            }
            if (!best)
                return false;
            float const mana = DamageSpells::ManaCost(me, best);
            float const cost = Value::LostAction(world, self, Value::GCD_SEC) +
                               (mana > 0.0f ? ManaWorth::Points(world, self, mana) : 0.0f);
            float const benefit = Value::Points(world, bestTaken);
            if (benefit <= cost)
                return false;
            p = MakeProposal(ProposalTier::Assigned, "hit: free shield up");
            p.action.type = BotActionType::Cast;
            p.action.spell = best;
            p.SetValue(benefit, cost);
            return true;
        }

        void SetMove(Proposal& p, Position3 const& to, float walkSec)
        {
            p.action.type = BotActionType::MoveTo;
            p.action.x = to.x;
            p.action.y = to.y;
            p.action.z = to.z;
            p.action.holdMs = uint32(walkSec * 1000.0f) + EB::HOLD_EXTRA_MS;
        }

        // Hits and harassment saved while the chasers in `chasers` cannot reach the bot for `seconds`.
        float SavedWhileAway(WorldModel const& world, std::vector<Chaser> const& chasers,
                             PartyMemberFacts const& self, float seconds)
        {
            float saved = 0.0f;
            for (Chaser const& c : chasers)
                saved += Value::HitLoss(world, *c.facts, self, seconds) + Value::HarassLoss(world, *c.facts, self, seconds);
            return saved;
        }

        // Cast `spell` (HoldSpells) on the chasers it can hold: an area around the bot (Frost
        // Nova) takes every free chaser in its radius, a single target spell the one it saves
        // most on. False = not castable / nobody to hold.
        bool ProposeHold(TeamBotAI const* bot, WorldModel const& world, PartyMemberFacts const& self,
                         std::vector<Chaser> const& chasers, SpellEntry const* spell, Proposal& p)
        {
            if (!spell)
                return false;
            float const hold = HoldSec(spell);
            if (hold <= 0.0f)
                return false;
            Player* me = bot->me;
            float const castSec = std::max(Value::GCD_SEC, spell->GetCastTime(me) / 1000.0f);
            float const cost = Value::LostAction(world, self, castSec);

            std::vector<Chaser> held;
            ObjectGuid target;
            if (spell->rangeIndex == SPELL_RANGE_IDX_SELF_ONLY)
            {
                if (!bot->CanTryToCastSpell(me, spell))
                    return false;
                float const radius = SpellRadius(spell);
                // An immune chaser (a root-immune boss) keeps hitting: not held.
                for (Chaser const& c : chasers)
                    if (!c.rooted && me->IsWithinDistInMap(c.unit, radius) && ControlValue::Holds(spell, c.facts->entry))
                        held.push_back(c);
            }
            else
            {
                float best = 0.0f;
                for (Chaser const& c : chasers)
                {
                    if (c.rooted || !ControlValue::Holds(spell, c.facts->entry) || !bot->CanTryToCastSpell(c.unit, spell) ||
                        (spell->TargetCreatureType && !(c.unit->GetCreatureTypeMask() & spell->TargetCreatureType)))
                        continue;
                    float const saved = SavedWhileAway(world, { c }, self, hold);
                    if (held.empty() || saved > best)
                    {
                        held = { c };
                        best = saved;
                        target = c.facts->guid;
                    }
                }
            }
            if (held.empty())
                return false;

            p = MakeProposal(ProposalTier::Urgent, "dangerous hits: root / stun them");
            p.action.type = BotActionType::Cast;
            p.action.target = target;
            p.action.spell = spell;
            p.SetValue(SavedWhileAway(world, held, self, hold), cost);
            return true;
        }

        // A fear from its ClassKit::Controls, valued by ControlValue (user, 2026-11-07: a priest
        // saving itself when everything runs at it counts; fear's add risk and scatter are in
        // the worth): an area one around the bot (Psychic Scream, Howl of Terror), or a single
        // target one on a chaser (Death Coil, since 2026-11-26: before, the warlock rotation
        // cast it on any victim in melee reach or casting). A chaser the doctrine keeps from
        // fear (STAMP_NO_MEZ; a swarm, a self-destruct) is not taken by a single target fear.
        // The fear does not change threat: they come back to the bot, the worth only counts
        // what happens until the tank would have them (ControlValue::TAKEOVER_SEC).
        bool ProposeFear(TeamBotAI const* bot, WorldModel const& world, TeamPlan const& plan, PartyMemberFacts const& self,
                         std::vector<Chaser> const& chasers, Proposal& p)
        {
            FightLoad::Input fight;
            bool haveFight = false;
            bool found = false;
            auto consider = [&](ControlAbility const& a, SpellEntry const* spell, Unit* target,
                                std::vector<EnemyFacts const*> const& targets)
            {
                if (targets.empty())
                    return true;
                if (!haveFight && !(haveFight = FightLoad::FromWorld(world, fight)))
                    return false;
                ControlValue::Worth const w = ControlValue::Of(world, fight, self, a, targets);
                if (found && w.Net() <= p.score)
                    return true;
                p = MakeProposal(ProposalTier::Urgent, "dangerous hits: fear them off");
                p.action.type = BotActionType::Cast;
                p.action.spell = spell;
                if (target)
                    p.action.target = target->GetObjectGuid();
                p.SetValue(w.Benefit(), w.Cost());
                found = true;
                return true;
            };
            for (ControlAbility const& a : self.controls)
            {
                if (!a.ready || !a.fear)
                    continue;
                SpellEntry const* spell = sSpellMgr.GetSpellEntry(a.spellId);
                if (!spell)
                    continue;
                if (a.radius > 0.0f)
                {
                    if (spell->rangeIndex != SPELL_RANGE_IDX_SELF_ONLY || !bot->CanTryToCastSpell(bot->me, spell))
                        continue;
                    if (!consider(a, spell, nullptr, ControlValue::Targets(world, self, a, nullptr)))
                        return false;
                    continue;
                }
                for (Chaser const& c : chasers)
                {
                    if (c.rooted || plan.doctrine.Has(c.facts->guid, STAMP_NO_MEZ | STAMP_SWARM | STAMP_SELF_DESTRUCT) ||
                        (a.creatureTypeMask && !(c.unit->GetCreatureTypeMask() & a.creatureTypeMask)) ||
                        !bot->CanTryToCastSpell(c.unit, spell))
                        continue;
                    if (!consider(a, spell, c.unit, ControlValue::Targets(world, self, a, c.facts)))
                        return false;
                }
            }
            return found;
        }
    }

    bool EscapeBehavior::AppliesTo(TeamBotAI const* bot) const
    {
        return bot->GetRole() == ROLE_HEALER || bot->GetRole() == ROLE_RANGE_DPS;
    }

    void EscapeBehavior::Propose(TeamBotAI const* bot, WorldModel const& world,
                                 TeamPlan const& plan, std::vector<Proposal>& out) const
    {
        // The retreat owns movement (Override tier); the pull owns it while the tank goes out
        // and brings the pack back.
        if (plan.retreat.active)
            return;
        if (plan.pull.phase == PullPhase::Approach || plan.pull.phase == PullPhase::Return)
            return;

        Player* me = bot->me;
        if (!me->IsInCombat() || me->HasUnitState(UNIT_STATE_ROOT))
            return;
        PartyMemberFacts const* self = world.FindMember(me->GetObjectGuid());
        if (!self || !self->CanAct())
            return;

        // 0b. Hit at all: a free shield when worth it (the urgent steps below still come).
        {
            Proposal shield;
            if (ProposeFreeShield(bot, world, *self, shield))
                out.push_back(shield);
        }

        Map* map = me->GetMap();
        Position3 here;
        here.x = me->GetPositionX();
        here.y = me->GetPositionY();
        here.z = me->GetPositionZ();

        std::vector<Chaser> chasers;
        for (EnemyFacts const& e : world.enemies)
        {
            if (!e.acting || e.crowdControlled || !e.meleeEnabled || e.victim != self->guid)
                continue;
            if (Distance2d(here, e.pos) - e.boundingRadius > TRIGGER_GAP)
                continue;
            // The tank taunts it before it gets here, after this bot's hits (a waiting taunt,
            // RescueAssigner::TauntWaitSec): keep casting, running would end the casts it copies.
            if (RescueDuty const* r = plan.FindRescueOf(e.guid))
                if (r->way == RescueWay::Taunt && r->waitUntilMs && r->victim == self->guid)
                    continue;
            Unit* unit = map->GetUnit(e.guid);
            if (!unit || !unit->IsAlive())
                continue;
            chasers.push_back({ &e, unit, unit->HasUnitState(UNIT_STATE_ROOT) });
        }
        // Nobody chases any more (the tank took it): no reason to keep running.
        if (chasers.empty())
        {
            RunToTank::ProposeStop(bot, "escape", "nobody chasing any more, stop", out);
            return;
        }

        // A MoveTo (this module's or another's) is under way: keep walking (a cast-time spell
        // of the rotation would stop it).
        if (bot->IsMovementHeld() && me->IsMoving())
        {
            Proposal hold = MakeProposal(ProposalTier::Assigned, "running away, keep running");
            hold.score = 0.0f;
            hold.action.type = BotActionType::KeepWalking;
            out.push_back(hold);
            return;
        }

        // Danger: the bot dies (health + active shields) before the chasers do, and within
        // DANGER_SEC. Two weak bugs that die in a few seconds are not dangerous: stay, fight.
        float const incoming = Value::IncomingOn(world, self->guid);
        float killSec = 0.0f;
        for (Chaser const& c : chasers)
            killSec = std::max(killSec, Value::EnemyTimeToDie(world, *c.facts));
        float const absorb = ActiveAbsorb(bot);
        float const surviveSec = incoming > 0.0f ? (float(self->health) + absorb) / incoming : ThreatView::NO_LIMIT;
        bool const dangerous = surviveSec < DANGER_SEC && surviveSec < killSec;
        bool const allHeld = std::all_of(chasers.begin(), chasers.end(), [](Chaser const& c) { return c.rooted; });
        // Seconds of the hits the free shields still take (Ice Barrier, Power Word: Shield):
        // no damage and no pushback until then, so getting away saves only what comes after
        // (strat-20261102-205906: the mage under Ice Barrier ran from a Skeletal Guardian
        // hitting for ~50 and took 0 damage the whole fight).
        float const absorbedSec = incoming > 0.0f ? FreeAbsorb(bot) / incoming : 0.0f;

        // 0. Dangerous and nothing absorbs: the class's shield first (instant). Mana Shield
        // costs 2 mana per point absorbed, so the rotation never casts it by itself
        // (user, 2026-11-01: only when it is really dangerous); next tick the danger is judged
        // again with the shield up. Benefit: the hits it takes within DANGER_SEC.
        if (dangerous && absorb <= 0.0f)
        {
            float amount = 0.0f;
            if (SpellEntry const* shield = BestCastableShield(bot, amount))
            {
                Proposal p = MakeProposal(ProposalTier::Urgent, "dangerous hits: shield up");
                p.action.type = BotActionType::Cast;
                p.action.spell = shield;
                // The mana it costs: the cast, and for Mana Shield the mana per point it takes
                // (a mage at 974 mana shielded and was dry two seconds later, strat-20261108-141921).
                float const taken = std::min(amount, incoming * DANGER_SEC);
                float mana = DamageSpells::ManaCost(me, shield);
                if (float const perPoint = shield->EffectMultipleValue[EFFECT_INDEX_0])
                    mana += taken * perPoint;
                p.SetValue(Value::Points(world, taken),
                           Value::LostAction(world, *self, Value::GCD_SEC) +
                           (mana > 0.0f ? ManaWorth::Points(world, *self, mana) : 0.0f));
                out.push_back(p);
                return;
            }
        }

        // The area caster keeps its own room (AreaRoomBehavior: when to Frost Nova, then away
        // or to the tank; doc .kiro/docs/2026-11-12-mage-hold.md 3.3.1, 3.4).
        if (plan.area.KeepsRoom(self->guid))
            return;

        // 1. Hold them first when the hits are dangerous: the best of the class's roots / stuns,
        // or a fear (Psychic Scream around the bot, Death Coil on a chaser) valued like the
        // brain's controls.
        if (dangerous && !allHeld)
        {
            Proposal best;
            bool found = false;
            for (SpellEntry const* spell : bot->Kit().HoldSpells())
            {
                Proposal p;
                if (ProposeHold(bot, world, *self, chasers, spell, p) && (!found || p.score > best.score))
                {
                    best = p;
                    found = true;
                }
            }
            Proposal fear;
            if (ProposeFear(bot, world, plan, *self, chasers, fear) && fear.score > 0.0f && (!found || fear.score > best.score))
            {
                best = fear;
                found = true;
            }
            if (found)
            {
                out.push_back(best);
                return;
            }
        }

        float const speed = std::max(1.0f, me->GetSpeed(MOVE_RUN));
        ProposalTier const tier = dangerous ? ProposalTier::Urgent : ProposalTier::Assigned;

        // 2. Run to the tank: it takes the enemy over there (RunToTank.h).
        std::vector<PartyMemberFacts const*> const tanks = Tanks::Alive(world);
        if (std::any_of(tanks.begin(), tanks.end(),
                        [&](PartyMemberFacts const* t) { return t->guid != self->guid && t->CanAct(); }))
        {
            std::vector<EnemyFacts const*> facts;
            for (Chaser const& c : chasers)
                facts.push_back(c.facts);
            RunToTank::Propose(bot, world, *self, facts, chasers.front().unit, absorbedSec, tier, "escape", out);
            return;
        }

        // 3. Nobody to take it: only get away while it is rooted (the old Nova-and-run).
        if (!allHeld)
            return;
        Position3 to;
        if (!FleePoint::Find(me, chasers.front().unit, &world, to.x, to.y, to.z))
            return;
        float const walkSec = Distance2d(here, to) * PATH_FACTOR / speed;
        Proposal p = MakeProposal(tier, "enemies rooted, no tank: run to a safe spot");
        SetMove(p, to, walkSec);
        p.SetValue(SavedWhileAway(world, chasers, *self, std::max(0.0f, ROOT_HOLD_SEC - absorbedSec)),
                   Value::LostAction(world, *self, walkSec));
        out.push_back(p);
    }
}
