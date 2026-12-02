#include "Commander/Perception/Values/FightSpend.h"
#include "Commander/Perception/Forecast/DamageIntake.h"
#include "Player.h"
#include "Map.h"
#include "Timer.h"
#include <algorithm>

namespace Commander
{
namespace FightSpend
{
    namespace
    {
        float ManaShare(Player const* me)
        {
            uint32 const maxMana = me->GetMaxPower(POWER_MANA);
            return maxMana ? float(me->GetPower(POWER_MANA)) / float(maxMana) : 0.0f;
        }
    }

    void Update(Player const* me, FightSpendState& state)
    {
        uint32 const nowMs = WorldTimer::getMSTime();
        bool const inCombat = me->IsInCombat();
        if (inCombat && !state.inFight)
        {
            state.inFight = true;
            state.fightInDungeon = me->GetMap()->IsDungeon();
            state.startMana = ManaShare(me);
            state.startTaken = DamageIntake::TotalTaken(me->GetObjectGuid());
            state.startMs = nowMs;
            return;
        }
        if (inCombat || !state.inFight)
            return;

        state.inFight = false;
        // (died: the fight said nothing about what the next one costs, and the gap starts again)
        if (!me->IsAlive())
        {
            state.lastEndMs = 0;
            return;
        }
        float const mana = std::max(0.0f, state.startMana - ManaShare(me));
        uint64 const total = DamageIntake::TotalTaken(me->GetObjectGuid());
        // (the running sum forgotten in between: from 0 again)
        uint64 const takenRaw = total >= state.startTaken ? total - state.startTaken : total;
        float const taken = float(takenRaw) / float(std::max(1u, me->GetMaxHealth()));
        if (mana < MIN_SPEND_SHARE && taken < MIN_SPEND_SHARE)
            return;

        FightSpendState::Fight fight;
        fight.mana = std::min(1.0f, mana);
        fight.taken = taken;
        if (state.lastEndMs && state.lastEndInDungeon == state.fightInDungeon)
            fight.gapSec = std::min(GAP_MAX_SEC, WorldTimer::getMSTimeDiff(state.lastEndMs, state.startMs) / 1000.0f);
        FightSpendState::Fights& fights = state.fightInDungeon ? state.dungeon : state.openWorld;
        fights.kept[fights.count % FightSpendState::KEPT] = fight;
        ++fights.count;
        state.lastEndMs = nowMs;
        state.lastEndInDungeon = state.fightInDungeon;
    }

    Averages Average(FightSpendState const& state, bool dungeon, uint32_t minFights)
    {
        Averages a;
        FightSpendState::Fights const& fights = dungeon ? state.dungeon : state.openWorld;
        if (fights.count < std::max<uint32_t>(1, minFights))
            return a;
        a.known = true;
        uint32_t const n = std::min(fights.count, FightSpendState::KEPT);
        float gapSum = 0.0f;
        uint32_t gaps = 0;
        for (uint32_t i = 0; i < n; ++i)
        {
            FightSpendState::Fight const& f = fights.kept[i];
            a.mana += f.mana;
            a.taken += f.taken;
            if (f.gapSec >= 0.0f)
            {
                gapSum += f.gapSec;
                ++gaps;
            }
        }
        a.mana /= float(n);
        a.taken /= float(n);
        if (gaps)
            a.gapSec = gapSum / float(gaps);
        return a;
    }

    float SinceFightSec(FightSpendState const& state, bool dungeon, uint32_t nowMs)
    {
        if (state.inFight || !state.lastEndMs || state.lastEndInDungeon != dungeon)
            return -1.0f;
        return WorldTimer::getMSTimeDiff(state.lastEndMs, nowMs) / 1000.0f;
    }
}
}
