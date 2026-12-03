#include "Commander/Perception/Values/Exposure.h"
#include "Commander/Perception/Values/ValueModel.h"
#include "Commander/Perception/Forecast/ThreatView.h"
#include <algorithm>
#include <cmath>

namespace Commander
{
namespace Exposure
{
    float Gap(EnemyFacts const& e, Position3 const& p)
    {
        float const dx = p.x - e.pos.x, dy = p.y - e.pos.y;
        return std::max(0.0f, std::sqrt(dx * dx + dy * dy) - e.boundingRadius);
    }

    float SurviveSec(WorldModel const& world, PartyMemberFacts const& member, EnemyFacts const& e)
    {
        // (`e` does not hit the member yet: Turnable)
        float const dps = Value::IncomingOn(world, member.guid) + Value::HitDps(e, member);
        if (dps <= 0.0f)
            return ThreatView::NO_LIMIT;
        return (float(member.health) + member.absorb) / dps;
    }

    float DeathChance(WorldModel const& world, PartyMemberFacts const& member, EnemyFacts const& e, float gapYd)
    {
        float const reclaim = std::min(RECLAIM_WORST_SEC, Value::EnemyTimeToDie(world, e));
        if (reclaim <= 0.0f)
            return 0.0f;
        float const arrival = std::max(0.0f, gapYd) / ENEMY_RUN_SPEED;
        return std::min(1.0f, std::max(0.0f, 1.0f - (arrival + SurviveSec(world, member, e)) / reclaim));
    }

    float Loss(WorldModel const& world, PartyMemberFacts const& member, EnemyFacts const& e, float gapYd)
    {
        float const exposed = std::max(0.0f, MAX_GAIN_SEC - gapYd / ENEMY_RUN_SPEED);
        float const death = DeathChance(world, member, e, gapYd);
        if (exposed <= 0.0f && death <= 0.0f)
            return 0.0f;
        return TURN_CHANCE * (Value::DeathPenalty(member) * death + Value::LostAction(world, member, exposed));
    }

    float LossAt(WorldModel const& world, PartyMemberFacts const& member,
                 std::vector<EnemyFacts const*> const& enemies, Position3 const& p)
    {
        float loss = 0.0f;
        for (EnemyFacts const* e : enemies)
            loss += Loss(world, member, *e, Gap(*e, p));
        return loss;
    }

    float ChannelLoss(WorldModel const& world, PartyMemberFacts const& member, float gapYd, float speed, float channelSec)
    {
        float const arrival = std::max(0.0f, gapYd) / std::max(0.1f, speed);
        float const exposed = std::min(channelSec, arrival + MAX_GAIN_SEC) - arrival;
        if (exposed <= 0.0f)
            return 0.0f;
        return TURN_CHANCE * Value::LostAction(world, member, exposed);
    }

    std::vector<EnemyFacts const*> Turnable(WorldModel const& world, ObjectGuid member)
    {
        std::vector<EnemyFacts const*> out;
        for (EnemyFacts const& e : world.enemies)
            if (e.acting && !e.onAllyOnly && e.victim != member)
                out.push_back(&e);
        return out;
    }
}
}
