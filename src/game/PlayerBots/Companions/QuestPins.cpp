#include "Companions/QuestPins.h"
#include "Shared/QuestMirror.h"
#include "PartyBotAI.h"
#include "Chat.h"
#include "Group.h"
#include "Player.h"
#include "ObjectMgr.h"
#include "QuestDef.h"
#include "Timer.h"
#include "WorldSession.h"
#include <sstream>

namespace Companions
{
    namespace QuestPins
    {
        namespace
        {
            uint32 const CHECK_MS = 2000;

            // quest -> "<state>[;<kind>:<entry>:<have>:<need>]..." of every quest in its log
            std::map<uint32, std::string> LogOf(Player* bot)
            {
                std::map<uint32, std::string> log;
                for (auto const& status : bot->GetQuestStatusMap())
                {
                    uint32 const questId = status.first;
                    if (questId >= BotShared::QuestMirror::MIRROR_OFFSET || bot->FindQuestSlot(questId) >= MAX_QUEST_LOG_SIZE)
                        continue;
                    Quest const* quest = sObjectMgr.GetQuestTemplate(questId);
                    if (!quest)
                        continue;
                    QuestStatusData const& d = status.second;
                    bool const explored = quest->HasSpecialFlag(QUEST_SPECIAL_FLAG_EXPLORATION_OR_EVENT) && d.m_explored;
                    int const state = d.m_status == QUEST_STATUS_FAILED ? -1
                        : (d.m_status == QUEST_STATUS_COMPLETE || explored) ? 1 : 0;
                    std::ostringstream line;
                    line << state;
                    for (uint8 i = 0; i < QUEST_OBJECTIVES_COUNT; ++i)
                    {
                        int32 const target = quest->ReqCreatureOrGOId[i];
                        uint32 const need = quest->ReqCreatureOrGOCount[i];
                        if (target && need)
                            line << ";" << (target > 0 ? "c" : "g") << ":" << (target > 0 ? target : -target) << ":"
                                 << std::min(d.m_creatureOrGOcount[i], need) << ":" << need;
                    }
                    for (uint8 i = 0; i < QUEST_ITEM_OBJECTIVES_COUNT; ++i)
                    {
                        uint32 const item = quest->ReqItemId[i];
                        uint32 const need = quest->ReqItemCount[i];
                        if (item && need)
                            line << ";i:" << item << ":" << std::min(d.m_itemcount[i], need) << ":" << need;
                    }
                    log[questId] = line.str();
                }
                return log;
            }
        }

        void Update(Player* bot, Player* leader, State& state, uint32 waitingQuest)
        {
            if (!bot || !leader || !leader->IsInWorld() || !leader->GetSession())
                return;
            uint32 const now = WorldTimer::getMSTime();
            if (state.lastCheckMs && WorldTimer::getMSTimeDiff(state.lastCheckMs, now) < CHECK_MS)
                return;
            state.lastCheckMs = now;

            if (state.leader != leader->GetObjectGuid())
            {
                state.leader = leader->GetObjectGuid();
                state.resend = true;
            }

            ChatHandler chat(leader);
            char const* name = bot->GetName();
            std::map<uint32, std::string> const log = LogOf(bot);
            bool const all = state.resend;
            if (all)
            {
                chat.PSendSysMessage("PBQPIN;%s;BEGIN;%u", name, uint32(bot->GetClass()));
                state.sent.clear();
                state.waiting = 0;
            }
            for (auto const& sent : state.sent)
                if (!log.count(sent.first))
                    chat.PSendSysMessage("PBQPIN;%s;X;%u", name, sent.first);
            for (auto const& quest : log)
            {
                auto const was = state.sent.find(quest.first);
                if (was == state.sent.end() || was->second != quest.second)
                    chat.PSendSysMessage("PBQPIN;%s;Q;%u;%s", name, quest.first, quest.second.c_str());
            }
            if (all || waitingQuest != state.waiting)
                chat.PSendSysMessage("PBQPIN;%s;W;%u", name, waitingQuest);
            if (all)
                chat.PSendSysMessage("PBQPIN;%s;END", name);
            state.sent = log;
            state.waiting = waitingQuest;
            state.resend = false;
        }
    }
}

bool ChatHandler::HandlePartyBotQuestPinsCommand(char* /*args*/)
{
    Player* player = GetSession() ? GetSession()->GetPlayer() : nullptr;
    Group* group = player ? player->GetGroup() : nullptr;
    if (!group)
        return true;    // no party bots: nothing to send
    for (GroupReference* itr = group->GetFirstMember(); itr; itr = itr->next())
        if (Player* member = itr->getSource())
            if (PartyBotAI* ai = dynamic_cast<PartyBotAI*>(member->AI()))
                Companions::QuestPins::Resend(ai->m_questPins);
    return true;
}
