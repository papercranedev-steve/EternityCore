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

        bool CanFight(PartyMemberFacts const& member)
        {
            return member.alive && member.CanAct() && !member.isPet;
        }

        // `health` to deal while `added` more damage per second than now hits it (header "wins").
        Result Verdict(WorldModel const& world, PartyMemberFacts const& member, float health, float added, float margin)
        {
            Result r;
            r.killSec = KillSec(member, health);
            if (r.killSec <= 0.0f)
                return r;
            float const incoming = Value::IncomingOn(world, member.guid) + added;
            float const pool = float(member.health) + member.absorb + OwnReserve(member);
            r.surviveSec = incoming > 0.0f ? pool / incoming : ThreatView::NO_LIMIT;
            r.wins = r.surviveSec >= r.killSec * margin;
            return r;
        }

        PackCreature const* FindIdle(WorldModel const& world, ObjectGuid guid)
        {
            for (PackFacts const& pack : world.packs)
                for (PackCreature const& c : pack.members)
                    if (c.guid == guid)
                        return &c;
            for (PatrolFacts const& p : world.patrols)
                if (p.guid == guid)
                    return &p;
            return nullptr;
        }
    }

    Result Of(WorldModel const& world, PartyMemberFacts const& member, EnemyFacts const& enemy, float margin)
    {
        if (!CanFight(member) || enemy.boss || !enemy.acting || !enemy.health)
            return Result();
        bool const added = enemy.victim != member.guid || enemy.crowdControlled;
        return Verdict(world, member, float(enemy.health), added ? Value::HitDps(enemy, member) : 0.0f, margin);
    }

    Result OfAll(WorldModel const& world, PartyMemberFacts const& member, std::vector<ObjectGuid> const& enemies,
                 float margin)
    {
        if (!CanFight(member) || enemies.empty())
            return Result();
        float health = 0.0f;
        float added = 0.0f;
        for (ObjectGuid guid : enemies)
        {
            if (EnemyFacts const* e = world.FindEnemy(guid))
            {
                if (e->boss)
                    return Result();
                if (!e->acting)
                    continue;
                health += float(e->health);
                if (e->victim != member.guid || e->crowdControlled)
                    added += Value::HitDps(*e, member);
                continue;
            }
            PackCreature const* c = FindIdle(world, guid);
            if (!c || c->boss)
                return Result();
            health += float(c->health);
            added += c->meleeDps * Value::MeleeTaken(member, c->level, true) + c->rangedDps;
        }
        if (health <= 0.0f)
            return Result();
        return Verdict(world, member, health, added, margin);
    }

    bool Wins(WorldModel const& world, PartyMemberFacts const& member, EnemyFacts const& enemy, float margin)
    {
        return Of(world, member, enemy, margin).wins;
    }
}
}
