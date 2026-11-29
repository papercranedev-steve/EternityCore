#include "Commander/Coordination/Situation/RitualJoin.h"
#include "Commander/Coordination/TeamPlan.h"
#include "Commander/Perception/Spatial/OpenRituals.h"
#include "Commander/Perception/Tanks.h"
#include "Commander/Perception/WorldModel.h"
#include "Commander/PartyCommander.h"
#include "Commander/Team.h"
#include "TeamBotAI.h"
#include "GameObject.h"
#include "Map.h"
#include "Player.h"
#include "Timer.h"
#include <algorithm>

namespace Commander
{
namespace RitualJoin
{
    namespace
    {
        // Still able to go and click (the brain's view; the hands check the object again).
        bool Able(TeamPlan const& plan, Player* member, Map* map)
        {
            return member && member->IsInWorld() && member->GetMap() == map && member->IsAlive() &&
                   !member->IsInCombat() && member->AI() && dynamic_cast<TeamBotAI*>(member->AI()) &&
                   !plan.stay.Find(member->GetObjectGuid()) && !plan.summon.RitualOf(member->GetObjectGuid());
        }

        void SayShort(PartyCommander& commander, Player* speaker, ObjectGuid object, uint32 missing, uint32 nowMs)
        {
            VoiceEvent e;
            e.key = "ritual.short";
            e.speaker = speaker->GetObjectGuid();
            e.vars = { { "count", std::to_string(missing) } };
            e.tier = VoiceTier::Essential;
            e.once = "ritual.short:" + std::to_string(object.GetRawValue());
            e.onceMs = 30 * IN_MILLISECONDS;
            commander.GetVoice().Queue(std::move(e), nowMs);
        }
    }

    void Step(TeamBotAI* bot, PartyCommander& commander, uint32 nowMs)
    {
        TeamPlan& plan = commander.GetPlanMutable();
        std::vector<JoinedRitual>& joins = plan.ritualJoin.joins;
        Player* anchor = bot->GetPartyLeader();
        if (!anchor)
            anchor = bot->me;
        if (!anchor->IsInWorld() || anchor->GetMap() != bot->me->GetMap() || commander.GetWorld().HasPartyEnemy())
        {
            joins.clear();
            return;
        }
        Map* map = anchor->GetMap();
        std::vector<OpenRitual> const open = OpenRituals::Of(anchor);

        // Done, cancelled (the player stopped channelling): forgotten.
        joins.erase(std::remove_if(joins.begin(), joins.end(), [&](JoinedRitual const& j)
        {
            return std::none_of(open.begin(), open.end(), [&](OpenRitual const& r) { return r.object == j.object; });
        }), joins.end());

        PartyMemberFacts const* tank = Tanks::Main(commander.GetWorld(), true);
        ObjectGuid const tankGuid = tank ? tank->guid : ObjectGuid();

        for (OpenRitual const& r : open)
        {
            auto it = std::find_if(joins.begin(), joins.end(), [&](JoinedRitual const& j) { return j.object == r.object; });
            if (it == joins.end())
            {
                JoinedRitual j;
                j.object = r.object;
                j.sinceMs = nowMs;
                joins.push_back(j);
                it = joins.end() - 1;
            }
            JoinedRitual& j = *it;
            if (j.gaveUp)
                continue;
            GameObject* go = map->GetGameObject(r.object);
            if (!go)
                continue;

            // Helpers that can no longer go are let go; the ones on it count in `have` already.
            j.helpers.erase(std::remove_if(j.helpers.begin(), j.helpers.end(), [&](ObjectGuid g)
            {
                return !Able(plan, map->GetPlayer(g), map);
            }), j.helpers.end());
            uint32 walking = 0;
            for (ObjectGuid g : j.helpers)
                if (Player* h = map->GetPlayer(g))
                    if (!go->HasUniqueUser(h))
                        ++walking;
            if (walking && WorldTimer::getMSTimeDiff(j.sinceMs, nowMs) > GIVE_UP_MS)
            {
                j.gaveUp = true;
                j.helpers.clear();
                continue;
            }
            if (r.have + walking >= r.need)
                continue;
            uint32 missing = r.need - r.have - walking;

            // Free bots near it: not the main tank first, then the nearest.
            std::vector<Player*> free;
            for (Player* member : Team::Members(anchor))
            {
                if (!Able(plan, member, map) || go->HasUniqueUser(member) ||
                    !plan.ritualJoin.ObjectOf(member->GetObjectGuid()).IsEmpty() ||
                    !member->IsWithinDist3d(r.x, r.y, r.z, JOIN_YD))
                    continue;
                free.push_back(member);
            }
            std::sort(free.begin(), free.end(), [&](Player* a, Player* b)
            {
                bool const aTank = a->GetObjectGuid() == tankGuid;
                bool const bTank = b->GetObjectGuid() == tankGuid;
                if (aTank != bTank)
                    return !aTank;
                return a->GetDistance(r.x, r.y, r.z) < b->GetDistance(r.x, r.y, r.z);
            });
            if (free.size() < missing)
            {
                if (!j.shortSaid)
                {
                    j.shortSaid = true;
                    SayShort(commander, bot->me, r.object, missing - uint32(free.size()), nowMs);
                }
                continue;   // (not enough: nobody walks over for nothing)
            }
            for (uint32 i = 0; i < missing; ++i)
                j.helpers.push_back(free[i]->GetObjectGuid());
            j.sinceMs = nowMs;
        }
    }
}
}
