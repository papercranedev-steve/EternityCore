#include "Commander/Behaviors/Support/RestTopUp.h"
#include "Commander/Behaviors/Support/HealPlan.h"
#include "Commander/Perception/Values/HealthRegen.h"
#include "Commander/Perception/Values/HotCover.h"
#include "Commander/Perception/Values/TopUpPlan.h"
#include "Commander/Perception/Values/ValueModel.h"
#include "Commander/Perception/WorldModel.h"
#include "Commander/Coordination/TeamPlan.h"
#include "Commander/CommanderMgr.h"
#include "Commander/PartyCommander.h"
#include "Commander/Team.h"
#include "TeamBotAI.h"
#include "HealSpells.h"
#include "Player.h"
#include "Pet.h"
#include "Map.h"
#include "Timer.h"
#include <algorithm>
#include <vector>

namespace Commander
{
namespace RestTopUp
{
    namespace
    {
        // The heal of the castable option with the most healing per mana; 0 = none.
        float EfficientHeal(HealChoice const& choice)
        {
            float best = 0.0f;
            float bestPerMana = -1.0f;
            for (HealSpells::Option const& o : choice.options)
            {
                float const heal = o.amount.direct + o.amount.periodic;
                if (heal <= 0.0f)
                    continue;
                float const perMana = o.mana > 0.0f ? heal / o.mana : HealPlan::NO_LIMIT;
                if (perMana > bestPerMana)
                {
                    bestPerMana = perMana;
                    best = heal;
                }
            }
            return best;
        }

        // The health the HoTs on `unit` still give beyond the damage it takes meanwhile (the
        // auras now; the damage from the Commander's facts, none known: a party fight is not on).
        float HotFill(TeamBotAI const* bot, Unit const* unit)
        {
            float taken = 0.0f;
            if (std::shared_ptr<PartyCommander> commander = sCommanderMgr.FindCommander(bot->me))
            {
                WorldModel const& world = commander->GetWorld();
                if (world.FindMember(unit->GetObjectGuid()))
                    taken = Value::TakenDps(world, unit->GetObjectGuid());
            }
            return HotCover::Surplus(HotCover::On(unit), taken);
        }
    }

    float Deficit(float maxHealth, float efficientHeal)
    {
        return std::min(efficientHeal * (1.0f - HealPlan::OVERHEAL_MAX), maxHealth * MAX_DEFICIT_PCT / 100.0f);
    }

    namespace
    {
        // The top-up plan this healer follows, null = none on (the old rules then).
        RestTopUpPlan const* PlanOf(TeamBotAI const* bot)
        {
            if (!sCommanderMgr.IsEnabled())
                return nullptr;
            std::shared_ptr<PartyCommander> commander = sCommanderMgr.FindCommander(bot->me);
            if (!commander || !commander->GetPlan().restTopUps.active)
                return nullptr;
            return &commander->GetPlan().restTopUps;
        }

        // The duties' way (Select's header).
        Unit* SelectDuty(TeamBotAI const* bot, RestTopUpState& state, RestTopUpPlan const& plan,
                         SpellEntry const*& spell)
        {
            Player* me = bot->me;
            uint32 const now = WorldTimer::getMSTime();
            std::map<ObjectGuid, RestTopUpState::Gap> gaps;
            std::map<ObjectGuid, RestTopUpState::DutyCasts> casts;
            Unit* target = nullptr;
            for (RestTopUpDuty const& d : plan.duties)
            {
                if (d.healer != me->GetObjectGuid())
                    continue;
                RestTopUpState::DutyCasts done;
                done.dutySinceMs = d.sinceMs;
                auto const seen = state.dutyCasts.find(d.target);
                if (seen != state.dutyCasts.end() && seen->second.dutySinceMs == d.sinceMs)
                    done.casts = seen->second.casts;
                casts[d.target] = done;
                if (done.casts >= d.maxCasts)
                    continue;
                Unit* unit = me->GetMap()->GetUnit(d.target);
                if (!unit || !bot->IsValidHealTarget(unit, 100.0f))
                    continue;

                // A max health that just changed (a buff) waits, as the old rules.
                RestTopUpState::Gap gap;
                gap.maxHealth = unit->GetMaxHealth();
                gap.sinceMs = now;
                auto const seenGap = state.gaps.find(d.target);
                if (seenGap != state.gaps.end() && seenGap->second.maxHealth == gap.maxHealth)
                    gap.sinceMs = seenGap->second.sinceMs;
                gaps[d.target] = gap;
                if (WorldTimer::getMSTimeDiff(gap.sinceMs, now) < STABLE_MS)
                    continue;
                if (target && target->GetHealthPercent() <= unit->GetHealthPercent())
                    continue;

                HealChoice choice;
                bot->ChooseHeal(unit, choice);
                std::vector<TopUpPlan::Cast> options;
                for (HealSpells::Option const& o : choice.options)
                {
                    TopUpPlan::Cast c;
                    c.heal = o.amount.direct + o.amount.periodic;
                    c.mana = o.mana;
                    c.instant = o.castSec <= 0.0f;
                    c.periodic = o.amount.direct <= 0.0f && o.amount.periodic > 0.0f;
                    options.push_back(c);
                }
                TopUpPlan::Request request;
                request.missing = std::max(0.0f, float(unit->GetMaxHealth()) - float(unit->GetHealth()) - HotFill(bot, unit));
                request.maxCasts = d.maxCasts - done.casts;
                // (walking after the leader: a cast would stop it)
                request.instantOnly = me->IsMoving();
                TopUpPlan::Result const r = TopUpPlan::Choose(options, request);
                if (!r.Any())
                    continue;
                target = unit;
                spell = choice.options[r.casts.front()].spell;
            }
            state.gaps.swap(gaps);
            state.dutyCasts.swap(casts);
            if (!target)
                spell = nullptr;
            return target;
        }
    }

