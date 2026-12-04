#include "Shared/QuestActs.h"
#include "ObjectMgr.h"
#include "Database/DatabaseEnv.h"
#include "Log.h"
#include <memory>
#include <unordered_map>

namespace BotShared
{
namespace QuestActs
{
    namespace
    {
        // Filled once at startup, read only afterwards (map threads).
        std::unordered_map<uint32, Act> g_acts;
    }

    void Load()
    {
        g_acts.clear();
        std::unique_ptr<QueryResult> exists(WorldDatabase.Query("SHOW TABLES LIKE 'custom_bot_quest_act'"));
        if (!exists)
        {
            sLog.Out(LOG_BASIC, LOG_LVL_MINIMAL, ">> [QuestActs] No table `custom_bot_quest_act`: no acts.");
            return;
        }
        std::unique_ptr<QueryResult> result(WorldDatabase.Query(
            "SELECT `quest`, `npc_entry`, `text_emote`, `talk_credit` FROM `custom_bot_quest_act`"));
        if (result)
        {
            do
            {
                Field* f = result->Fetch();
                Act act;
                act.questId = f[0].GetUInt32();
                act.npcEntry = f[1].GetUInt32();
                act.textEmote = f[2].GetUInt32();
                act.talkCredit = f[3].GetUInt8() != 0;
                if (!sObjectMgr.GetQuestTemplate(act.questId) || !sObjectMgr.GetCreatureTemplate(act.npcEntry) ||
                    (!act.textEmote && !act.talkCredit))
                {
                    sLog.Out(LOG_DBERROR, LOG_LVL_MINIMAL, "Table `custom_bot_quest_act`: quest %u, npc %u: no such quest or npc, or nothing to do, skipped.",
                        act.questId, act.npcEntry);
                    continue;
                }
                g_acts[act.questId] = act;
            } while (result->NextRow());
        }
        sLog.Out(LOG_BASIC, LOG_LVL_MINIMAL, ">> [QuestActs] %u quests bots do at an NPC (an emote, a talk).", uint32(g_acts.size()));
    }

    Act const* Find(uint32 questId)
    {
        auto const itr = g_acts.find(questId);
        return itr != g_acts.end() ? &itr->second : nullptr;
    }
}
}
