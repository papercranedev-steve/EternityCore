#include "Commander/Perception/Forecast/SoloFight.h"
#include "Commander/Perception/Forecast/ThreatView.h"
#include "Commander/Perception/Values/ValueModel.h"
#include <algorithm>
#include <vector>

namespace Commander
{
namespace SoloFight
{
    namespace
    {
        // Its own ready shields and heals not up yet, once each (header "survive").
        float OwnReserve(PartyMemberFacts const& member)
        {
            float total = 0.0f;
            std::vector<uint32> counted;
            SelfShieldFacts const& shield = member.selfShield;
            if (shield.spellId && shield.ready && !shield.up)
            {
                total += shield.absorb;
                counted.push_back(shield.spellId);
            }
            for (SurvivalAbility const& a : member.survival)
            {
                if (!a.ready || std::find(counted.begin(), counted.end(), a.spellId) != counted.end())
                    continue;
                switch (a.effect)
                {
                    case SurvivalAbility::Effect::Absorb:
                    case SurvivalAbility::Effect::Heal:
                    case SurvivalAbility::Effect::ExtraHealth:
                        total += std::max(0.0f, a.amount);
                        counted.push_back(a.spellId);
                        break;
                    default:
                        break;
                }
            }
            return total;
        }

        // Seconds `member`'s own damage takes to deal `health` (header "kill"); 0 = never.
        float KillSec(PartyMemberFacts const& member, float health)
        {
            float const dps = member.soloDps *
                (member.fillerCastMs > uint32(Value::GCD_SEC * 1000.0f) ? PUSHBACK_FACTOR : 1.0f);
            if (dps <= 0.0f)
                return 0.0f;
            if (member.fillerManaPerSec <= 0.0f || member.maxMana == 0)
                return health / dps;
            float const manaSec = float(member.mana) / member.fillerManaPerSec;
            if (dps * manaSec >= health)
                return health / dps;
            float const free = std::min(member.freeDps, dps);
            if (free <= 0.0f)
                return 0.0f;
            return manaSec + (health - dps * manaSec) / free;
        }
    }

    Result Of(WorldModel const& world, PartyMemberFacts const& member, EnemyFacts const& enemy, float margin)
    {
        Result r;
        if (!member.alive || !member.CanAct() || member.isPet || enemy.boss || !enemy.acting || !enemy.health)
            return r;
        r.killSec = KillSec(member, float(enemy.health));
        if (r.killSec <= 0.0f)
            return r;
        float incoming = Value::IncomingOn(world, member.guid);
        if (enemy.victim != member.guid || enemy.crowdControlled)
            incoming += Value::HitDps(enemy, member);
        float const pool = float(member.health) + member.absorb + OwnReserve(member);
        r.surviveSec = incoming > 0.0f ? pool / incoming : ThreatView::NO_LIMIT;
        r.wins = r.surviveSec >= r.killSec * margin;
        return r;
    }

    bool Wins(WorldModel const& world, PartyMemberFacts const& member, EnemyFacts const& enemy, float margin)
    {
        return Of(world, member, enemy, margin).wins;
    }
}
}
