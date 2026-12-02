#include "Commander/Perception/Values/AggroValue.h"
#include "Commander/Perception/Values/ValueModel.h"
#include <algorithm>

namespace Commander
{
namespace AggroValue
{
    float PullLoss(WorldModel const& world, EnemyFacts const& e, PartyMemberFacts const& who, float seconds)
    {
        if (PartyMemberFacts const* holder = world.FindMember(e.victim))
            return Value::MoveLoss(world, e, who, *holder, seconds);
        return Value::HitLoss(world, e, who, seconds);
    }

    float PullCost(WorldModel const& world, EnemyFacts const& e, PartyMemberFacts const& who)
    {
        return PullLoss(world, e, who, std::min(TANK_RECLAIM_SEC, Value::EnemyTimeToDie(world, e)));
    }

    bool HoldPays(WorldModel const& world, EnemyFacts const& e, PartyMemberFacts const& who, float tickSec,
                  bool starting, float* avoidedOut, float* lostOut)
    {
        float const avoided = PullCost(world, e, who);
        float const lost = Value::LostAction(world, who, tickSec);
        if (avoidedOut)
            *avoidedOut = avoided;
        if (lostOut)
            *lostOut = lost;
        return avoided * (starting ? ENTER_MARGIN : 1.0f) > lost;
    }
}
}
