#include "Life/Pastimes/Drill.h"
#include "Shared/BotChat.h"
#include "Shared/Phrases.h"
#include "Player.h"
#include "SharedDefines.h"
#include "Utilities/Random.h"
#include <cmath>

namespace Life
{
namespace Pastimes
{
namespace Drill
{
    namespace
    {
        uint32 const g_gestures[] = {
            EMOTE_ONESHOT_TALK, EMOTE_ONESHOT_TALK, EMOTE_ONESHOT_TALK, EMOTE_ONESHOT_EXCLAMATION,
            EMOTE_ONESHOT_SHOUT, EMOTE_ONESHOT_POINT,
        };
        // Tries for a line other than the last one.
        uint32 const PICK_TRIES = 3;
    }

    bool Update(Player* me, DrillState& state, std::string const& key, float faceX, float faceY, uint32 now)
    {
        if (now < state.nextLineMs)
            return false;

        bool const heard = BotShared::BotChat::SayToEach(me, [&state, &key](BotShared::I18n::Lang lang)
        {
            std::string& last = state.last[uint8(lang)];
            std::string line;
            for (uint32 i = 0; i < PICK_TRIES && (line.empty() || line == last); ++i)
                line = BotShared::Phrases::Pick(lang, key, {});
            last = line;
            return line;
        }, BotShared::BotChat::Voice::Npc);   // yellow, as the camp's NPCs talk
        if (!heard)
        {
            state.nextLineMs = now + QUIET_CHECK_MS;
            return false;
        }

        state.nextLineMs = now + urand(LINE_MIN_MS, LINE_MAX_MS);
        float const ahead = std::atan2(faceY - me->GetPositionY(), faceX - me->GetPositionX());
        me->SetFacingTo(ahead + frand(-LOOK_ALONG, LOOK_ALONG));
        me->HandleEmoteCommand(g_gestures[urand(0, uint32(sizeof(g_gestures) / sizeof(g_gestures[0])) - 1)]);
        return true;
    }
}
}
}
