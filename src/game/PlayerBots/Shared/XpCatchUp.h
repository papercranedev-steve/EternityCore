/*
 * A bot behind the real player it plays with gets more XP, so that it settles about one level
 * below him and stays there (called from Player::GiveXP: kills, quests, exploration).
 *
 * Gap d = the highest-level real player of its group on its map less the bot, both with the XP
 * bar as a fraction (30.6 - 27.2 = 3.4). Rate = min(MaxRate, 1 + Slope * max(0, d - TargetGap)):
 * the catch-up is proportional to what it is behind beyond the target, so the gap shrinks
 * exponentially and lands softly; within the target the game's own XP rules (the share by
 * level, quest XP alike for both) close it further, very slowly. The bonus part of one gain is at
 * most MaxShareOfLevel of the bot's current level (a big quest or elite does not jump levels).
 * No real player in its group: nothing changes.
 *
 * Config (mangosd.conf): PartyBot.XpCatchUp.Enable (1), .TargetGap (1.0), .Slope (0.6),
 * .MaxRate (3.0), .MaxShareOfLevel (0.03).
 *
 * Map thread of the bot; reads only group members on the same map.
 */

#ifndef MANGOS_BOTSHARED_XP_CATCH_UP_H
#define MANGOS_BOTSHARED_XP_CATCH_UP_H

#include "Common.h"

class Player;

namespace BotShared
{
    namespace XpCatchUp
    {
        void LoadConfig();

        // `xp` with the catch-up bonus when `player` is a bot behind its real player.
        uint32 Adjust(Player* player, uint32 xp);

        // The rate for gap `d` (levels) under the current config.
        float Rate(float d);
    }
}

#endif
