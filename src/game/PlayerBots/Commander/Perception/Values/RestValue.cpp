#include "Commander/Perception/Values/RestValue.h"
#include "Commander/Perception/Values/ValueModel.h"
#include "Commander/Perception/WorldModel.h"
#include <algorithm>

namespace Commander
{
namespace RestValue
{
    namespace
    {
        float Need(bool known, float average, float fallback, float floor)
        {
            if (!known)
                return fallback;
            return std::min(START_SHARE, std::max(floor, FIGHTS_MARGIN * average));
        }

        // `need` minus what `regenPerSec` brings in the standing time, at least `floor`.
        float Start(WorldModel const& world, PartyMemberFacts const& member, float need, float regenPerSec,
                    uint32 max, float floor)
        {
            float const standing = StandingSecBeforeFight(world, member);
            float const regen = max ? regenPerSec * standing / float(max) : 0.0f;
            return std::max(floor, need - std::max(0.0f, regen));
        }
    }

    float ManaNeedShare(FightSpend::Averages const& fights, bool dungeon)
    {
        return Need(fights.known, fights.mana, dungeon ? DUNGEON_DRINK_SHARE : OPEN_WORLD_DRINK_SHARE,
                    MANA_FLOOR_SHARE);
    }

    float HealthNeedShare(FightSpend::Averages const& fights, bool dungeon)
    {
        return Need(fights.known, fights.taken, dungeon ? DUNGEON_EAT_SHARE : OPEN_WORLD_EAT_SHARE,
                    HEALTH_FLOOR_SHARE);
    }

    float StandingSecBeforeFight(WorldModel const& world, PartyMemberFacts const& member)
    {
        if (member.fightGapSec < 0.0f || member.sinceFightSec < 0.0f)
            return 0.0f;
        PartyMemberFacts const* leader = world.FindMember(world.leader);
        if (!leader || leader->isBot)
            return 0.0f;
        return std::max(0.0f, member.fightGapSec - member.sinceFightSec);
    }

    float DrinkStartShare(WorldModel const& world, PartyMemberFacts const& member)
    {
        return Start(world, member, member.manaNeedShare, member.manaRegen, member.maxMana, MANA_FLOOR_SHARE);
    }

    float EatStartShare(WorldModel const& world, PartyMemberFacts const& member)
    {
        return Start(world, member, member.healthNeedShare, member.healthRegen, member.maxHealth, HEALTH_FLOOR_SHARE);
    }

    float DrinkBelowShare(WorldModel const& world, PartyMemberFacts const& member, float pullReadyShare)
    {
        if (member.drinking)
            return FULL_SHARE;
        return std::max(DrinkStartShare(world, member), pullReadyShare);
    }

    float EatBelowShare(WorldModel const& world, PartyMemberFacts const& member, float pullReadyShare)
    {
        if (member.eating)
            return FULL_SHARE;
        return std::max(EatStartShare(world, member), pullReadyShare);
    }

    Worth Of(WorldModel const& world, PartyMemberFacts const& member, ManaWorth::Fight const& planned,
             Ready const& ready, bool eatHeld)
    {
        Worth w;
        // In combat only a drink already on is worth something: the game starts none there,
        // the one on goes on (RestBehavior keeps it while nothing hits the bot).
        if (!member.alive || (member.inCombat && !member.drinking))
            return w;
        // (one of us attacking something not fighting yet starts a fight too: WorldModel::targeted)
        bool const fighting = world.HasPartyEnemy() || !world.targeted.empty();

        if (member.UsesMana() && member.drinkManaPerSec > 0.0f &&
            float(member.mana) < float(member.maxMana) * DrinkBelowShare(world, member, ready.mana))
        {
            w.drink = true;
            w.mana = float(member.maxMana) - float(member.mana);
            // While the drink is on, manaRegen already includes it (Player::UpdateManaRegen).
            float const rate = member.drinking ? member.manaRegen : member.drinkManaPerSec + member.manaRegen;
            w.sec = std::max(w.sec, w.mana / std::max(1.0f, rate));
        }
        if (!fighting && !member.inCombat && member.foodHealthPerSec > 0.0f && (member.eating || !eatHeld) &&
            float(member.health) < float(member.maxHealth) * EatBelowShare(world, member, ready.health))
        {
            w.eat = true;
            w.health = float(member.maxHealth) - float(member.health);
            w.sec = std::max(w.sec, w.health / member.foodHealthPerSec);
        }
        if (!w.Any())
            return w;

        bool const live = fighting && world.rates.incomingDps > 0.0f;
        if (!live && planned.sec <= 0.0f)
        {
            w.free = !fighting;
            if (w.free)
                return w;
        }

        float const incoming = live ? world.rates.incomingDps : planned.incomingDps;
        if (w.drink)
            w.benefit += live || planned.sec <= 0.0f ? ManaWorth::Points(world, member, w.mana)
                                                     : ManaWorth::Points(world, member, w.mana, planned);
        if (w.eat)
            w.benefit += Value::Points(world, w.health);
        bool const healer = member.isBot && member.role == ROLE_HEALER;
        w.cost = healer ? 0.0f : Value::ContributionPerSecAt(world, member, incoming) * w.sec;
        return w;
    }

