#include "Commander/Coordination/Situation/Pull/LeaderOpener.h"
#include "Commander/Coordination/TeamPlan.h"
#include "Commander/Perception/WorldModel.h"

namespace Commander
{
namespace LeaderOpener
{
    namespace
    {
        // The idle creature the human leader's cast is going at; empty = none.
        ObjectGuid OpenedOn(TeamPlan const& plan, WorldModel const& world)
        {
            if (!world.humanInTeam || plan.pull.phase != PullPhase::None || world.HasPartyEnemy())
                return ObjectGuid();
            PartyMemberFacts const* leader = world.FindMember(world.leader);
            if (!leader || leader->isBot || !leader->alive || leader->inCombat)
                return ObjectGuid();
            ObjectGuid const target = leader->pendingHit.target;
            if (target.IsEmpty() || !target.IsCreature() || world.FindEnemy(target))
                return ObjectGuid();
            return target;
        }
    }

    void Step(TeamPlan& plan, WorldModel const& world, uint32 nowMs)
    {
        LeaderOpenerPlan& opener = plan.leaderOpener;
        if (opener.cancelledUntilMs && !opener.Cancelling(nowMs))
            opener.cancelledUntilMs = 0;

        ObjectGuid const target = OpenedOn(plan, world);
        if (!target.IsEmpty())
        {
            opener.target = target;
            opener.cancelledUntilMs = 0;
            return;
        }
        if (!opener.Active())
            return;
        // Hit: the fight is on, the stance modules place everyone. Else he stopped the cast
        // (or a pull took over): the walks up stop.
        bool const hit = world.FindEnemy(opener.target) != nullptr;
        opener.target = ObjectGuid();
        if (!hit)
            opener.cancelledUntilMs = nowMs + CANCEL_STOP_MS;
    }
}
}
