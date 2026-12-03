/*
 * Shared bot core (PlayerBots/Shared): a bot walks into a quest's area trigger as a player does.
 *
 * The client tells the server when its player enters an area trigger (CMSG_AREATRIGGER); a bot
 * has no client, so exploration quests (areatrigger_involvedrelation: "find the camp", The
 * Rethban Gauntlet) and the events that start there (The Affray: the trigger's script calls the
 * fighters) never happened for it. Update does the client's part for the quests it holds: a
 * trigger of an incomplete quest in its log that it stands in now and did not stand in at the
 * last look goes through the client's own handler (WorldSession::HandleAreaTriggerOpcode: the
 * trigger's script, then the quest credit; every rule applies).
 *
 * Only quest triggers of quests in its log, not teleports (dungeon entrances: the bot's travel
 * does those) nor taverns, and not scripted triggers of no quest (dungeon events: a bot ahead of
 * the player must not start them).
 *
 * Load: world thread, startup (PlayerBotMgr::Load), after the world's area triggers.
 * Update: map thread of the bot.
 */

#ifndef MANGOS_BOTSHARED_QUEST_AREA_TRIGGERS_H
#define MANGOS_BOTSHARED_QUEST_AREA_TRIGGERS_H

#include "Common.h"
#include <vector>

class Player;

namespace BotShared
{
namespace QuestAreaTriggers
{
    constexpr uint32 CHECK_MS = 500;

    // Per bot (a member of its AI). Plain data.
    struct State
    {
        uint32 nextCheckMs = 0;
        std::vector<uint32> inside;     // the quest triggers it stood in at the last look
    };

    void Load();

    // Any time (in combat too: a client sends it then as well). Dead or flying: nothing.
    void Update(Player* me, State& state);
}
}

#endif
