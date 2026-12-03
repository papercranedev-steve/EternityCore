/*
 * A party bot's quests, told to its leader's addon so it can mark them on the map
 * (addons/PartyBot/QuestPins.lua: the quests the player does not have himself, in the bot's class
 * colour). Every party bot, companion or not.
 *
 * Once every 2 s the bot's log is compared with what was sent last; only the changes go out:
 *   PBQPIN;<bot>;BEGIN;<class>                      everything again from here (a new leader,
 *                                                   `.partybot questpins`, the first check)
 *   PBQPIN;<bot>;Q;<quest>;<state 0 / 1 complete / -1 failed>[;<c|g|i>:<entry>:<have>:<need>]...
 *                                                   a quest in its log, new or changed
 *   PBQPIN;<bot>;X;<quest>                          gone from its log
 *   PBQPIN;<bot>;W;<quest, 0 = none>                the class quest it waits to be taken to
 *                                                   (MirrorSync's placeholder): its giver
 *   PBQPIN;<bot>;END                                after a BEGIN
 * c = creature, g = gameobject (ReqCreatureOrGOId), i = item (ReqItemId).
 *
 *   .partybot questpins                             every party bot of your group sends it all
 *                                                   (the addon after a login or /reload)
 *
 * Map thread (the bot's AI).
 */

#ifndef MANGOS_COMPANIONS_QUEST_PINS_H
#define MANGOS_COMPANIONS_QUEST_PINS_H

#include "Common.h"
#include "ObjectGuid.h"
#include <map>
#include <string>

class Player;

namespace Companions
{
    namespace QuestPins
    {
        struct State
        {
            uint32 lastCheckMs = 0;
            ObjectGuid leader;              // told last; another leader: all again
            bool resend = true;             // all again at the next check
            std::map<uint32, std::string> sent;     // quest -> its Q line's fields
            uint32 waiting = 0;
        };

        // `waitingQuest`: the quest the bot waits to be taken to (0 = none).
        void Update(Player* bot, Player* leader, State& state, uint32 waitingQuest);

        // All again at the next check.
        inline void Resend(State& state) { state.resend = true; state.lastCheckMs = 0; }
    }
}

#endif
