#include "Shared/QuestAreaTriggers.h"
#include "Player.h"
#include "ObjectMgr.h"
#include "QuestDef.h"
#include "WorldSession.h"
#include "Packets/Misc.h"
#include "Database/DatabaseEnv.h"
#include "Timer.h"
#include "Log.h"
#include <algorithm>
#include <memory>
#include <unordered_map>

namespace BotShared
{
namespace QuestAreaTriggers
{
    namespace
    {
        // Filled once at startup, read only afterwards (map threads): quest -> its trigger ids
        // (ids, not entries: a reload of the world's triggers replaces them).
        std::unordered_map<uint32, std::vector<uint32>> g_triggers;
    }

    void Load()
    {
        g_triggers.clear();
        uint32 count = 0;
        std::unique_ptr<QueryResult> result(WorldDatabase.Query("SELECT `id`, `quest` FROM `areatrigger_involvedrelation`"));
        if (result)
        {
            do
            {
                Field* f = result->Fetch();
                uint32 const triggerId = f[0].GetUInt32();
                uint32 const questId = f[1].GetUInt32();
                // (what the world loaded: the handler gives the credit by its own map)
                AreaTriggerEntry const* trigger = sObjectMgr.GetAreaTrigger(triggerId);
                if (!trigger || sObjectMgr.GetQuestForAreaTrigger(triggerId) != questId ||
                    sObjectMgr.GetAreaTriggerTeleport(triggerId) || sObjectMgr.IsTavernAreaTrigger(triggerId))
                    continue;
                g_triggers[questId].push_back(triggerId);
                ++count;
            } while (result->NextRow());
        }
        sLog.Out(LOG_BASIC, LOG_LVL_MINIMAL, ">> [QuestAreaTriggers] %u quest area triggers bots enter themselves.", count);
    }

    void Update(Player* me, State& state)
    {
        if (g_triggers.empty() || !me || !me->IsInWorld() || me->IsBeingTeleported() || !me->IsAlive() || me->IsTaxiFlying())
            return;
        uint32 const now = WorldTimer::getMSTime();
        if (state.nextCheckMs && now < state.nextCheckMs)
            return;
        state.nextCheckMs = now + CHECK_MS;

        std::vector<uint32> inside;
        std::vector<uint32> entered;
        // (the status map holds the log and the rewarded quests: incomplete ones are in the log)
        for (auto const& entry : me->GetQuestStatusMap())
        {
            uint32 const questId = entry.first;
            if (entry.second.m_status != QUEST_STATUS_INCOMPLETE || !me->IsCurrentQuest(questId))
                continue;
            auto const itr = g_triggers.find(questId);
            if (itr == g_triggers.end())
                continue;
            for (uint32 triggerId : itr->second)
            {
                AreaTriggerEntry const* trigger = sObjectMgr.GetAreaTrigger(triggerId);
                if (!trigger || !IsPointInAreaTriggerZone(trigger, me->GetMapId(), me->GetPositionX(), me->GetPositionY(), me->GetPositionZ()))
                    continue;
                inside.push_back(triggerId);
                if (std::find(state.inside.begin(), state.inside.end(), triggerId) == state.inside.end())
                    entered.push_back(triggerId);
            }
        }
        state.inside.swap(inside);

        for (uint32 triggerId : entered)
        {
            WorldPackets::Misc::AreaTrigger packet;
            packet.triggerId = triggerId;
            me->GetSession()->HandleAreaTriggerOpcode(packet);
            sLog.Out(LOG_BASIC, LOG_LVL_DETAIL, "[QuestAreaTriggers] %s entered area trigger %u.", me->GetName(), triggerId);
            if (!me->IsInWorld() || me->IsBeingTeleported())
                return;     // (a script may move it)
        }
    }
}
}
