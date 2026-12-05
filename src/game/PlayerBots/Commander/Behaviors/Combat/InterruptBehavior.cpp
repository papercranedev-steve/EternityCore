#include "Commander/Behaviors/Combat/InterruptBehavior.h"
#include "Commander/Classes/ClassKit.h"
#include "Commander/Coordination/TeamPlan.h"
#include "Commander/Perception/WorldModel.h"
#include "Commander/Perception/Profiles/SpellTags.h"
#include "Commander/Perception/Values/CastValue.h"
#include "TeamBotAI.h"
#include "Map.h"
#include "Spell.h"
#include "SpellMgr.h"
#include <algorithm>
#include <cmath>

namespace Commander
{
    namespace
    {
        struct LiveCast
        {
            SpellEntry const* spell = nullptr;
            ObjectGuid target;
            float progress = 0.0f;
            uint32 remainingMs = 0;
            uint32 totalMs = 0;
        };

        // Live check on the map thread: the plan can be up to one perception interval old.
        bool IsCastingInterruptible(Unit const* enemy, LiveCast& out)
        {
            Spell const* spell = enemy->GetCurrentSpell(CURRENT_GENERIC_SPELL);
            bool channeled = false;
            if (!spell || spell->getState() == SPELL_STATE_FINISHED)
            {
                spell = enemy->GetCurrentSpell(CURRENT_CHANNELED_SPELL);
                channeled = true;
            }
            if (!spell || spell->getState() == SPELL_STATE_FINISHED)
                return false;
            if (!SpellTags::IsInterruptible(spell->m_spellInfo, channeled, spell->GetCastTime()))
                return false;

            int32 const total = channeled ? spell->m_spellInfo->GetDuration() : spell->GetCastTime();
            out.progress = total > 0 ? 1.0f - float(spell->GetCastedTime()) / float(total) : 0.0f;
            out.remainingMs = uint32(spell->GetCastedTime());     // m_timer counts down to 0
            out.totalMs = uint32(std::max(0, total));
            out.spell = spell->m_spellInfo;
            out.target = spell->m_targets.getUnitTargetGuid();
            return true;
        }

        // The perceived facts of the enemy with its live cast filled in, so benefit, lockout
        // and cooldown cost all see the cast that is running now.
        EnemyFacts LiveFacts(EnemyFacts const& facts, LiveCast const& cast)
        {
            EnemyFacts e = facts;
            e.castingSpellId = cast.spell->Id;
            e.castTarget = cast.target;
            e.castInterruptible = true;
            e.castRemainingMs = cast.remainingMs;
            e.castTotalMs = cast.totalMs;
            return e;
        }

        // The plan judged this live cast with the team's cooldown budget (DutyReserve): only the
        // action is left to pay. A duty planned before the cast started (castingNow false, the
        // plan is up to one refresh old) still pays the cooldown as if nobody else could kick.
        float CostOf(WorldModel const& world, PartyMemberFacts const& me, InterruptAbility const& a,
                     EnemyFacts const& live, CastValue const& value, InterruptDuty const& duty)
        {
            return duty.castingNow ? CastValues::InterruptActionCost(world, me, a, live)
                                   : CastValues::InterruptCost(world, me, a, live, value);
        }

        // Can act (not asleep / stunned / charmed), not busy, and has a ready ability that
        // stops this enemy (not immune).
        bool HasReadyInterrupt(PartyMemberFacts const* m, EnemyFacts const& enemy)
        {
            if (!m || !m->CanAct() || m->casting)
                return false;
            return std::any_of(m->interrupts.begin(), m->interrupts.end(),
                [&enemy](InterruptAbility const& a) { return a.ready && CastValues::CanStop(a, enemy); });
        }

