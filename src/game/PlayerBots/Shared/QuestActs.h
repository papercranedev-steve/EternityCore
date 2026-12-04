/*
 * Shared bot core (PlayerBots/Shared): quests whose objective is something done at an NPC that a
 * bot's missing client never does, from the world table `custom_bot_quest_act` (one row per
 * quest; missing table = none):
 *  - text_emote: a text emote at the NPC (TEXTEMOTE_*: /salute at Shenthul, /lay before Doc
 *    Mixilpixil, /beckon at Plucky). Done for real (Shared/BotChat::TextEmote, the client's
 *    path): the NPC's own script reacts and gives the credit, the player sees all of it.
 *  - talk_credit: a gossip option gives the credit (Great Bear Spirit, Lunaclaw Spirit, Plucky
 *    in human form). Nobody sees a bot's gossip window, so the bot does not open it: once the NPC
 *    talks (UNIT_NPC_FLAG_GOSSIP; Plucky only after the /beckon) and the bot stands at it, the
 *    credit is given as the option's script would (Player::AreaExploredOrEventHappens; user
 *    2026-12-04: what the player cannot see may be cut short).
 * Both: the emote first, the talk once the NPC talks.
 *
 * Load: world thread, startup (PlayerBotMgr::Load). Find: any thread.
 */

#ifndef MANGOS_BOTSHARED_QUEST_ACTS_H
#define MANGOS_BOTSHARED_QUEST_ACTS_H

#include "Common.h"

namespace BotShared
{
namespace QuestActs
{
    struct Act
    {
        uint32 questId = 0;
        uint32 npcEntry = 0;
        uint32 textEmote = 0;       // 0 = none
        bool talkCredit = false;
    };

    void Load();

    // The act of `questId`, null: none.
    Act const* Find(uint32 questId);
}
}

#endif