    float SecondsToFull(PartyMemberFacts const& member, float health, float mana)
    {
        float sec = 0.0f;
        if (member.UsesMana() && member.drinkManaPerSec > 0.0f)
        {
            // While the drink is on, manaRegen already includes it (as in Of).
            float const rate = member.drinking ? member.manaRegen : member.drinkManaPerSec + member.manaRegen;
            sec = std::max(sec, std::max(0.0f, float(member.maxMana) - mana) / std::max(1.0f, rate));
        }
        if (member.foodHealthPerSec > 0.0f)
            sec = std::max(sec, std::max(0.0f, float(member.maxHealth) - health) / member.foodHealthPerSec);
        return sec;
    }

    float SecondsToMana(PartyMemberFacts const& member, float mana)
    {
        float const gap = mana - float(member.mana);
        if (gap <= 0.0f)
            return 0.0f;
        // While the drink is on, manaRegen already includes it (as in Of).
        float rate = member.manaRegen;
        if (!member.drinking && member.UsesMana() && member.drinkManaPerSec > 0.0f)
            rate += member.drinkManaPerSec;
        return rate > 0.0f ? gap / rate : -1.0f;
    }

    float SecondsToHealth(PartyMemberFacts const& member, float health)
    {
        float const gap = health - float(member.health);
        if (gap <= 0.0f)
            return 0.0f;
        return member.foodHealthPerSec > 0.0f ? gap / member.foodHealthPerSec : -1.0f;
    }

    namespace
    {
        // A cast before sitting down can shorten the rest: no fight on (no eating then), not
        // sitting with a food or a drink on (the cast stands it up and throws the item away),
        // both rates known (eating and drinking run at once).
        bool TradeBeforeRest(WorldModel const& world, PartyMemberFacts const& member)
        {
            if (!member.alive || member.inCombat || world.HasPartyEnemy() || !world.targeted.empty())
                return false;
            if (member.eating || member.drinking)
                return false;
            return member.UsesMana() && member.drinkManaPerSec > 0.0f && member.foodHealthPerSec > 0.0f;
        }
    }

    float SelfHealSavesSec(WorldModel const& world, PartyMemberFacts const& member, float heal, float mana)
    {
        if (!TradeBeforeRest(world, member) || heal <= 0.0f)
            return 0.0f;
        float const health = float(member.health);
        float const manaNow = float(member.mana);
        float const gain = std::min(heal, float(member.maxHealth) - health);
        if (gain <= 0.0f || manaNow < mana)
            return 0.0f;
        return std::max(0.0f, SecondsToFull(member, health, manaNow) -
                              SecondsToFull(member, health + gain, manaNow - mana));
    }

    float TapSavesSec(WorldModel const& world, PartyMemberFacts const& member)
    {
        if (!TradeBeforeRest(world, member) || member.tapManaPerCast <= 0.0f || member.tapManaPerHealth <= 0.0f)
            return 0.0f;
        float const health = float(member.health);
        float const mana = float(member.mana);
        float const gain = member.tapManaPerCast;
        float const healthCost = gain / member.tapManaPerHealth;
        if (float(member.maxMana) - mana < gain || health <= healthCost)
            return 0.0f;
        return std::max(0.0f, SecondsToFull(member, health, mana) -
                              SecondsToFull(member, health - healthCost, mana + gain));
    }
}
}
