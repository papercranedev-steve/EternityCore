#include "Life/Errands/QuestNpcAct.h"
#include "Shared/QuestActs.h"
#include "Shared/BotChat.h"
#include "Player.h"
#include "Creature.h"
#include "Map.h"
#include "Timer.h"
#include "Log.h"

namespace Life
{
namespace QuestNpcAct
{
    namespace
    {
        namespace Acts = BotShared::QuestActs;

        bool Talks(Creature const* npc)
        {
            return npc->HasFlag(UNIT_NPC_FLAGS, UNIT_NPC_FLAG_GOSSIP);
        }

        void Clear(Player* me, QuestNpcActState& state, bool walked)
        {
            state.npc.Clear();
            state.questId = 0;
            state.waitUntilMs = 0;
            state.talkSinceMs = 0;
            if (walked)
                Errands::StopWalk(me);
        }

        void GiveUp(Player* me, QuestNpcActState& state, char const* why)
        {
            Errands::MarkDone(state.done, state.npc, DONE_KEEP);
            sLog.Out(LOG_BASIC, LOG_LVL_DETAIL, "[QuestNpcAct] %s: quest %u, npc %s skipped for %u s (%s).",
                me->GetName(), state.questId, state.npc.GetString().c_str(), RETRY_MS / 1000, why);
            GiverVisit::End(state.visit);
            Clear(me, state, true);
        }

        // The first incomplete quest in its log with an act whose NPC is near: picks it.
        bool Pick(Player* me, QuestNpcActState& state, WorldObject const* center)
        {
            for (auto const& entry : me->GetQuestStatusMap())
            {
                if (entry.second.m_status != QUEST_STATUS_INCOMPLETE || !me->IsCurrentQuest(entry.first))
                    continue;
                Acts::Act const* act = Acts::Find(entry.first);
                if (!act)
                    continue;
                Creature* npc = me->FindNearestCreature(act->npcEntry, SEARCH_YD);
                if (!npc || !center->IsWithinDist(npc, ANCHOR_YD, false) || npc->IsInCombat() ||
                    Errands::IsDone(state.done, npc->GetObjectGuid(), RETRY_MS))
                    continue;
                // (only a talk to give and the NPC does not talk yet: nothing to do there now)
                if (!act->textEmote && !Talks(npc))
                    continue;
                if (!GiverVisit::InReach(me, npc) &&
                    !Errands::WalkIsSafe(me, npc->GetPositionX(), npc->GetPositionY(), npc->GetPositionZ(), MAX_PATH_DETOUR))
                {
                    Errands::MarkDone(state.done, npc->GetObjectGuid(), DONE_KEEP);
                    continue;
                }
                state.npc = npc->GetObjectGuid();
                state.questId = entry.first;
                return true;
            }
            return false;
        }

        void Credit(Player* me, QuestNpcActState& state, uint32 now)
        {
            me->AreaExploredOrEventHappens(state.questId);
            sLog.Out(LOG_BASIC, LOG_LVL_DETAIL, "[QuestNpcAct] %s: quest %u, talked to %s.",
                me->GetName(), state.questId, state.npc.GetString().c_str());
            GiverVisit::Acted(state.visit, now);
            Clear(me, state, false);
        }
    }

    void Stop(Player* me, QuestNpcActState& state)
    {
        bool const busy = !state.npc.IsEmpty() || state.visit.lingerUntilMs;
        GiverVisit::End(state.visit);
        if (busy)
            Clear(me, state, true);
    }

    bool Update(Player* me, QuestNpcActState& state, Player const* anchor)
    {
        if (!Errands::MayRun(me, anchor))
        {
            Stop(me, state);
            return false;
        }
        uint32 const now = WorldTimer::getMSTime();
        if (GiverVisit::Lingering(me, state.visit, now))
            return true;

        if (state.npc.IsEmpty())
        {
            if (now < state.nextSearchMs)
                return false;
            state.nextSearchMs = now + SEARCH_MS;
            if (!Pick(me, state, anchor ? static_cast<WorldObject const*>(anchor) : me))
                return false;
            state.startedMs = now;
        }

        Creature* npc = me->GetMap()->GetCreature(state.npc);
        Acts::Act const* act = Acts::Find(state.questId);
        if (!act || me->GetQuestStatus(state.questId) != QUEST_STATUS_INCOMPLETE)
        {
            // Done (the NPC's script gave the credit), or dropped: a moment by the NPC, then on.
            if (act && npc)
                GiverVisit::Acted(state.visit, now);
            else
                GiverVisit::End(state.visit);
            Clear(me, state, !act || !npc);
            return true;
        }
        if (!npc || !npc->IsAlive() || npc->IsInCombat())
        {
            GiveUp(me, state, "npc gone or fighting");
            return false;
        }

        // Emoted: by the NPC while its script runs (it may walk up to the bot, talk, then credit).
        if (state.waitUntilMs)
        {
            if (!me->IsStopped())
                me->StopMoving();
            if (act->talkCredit && Talks(npc))
            {
                if (!state.talkSinceMs)
                {
                    state.talkSinceMs = now;
                    me->SetFacingToObject(npc);
                    me->HandleEmoteCommand(EMOTE_ONESHOT_TALK);
                }
                else if (WorldTimer::getMSTimeDiff(state.talkSinceMs, now) >= GiverVisit::HOLD_MS)
                    Credit(me, state, now);
                return true;
            }
            if (now >= state.waitUntilMs)
                GiveUp(me, state, "no credit after the emote");
            return true;
        }

        if (WorldTimer::getMSTimeDiff(state.startedMs, now) > GIVE_UP_MS && !GiverVisit::InReach(me, npc))
        {
            GiveUp(me, state, "not reached in time");
            return false;
        }
        if (GiverVisit::Approach(me, state.visit, npc, anchor, now) != GiverVisit::Step::Act)
            return true;

        if (act->talkCredit && Talks(npc))
        {
            Credit(me, state, now);
            return true;
        }
        if (!act->textEmote)
        {
            GiveUp(me, state, "the npc does not talk");
            return true;
        }
        BotShared::BotChat::TextEmote(me, act->textEmote, npc);
        state.waitUntilMs = now + WAIT_MS;
        sLog.Out(LOG_BASIC, LOG_LVL_DETAIL, "[QuestNpcAct] %s: quest %u, text emote %u at %s.",
            me->GetName(), state.questId, act->textEmote, state.npc.GetString().c_str());
        return true;
    }
}
}
