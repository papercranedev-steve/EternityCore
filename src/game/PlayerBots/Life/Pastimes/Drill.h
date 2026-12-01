/*
 * Bot daily life (PlayerBots/Life), pastimes: talking to the people lined up in front of it, like
 * a drill instructor to his recruits (user 2026-12-01: a start area's newcomers stand before
 * one, Population/DrillGround.h).
 *
 * Every LINE_MIN_MS..LINE_MAX_MS, while a real player is in say range, it says a line of its key
 * aloud, each player reading it in his own language (Shared/BotChat::SayToEach), not the line it
 * said last, with a talking, shouting or pointing gesture, looking a little along the ranks.
 * Nobody in range: it keeps quiet and listens again every QUIET_CHECK_MS.
 *
 * Map thread of the bot.
 */

#ifndef MANGOS_LIFE_PASTIMES_DRILL_H
#define MANGOS_LIFE_PASTIMES_DRILL_H

#include "Common.h"
#include "Shared/I18n.h"
#include <string>

class Player;

namespace Life
{
namespace Pastimes
{
    struct DrillState
    {
        uint32 nextLineMs = 0;
        std::string last[BotShared::I18n::COUNT];   // what it said last, per language
    };

    namespace Drill
    {
        constexpr uint32 LINE_MIN_MS = 12 * IN_MILLISECONDS, LINE_MAX_MS = 22 * IN_MILLISECONDS;
        constexpr uint32 QUIET_CHECK_MS = 3 * IN_MILLISECONDS;
        // How far it looks to the sides of (faceX, faceY) while it talks (radians).
        constexpr float LOOK_ALONG = 0.35f;

        // It talks to those in front of it, towards (faceX, faceY). True: it said a line now.
        bool Update(Player* me, DrillState& state, std::string const& key, float faceX, float faceY, uint32 now);
    }
}
}

#endif