        // The ready ranged ability (beyond MELEE_ABILITY_RANGE) with the longest range that stops
        // `enemy`, or null.
        InterruptAbility const* LongestReady(std::vector<InterruptAbility> const& abilities, EnemyFacts const& enemy)
        {
            InterruptAbility const* best = nullptr;
            for (InterruptAbility const& a : abilities)
                if (a.ready && a.maxRange > InterruptBehavior::MELEE_ABILITY_RANGE && CastValues::CanStop(a, enemy) &&
                    (!best || a.maxRange > best->maxRange))
                    best = &a;
            return best;
        }

        // `me` out of `range` of `enemy` (edge to edge, Unit::GetDistance2d): the point on the
        // straight line to it STEP_MARGIN_YD inside the range, on the ground. False when in range.
        bool StepInto(Player* me, Unit const* enemy, float range, Position3& to, float& walkYd)
        {
            float const out = me->GetDistance2d(enemy) - (range - InterruptBehavior::STEP_MARGIN_YD);
            if (out <= 0.0f)
                return false;
            float const dx = me->GetPositionX() - enemy->GetPositionX();
            float const dy = me->GetPositionY() - enemy->GetPositionY();
            float const centre = std::sqrt(dx * dx + dy * dy);
            if (centre <= out)
                return false;
            float const keep = (centre - out) / centre;     // share of the line left from the enemy
            to.x = enemy->GetPositionX() + dx * keep;
            to.y = enemy->GetPositionY() + dy * keep;
            to.z = enemy->GetPositionZ() + (me->GetPositionZ() - enemy->GetPositionZ()) * keep;
            float const ground = me->GetMap()->GetHeight(to.x, to.y, to.z + 2.0f);
            if (ground > INVALID_HEIGHT)
                to.z = ground;
            walkYd = out;
            return true;
        }

        // The same, counting a member busy casting as able: it stops its own cast for this
        // (CastBreak) when it is the one that has to.
        bool HasReadyInterruptOnceFree(PartyMemberFacts const* m, EnemyFacts const& enemy)
        {
            if (!m || !m->CanAct())
                return false;
            return std::any_of(m->interrupts.begin(), m->interrupts.end(),
                [&enemy](InterruptAbility const& a) { return a.ready && CastValues::CanStop(a, enemy); });
        }
    }

    bool InterruptBehavior::AppliesTo(TeamBotAI const* bot) const
    {
        // A learned interrupt of the class kit (a priest without Silence has none).
        std::vector<SpellEntry const*> const spells = bot->Kit().Interrupts();
        return std::any_of(spells.begin(), spells.end(), [](SpellEntry const* s) { return s != nullptr; });
    }

