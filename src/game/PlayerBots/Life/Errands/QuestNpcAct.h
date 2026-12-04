/*
 * Bot daily life (PlayerBots/Life), errand: do what one of its quests asks at an NPC (Shared/
 * QuestActs: an emote, a talk) as a player does. An incomplete quest in the bot's log with an act,
 * its NPC alive within SEARCH_YD of the bot and ANCHOR_YD of the anchor (the leader): the bot
 * walks up to it (GiverVisit: its spot in front, a moment), then
 *  - the NPC talks and the act is a talk: the credit (QuestActs.h: no gossip window);
 *  - otherwise the emote at it, then it waits by it (WAIT_MS) for the NPC's script: the credit
 *    (a salute: at once; Doc Mixilpixil's cure: half a minute), or the NPC starts talking (Plucky
 *    turns human): the talk, after a moment (GiverVisit::HOLD_MS).
 * No credit by then, or no safe walk to it: that NPC is left for RETRY_MS.
 *
 * Same gate as the other errands (ErrandCommon::MayRun: out of combat, standing). Map thread.
 */

#ifndef MANGOS_LIFE_QUEST_NPC_ACT_H
#define MANGOS_LIFE_QUEST_NPC_ACT_H

#include "Common.h"
#include "ObjectGuid.h"
#include "Life/Errands/ErrandCommon.h"
#include "Life/Errands/GiverVisit.h"

class Player;

namespace Life
{
    // Per bot (a member of its AI). Plain data.
    struct QuestNpcActState
    {
        ObjectGuid npc;
        uint32 questId = 0;
        uint32 startedMs = 0;
        uint32 nextSearchMs = 0;
        uint32 waitUntilMs = 0;     // emoted: waits by the NPC until then, 0 = not yet
        uint32 talkSinceMs = 0;     // waiting, the NPC talks since then, 0 = not yet
        GiverVisitState visit;
        Errands::DoneList done;     // NPCs given up on (RETRY_MS)
    };

    namespace QuestNpcAct
    {
        constexpr float SEARCH_YD = 30.0f;
        constexpr float ANCHOR_YD = 35.0f;
        constexpr float MAX_PATH_DETOUR = 2.5f;
        constexpr uint32 SEARCH_MS = 2000;
        constexpr uint32 GIVE_UP_MS = 20000;    // the walk
        constexpr uint32 WAIT_MS = 40000;       // after the emote (Doc Mixilpixil's event: 33 s)
        constexpr uint32 RETRY_MS = 60000;
        constexpr size_t DONE_KEEP = 8;

        // `anchor`: NPCs near it only (the party leader); null = near the bot.
        // True: the bot walks to an NPC, stands at it, or waits by it this tick.
        bool Update(Player* me, QuestNpcActState& state, Player const* anchor);
        void Stop(Player* me, QuestNpcActState& state);
    }
}

#endif
