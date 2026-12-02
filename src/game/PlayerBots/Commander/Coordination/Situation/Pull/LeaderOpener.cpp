#include "Commander/Coordination/Situation/Pull/LeaderOpener.h"
#include "Commander/Coordination/Situation/Pull/PullPlanner.h"
#include "Commander/Coordination/TeamPlan.h"
#include "Commander/CommanderMgr.h"
#include "Commander/PartyCommander.h"
#include "Commander/Perception/Tanks.h"
#include "Commander/Perception/WorldModel.h"
#include "TeamBotAI.h"
#include "Creature.h"
#include "Map.h"
#include "Player.h"
#include <algorithm>
#include <string>
#include <vector>

namespace Commander
{
namespace LeaderOpener
{
    namespace
    {
        // The idle creature the human leader's cast is going at that no pull waits for (one
        // that does: PullAssigner sends it); empty = none.
        ObjectGuid OpenedOn(TeamPlan const& plan, WorldModel const& world)
        {
            if (!world.humanInTeam || world.HasPartyEnemy())
                return ObjectGuid();
            if (plan.pull.phase != PullPhase::None && plan.pull.phase != PullPhase::WaitReady)
                return ObjectGuid();
            PartyMemberFacts const* leader = world.FindMember(world.leader);
            if (!leader || leader->isBot || !leader->alive || leader->inCombat)
                return ObjectGuid();
            ObjectGuid const target = leader->pendingHit.target;
            if (target.IsEmpty() || !target.IsCreature() || world.FindEnemy(target))
                return ObjectGuid();
            std::vector<ObjectGuid> const& expected = plan.pull.expected;
            if (plan.pull.phase == PullPhase::WaitReady &&
                std::find(expected.begin(), expected.end(), target) != expected.end())
                return ObjectGuid();
            return target;
        }

        // His target becomes the pull, the tank goes now. False: none planned (noted).
        bool PullIt(TeamBotAI* bot, PartyCommander& commander, ObjectGuid target)
        {
            WorldModel const& world = commander.GetWorld();
            if (!sCommanderMgr.IsModuleEnabled("pull"))
                return false;
            PartyMemberFacts const* tank = Tanks::Main(world, false);
            if (!tank || !tank->isBot)
                return false;
            Map* map = bot->me->GetMap();
            Creature* creature = map->GetCreature(target);
            Player* human = map->GetPlayer(world.leader);
            if (!creature || !human)
                return false;
            TeamPlan& plan = commander.GetPlanMutable();
            std::vector<std::string> report;
            if (!PullPlanner::Plan(human, commander, creature, true, report, PullPlanner::PlanFor::PlayerOpened))
            {
                plan.notes.push_back(std::string("You are opening on ") + creature->GetName() + ", but no pull: " +
                    (report.empty() ? "cannot pull" : report.front()));
                return false;
            }
            plan.notes.push_back(std::string("You are opening on ") + creature->GetName() + ": going now.");
            if (!report.empty())
                plan.notes.push_back(report.front());
            return true;
        }
    }

    void Step(TeamBotAI* bot, PartyCommander& commander, uint32 nowMs)
    {
        TeamPlan& plan = commander.GetPlanMutable();
        WorldModel const& world = commander.GetWorld();
        LeaderOpenerPlan& opener = plan.leaderOpener;
        if (opener.cancelledUntilMs && !opener.Cancelling(nowMs))
            opener.cancelledUntilMs = 0;

        ObjectGuid const target = OpenedOn(plan, world);
        if (target.IsEmpty())
            opener.pullTriedFor = ObjectGuid();
        else
        {
            if (opener.pullTriedFor != target)
            {
                opener.pullTriedFor = target;
                if (PullIt(bot, commander, target))
                {
                    // The pull owns the tank now: the walk up ends without a cancel stop.
                    opener.target = ObjectGuid();
                    opener.cancelledUntilMs = 0;
                    return;
                }
            }
            // A waiting pull of other creatures stays (it owns the tank): no walk up.
            if (plan.pull.phase == PullPhase::None)
            {
                opener.target = target;
                opener.cancelledUntilMs = 0;
                return;
            }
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