    void InterruptBehavior::Propose(TeamBotAI const* bot, WorldModel const& world,
                                    TeamPlan const& plan, std::vector<Proposal>& out) const
    {
        Player* me = bot->me;
        ObjectGuid const self = me->GetObjectGuid();
        PartyMemberFacts const* myFacts = world.FindMember(self);
        if (!myFacts || !myFacts->CanAct())
            return;

        std::vector<Proposal> made;
        for (InterruptDuty const& duty : plan.interrupts)
        {
            bool const isPrimary = duty.primary == self;
            bool const isBackup = duty.backup == self;
            if (!isPrimary && !isBackup)
                continue;

            Unit* enemy = me->GetMap()->GetUnit(duty.enemy);
            EnemyFacts const* facts = world.FindEnemy(duty.enemy);
            if (!enemy || !enemy->IsAlive() || !facts)
                continue;

            LiveCast cast;
            if (!IsCastingInterruptible(enemy, cast))
                continue;
            EnemyFacts const live = LiveFacts(*facts, cast);

            if (!isPrimary)
            {
                // Primary asleep, stunned, gone, without a usable ability, or its cast keeps
                // failing (out of reach, no sight): act at once.
                PartyMemberFacts const* primary = world.FindMember(duty.primary);
                bool const primaryUnable = duty.primary.IsEmpty() || !HasReadyInterrupt(primary, live) ||
                                           primary->IsFailingCast(duty.primarySpellId, duty.enemy);
                if (!primaryUnable && cast.progress < BACKUP_AFTER_PROGRESS)
                    continue;
            }

            // Net of what the enemy does instead (CastValues::StopBenefit, as the plan valued it).
            // Worth nothing itself (the lured caster's main ranged spell, a cast it simply
            // replaces), the school lockout may still pay: the proposals' value - cost decides.
            CastValue const value = CastValues::StopBenefit(world, live, duty.worthlessSpellId);
            // Urgent (before a heal that is not an emergency one scoring higher): the cast kills,
            // or drains mana a healer needs for this fight (CastValue::manaCritical).
            ProposalTier const tier = value.lethal || value.manaCritical ? ProposalTier::Urgent : ProposalTier::Assigned;
            char const* const why = value.manaCritical ? (isPrimary ? "primary: healer mana" : "backup: healer mana")
                                                        : (isPrimary ? "primary" : "backup");

            // Every ready ability, assigned one first, then cheaper cooldowns: the arbiter tries
            // them in order of benefit - cost if one fails (out of range, immune, wrong form).
            std::vector<InterruptAbility> abilities = myFacts->interrupts;
            uint32 const assigned = isPrimary ? duty.primarySpellId : duty.backupSpellId;
            std::stable_sort(abilities.begin(), abilities.end(), [assigned](InterruptAbility const& a, InterruptAbility const& b)
            {
                if ((a.spellId == assigned) != (b.spellId == assigned))
                    return a.spellId == assigned;
                return a.cooldownMs < b.cooldownMs;
            });

            float preference = 0.0f;    // tie-break inside equal values: assigned first
            bool anyMelee = false;
            for (InterruptAbility const& a : abilities)
            {
                if (!a.ready || !CastValues::CanStop(a, live))
                    continue;
                SpellEntry const* spell = sSpellMgr.GetSpellEntry(a.spellId);
                if (!spell)
                    continue;
                anyMelee = anyMelee || a.maxRange <= MELEE_ABILITY_RANGE;

                Proposal p;
                p.tier = tier;
                p.source = "interrupt";
                p.reason = why;
                p.action.type = BotActionType::Cast;
                p.action.target = duty.enemy;
                p.action.spell = spell;
                // The school lockout is part of what this ability buys (Counterspell 10 s > Kick 5 s).
                p.SetValue(value.points + CastValues::LockoutBenefit(world, live, a, value.spellId, duty.worthlessSpellId),
                           CostOf(world, *myFacts, a, live, value, duty) + preference);
                made.push_back(p);
                preference += 0.01f;
            }

            // Melee primary not in reach: go to the caster (original chase logic moves us).
            if (isPrimary && anyMelee && bot->GetRole() != ROLE_TANK && me->GetVictim() != enemy &&
                !me->CanReachWithMeleeAutoAttack(enemy))
            {
                InterruptAbility const* melee = nullptr;
                for (InterruptAbility const& a : abilities)
                    if (a.ready && a.maxRange <= MELEE_ABILITY_RANGE && CastValues::CanStop(a, live) &&
                        (!melee || a.cooldownMs < melee->cooldownMs))
                        melee = &a;
                Proposal p;
                p.tier = tier;
                p.source = "interrupt";
                p.reason = "go to caster";
                p.action.type = BotActionType::Attack;
                p.action.target = duty.enemy;
                // Walking in is part of InterruptCost; a little extra so a ranged option wins ties.
                float const benefit = value.points +
                    (melee ? CastValues::LockoutBenefit(world, live, *melee, value.spellId, duty.worthlessSpellId) : 0.0f);
                p.SetValue(benefit, (melee ? CostOf(world, *myFacts, *melee, live, value, duty) : benefit) + 0.05f);
                made.push_back(p);
            }

            // Ranged primary out of range (user 2026-11-30): step in, the assigner made it
            // primary only when the walk ends before the cast does.
            if (isPrimary && !anyMelee && bot->GetRole() != ROLE_TANK && !me->HasUnitState(UNIT_STATE_ROOT))
                if (InterruptAbility const* ranged = LongestReady(abilities, live))
                {
                    Position3 to;
                    float walkYd = 0.0f;
                    if (StepInto(me, enemy, ranged->maxRange, to, walkYd))
                    {
                        Proposal p;
                        p.tier = tier;
                        p.source = "interrupt";
                        p.reason = "step into range of the caster";
                        p.action.type = BotActionType::MoveTo;
                        p.action.x = to.x;
                        p.action.y = to.y;
                        p.action.z = to.z;
                        p.action.holdMs = uint32(walkYd / CastValues::RUN_YARDS_PER_SEC * 1000.0f) + STEP_HOLD_EXTRA_MS;
                        // After the cast proposals (they fail out of range), as "go to caster".
                        p.SetValue(value.points + CastValues::LockoutBenefit(world, live, *ranged, value.spellId, duty.worthlessSpellId),
                                   CostOf(world, *myFacts, *ranged, live, value, duty) + 0.05f);
                        made.push_back(p);
                    }
                }
        }

        out.insert(out.end(), made.begin(), made.end());
    }

