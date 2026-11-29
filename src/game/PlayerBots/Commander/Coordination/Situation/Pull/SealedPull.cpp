#include "Commander/Coordination/Situation/Pull/SealedPull.h"
#include "Commander/Coordination/Situation/Pull/PullPlanner.h"
#include "Commander/CommanderMgr.h"
#include "Commander/PartyCommander.h"
#include "Commander/Perception/Tanks.h"
#include "TeamBotAI.h"
#include "Creature.h"
#include "Map.h"
#include "Player.h"
#include <string>
#include <vector>

namespace Commander
{
namespace SealedPull
{
    void Step(TeamBotAI* bot, PartyCommander& commander)
    {
        TeamPlan& plan = commander.GetPlanMutable();
        WorldModel const& world = commander.GetWorld();
        PartyMemberFacts const* leader = world.FindMember(world.leader);
        if (!leader || leader->isBot || !world.humanInTeam)
            return;

        // Out again (or no sealed room near): the next time in counts again.
        BossPrep const* prep = nullptr;
        for (BossPrep const& p : plan.bossPreps)
            if (p.seal.active && p.boss == plan.sealedPullFor)
                prep = &p;
        if (!plan.sealedPullFor.IsEmpty() && !world.HasPartyEnemy() && (!prep || prep->seal.SurelyOutside(leader->pos)))
            plan.sealedPullFor.Clear();

        if (world.HasPartyEnemy() || !sCommanderMgr.IsModuleEnabled("pull"))
            return;
        if (plan.pull.phase != PullPhase::None && plan.pull.phase != PullPhase::WaitReady)
            return;
        PartyMemberFacts const* tank = Tanks::Main(world, false);
        if (!tank || !tank->isBot || !Tanks::Main(world, true))
            return;

        for (BossPrep const& p : plan.bossPreps)
        {
            if (!p.seal.active || p.boss == plan.sealedPullFor || !p.seal.Entered(leader->pos))
                continue;
            uint32 away = 0;
            for (PartyMemberFacts const& m : world.party)
                if (m.alive && !m.isPet && !p.seal.SurelyInside(m.pos) &&
                    p.seal.DoorDistance(m.pos) > SealedRoom::GATHER_YD)
                    ++away;
            if (away)
                continue;

            Map* map = bot->me->GetMap();
            Creature* boss = map->GetCreature(p.boss);
            Player* human = map->GetPlayer(leader->guid);
            if (!boss || !human || !boss->IsAlive() || boss->IsInCombat())
                continue;
            plan.sealedPullFor = p.boss;
            std::vector<std::string> report;
            if (!PullPlanner::Plan(human, commander, boss, true, report))
            {
                plan.notes.push_back(std::string("You went in to ") + boss->GetName() + ", but no pull: " +
                    (report.empty() ? "cannot pull" : report.front()));
                return;
            }
            plan.notes.push_back(std::string("You went in to ") + boss->GetName() + ": the tank starts him now.");
            if (!report.empty())
                plan.notes.push_back(report.front());
            return;
        }
    }
}
}