    void NoteDutyCast(TeamBotAI const* /*bot*/, RestTopUpState& state, Unit const* target)
    {
        auto const found = state.dutyCasts.find(target->GetObjectGuid());
        if (found != state.dutyCasts.end())
            ++found->second.casts;
    }

    Unit* Select(TeamBotAI const* bot, RestTopUpState& state, float selfPercent, float groupPercent,
                 SpellEntry const*& spell)
    {
        spell = nullptr;
        if (RestTopUpPlan const* plan = PlanOf(bot))
            return SelectDuty(bot, state, *plan, spell);

        Player* me = bot->me;
        uint32 const now = WorldTimer::getMSTime();

        std::vector<Unit*> units;
        units.push_back(me);
        for (Player* member : Team::Members(me))
        {
            if (member == me || !me->IsInMap(member))
                continue;
            units.push_back(member);
        }
        // Pets after the players (a pet only when no player needs a heal: lowest percent wins
        // among players first, as SelectHealTarget).
        size_t const players = units.size();
        for (size_t i = 0; i < players; ++i)
            if (Player* owner = units[i]->ToPlayer())
                if (Pet* pet = owner->GetPet())
                    units.push_back(pet);

        std::map<ObjectGuid, RestTopUpState::Gap> gaps;
        Unit* target = nullptr;
        bool targetIsPlayer = false;
        for (Unit* unit : units)
        {
            bool const isPlayer = unit->IsPlayer();
            if (target && targetIsPlayer && !isPlayer)
                break;
            if (!bot->IsValidHealTarget(unit, unit == me ? selfPercent : groupPercent))
                continue;

            // (the gap's clock runs for every member, also one not chosen this tick)
            HealChoice choice;
            bot->ChooseHeal(unit, choice);
            float const maxHealth = float(unit->GetMaxHealth());
            // What the HoTs on it (anyone's) still fill is no gap: a Renew the healer just put
            // on itself was followed by a Heal for the same health (user 2026-11-30).
            float const missing = std::max(0.0f, maxHealth - float(unit->GetHealth()) - HotFill(bot, unit));
            float const efficient = EfficientHeal(choice);
            if (efficient <= 0.0f || missing < Deficit(maxHealth, efficient) ||
                HealthRegen::SecondsToFull(unit) < WAIT_SEC)
                continue;

            RestTopUpState::Gap gap;
            gap.maxHealth = unit->GetMaxHealth();
            gap.sinceMs = now;
            auto const seen = state.gaps.find(unit->GetObjectGuid());
            if (seen != state.gaps.end() && seen->second.maxHealth == gap.maxHealth)
                gap.sinceMs = seen->second.sinceMs;
            gaps[unit->GetObjectGuid()] = gap;
            if (WorldTimer::getMSTimeDiff(gap.sinceMs, now) < STABLE_MS)
                continue;

            if (target && unit != me && !TeamBotAI::IsTankClass(unit->GetClass()) &&
                bot->AreOthersOnSameTarget(unit->GetObjectGuid(), false, true))
                continue;
            if (target && target->GetHealthPercent() <= unit->GetHealthPercent())
                continue;

            target = unit;
            targetIsPlayer = isPlayer;
        }
        state.gaps.swap(gaps);
        return target;
    }
}
}