    bool InterruptBehavior::WantsTickNow(TeamBotAI const* bot, WorldModel const& /*world*/, TeamPlan const& plan) const
    {
        ObjectGuid const self = bot->me->GetObjectGuid();
        return std::any_of(plan.interrupts.begin(), plan.interrupts.end(), [self](InterruptDuty const& d)
        {
            return d.castingNow && (d.primary == self || d.backup == self);
        });
    }

    float InterruptBehavior::CastBreakBenefit(TeamBotAI const* bot, WorldModel const& world, TeamPlan const& plan,
                                              uint32 castLeftMs, char const*& reason) const
    {
        Player* me = bot->me;
        ObjectGuid const self = me->GetObjectGuid();
        PartyMemberFacts const* myFacts = world.FindMember(self);
        if (!myFacts || !myFacts->CanAct())
            return 0.0f;

        float best = 0.0f;
        for (InterruptDuty const& duty : plan.interrupts)
        {
            bool const isPrimary = duty.primary == self;
            bool const isBackup = duty.backup == self;
            if (!isPrimary && !isBackup)
                continue;

            Unit* enemy = me->GetMap()->GetUnit(duty.enemy);
            EnemyFacts const* facts = world.FindEnemy(duty.enemy);
            if (!enemy || !enemy->IsAlive() || !facts)
                continue;
            LiveCast cast;
            if (!IsCastingInterruptible(enemy, cast))
                continue;
            // Still in time once the own cast has ended.
            if (cast.remainingMs > castLeftMs + CAST_BREAK_SLACK_MS)
                continue;
            EnemyFacts const live = LiveFacts(*facts, cast);

            // One of the two stops its cast, not both: a free backup acts for a busy primary
            // (Propose), and a busy backup leaves it to a primary that can act.
            if (isPrimary)
            {
                if (!duty.backup.IsEmpty() && duty.backup != self && HasReadyInterrupt(world.FindMember(duty.backup), live))
                    continue;
            }
            else if (!duty.primary.IsEmpty() && duty.primary != self &&
                     HasReadyInterruptOnceFree(world.FindMember(duty.primary), live))
                continue;

            CastValue const value = CastValues::StopBenefit(world, live, duty.worthlessSpellId);
            for (InterruptAbility const& a : myFacts->interrupts)
            {
                if (!a.ready || !CastValues::CanStop(a, live))
                    continue;
                SpellEntry const* spell = sSpellMgr.GetSpellEntry(a.spellId);
                // Usable right after the stop: a GCD still running would waste it.
                if (!spell || !me->IsSpellReady(spell) || me->HasGCD(spell))
                    continue;
                float const net = value.points + CastValues::LockoutBenefit(world, live, a, value.spellId, duty.worthlessSpellId) -
                                  CostOf(world, *myFacts, a, live, value, duty);
                best = std::max(best, net);
            }
        }
        if (best > 0.0f)
            reason = "assigned interrupt: the enemy cast ends before mine";
        return best;
    }
}
