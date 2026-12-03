#include "Commander/Perception/Values/Exposure.h"
#include "Commander/Perception/Values/ValueModel.h"
#include "Commander/Perception/Forecast/ThreatView.h"
#include <algorithm>
#include <cmath>
#include <utility>

namespace Commander
{
namespace Exposure
{
    float Gap(EnemyFacts const& e, Position3 const& p)
    {
        float const dx = p.x - e.pos.x, dy = p.y - e.pos.y;
        return std::max(0.0f, std::sqrt(dx * dx + dy * dy) - e.boundingRadius);
    }

    float DeathChance(WorldModel const& world, PartyMemberFacts const& member,
                      std::vector<EnemyFacts const*> const& enemies, Position3 const& p)
    {
        // (arrival, damage per second on the member), nearest first
        std::vector<std::pair<float, float>> comers;
        float reclaim = 0.0f;
        for (EnemyFacts const* e : enemies)
        {
            float const dps = Value::HitDps(*e, member);
            if (dps <= 0.0f)
                continue;
            comers.emplace_back(Gap(*e, p) / ENEMY_RUN_SPEED, dps);
            reclaim = std::max(reclaim, Value::EnemyTimeToDie(world, *e));
        }
        reclaim = std::min(RECLAIM_WORST_SEC, reclaim);
        if (comers.empty() || reclaim <= 0.0f)
            return 0.0f;
        std::sort(comers.begin(), comers.end());

        // When health + absorbs runs out (header).
        float left = float(member.health) + member.absorb;
        float dps = Value::IncomingOn(world, member.guid);
        float t = 0.0f;
        float death = ThreatView::NO_LIMIT;
        for (std::pair<float, float> const& c : comers)
        {
            if (dps > 0.0f && left <= dps * (c.first - t))
            {
                death = t + left / dps;
                break;
            }
            left -= dps * (c.first - t);
            t = c.first;
            dps += c.second;
        }
        if (death == ThreatView::NO_LIMIT)
            death = t + left / dps;     // (dps > 0: at least one comer)
        if (death >= reclaim)
            return 0.0f;
        return std::min(1.0f, std::max(0.0f, 1.0f - death / reclaim));
    }

    float LossAt(WorldModel const& world, PartyMemberFacts const& member,
                 std::vector<EnemyFacts const*> const& enemies, Position3 const& p)
    {
        if (enemies.empty())
            return 0.0f;
        float exposed = 0.0f;
        for (EnemyFacts const* e : enemies)
            exposed += std::max(0.0f, MAX_GAIN_SEC - Gap(*e, p) / ENEMY_RUN_SPEED);
        float const death = DeathChance(world, member, enemies, p);
        if (exposed <= 0.0f && death <= 0.0f)
            return 0.0f;
        return TURN_CHANCE * (Value::DeathPenalty(member) * death + Value::LostAction(world, member, exposed));
    }

    float ChannelLoss(WorldModel const& world, PartyMemberFacts const& member, float gapYd, float speed, float channelSec)
    {
        float const arrival = std::max(0.0f, gapYd) / std::max(0.1f, speed);
        float const exposed = std::min(channelSec, arrival + MAX_GAIN_SEC) - arrival;
        if (exposed <= 0.0f)
            return 0.0f;
        return TURN_CHANCE * Value::LostAction(world, member, exposed);
    }

    std::vector<EnemyFacts const*> Fighting(WorldModel const& world, ObjectGuid member)
    {
        std::vector<EnemyFacts const*> out;
        for (EnemyFacts const& e : world.enemies)
            if (e.acting && !e.onAllyOnly && e.victim != member)
                out.push_back(&e);
        return out;
    }

    std::vector<EnemyFacts const*> Turnable(WorldModel const& world, ObjectGuid member)
    {
        std::vector<EnemyFacts const*> out;
        PartyMemberFacts const* self = world.FindMember(member);
        if (!self)
            return out;
        bool const heals = self->HealsTeam();
        for (EnemyFacts const& e : world.enemies)
        {
            if (!e.acting || e.onAllyOnly || e.victim == member)
                continue;
            // Header "Who may turn", one test per enemy: each is taken once.
            bool may = e.guid == self->victim || e.guid == self->boltTarget;
            if (!may)
                may = std::any_of(e.threat.begin(), e.threat.end(), [member](ThreatEntry const& t)
                                  { return t.guid == member && t.onList; });
            if (!may && heals && !e.victim.IsEmpty())
                may = world.FindMember(e.victim) != nullptr;
            if (may)
                out.push_back(&e);
        }
        return out;
    }
}
}
