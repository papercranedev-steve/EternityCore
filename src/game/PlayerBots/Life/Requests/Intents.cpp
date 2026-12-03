#include "Life/Requests/Intents.h"

namespace Life
{
namespace Requests
{
    namespace
    {
        uint32 constexpr SEC = IN_MILLISECONDS;
        uint32 constexpr MIN = MINUTE * IN_MILLISECONDS;

        IntentDef const INTENTS[] = {
            //  intent                 key        timeout   after "no"  after silence
            { Intent::Errand,       "errand",    30 * SEC,  60 * MIN,   10 * MIN },
            // (from its turn: questions of one leader are asked one after another, RequestBoard.h)
            { Intent::RewardChoice, "reward",    25 * SEC,  0,          0 },
            { Intent::Rendezvous,   "meet",      60 * SEC,  0,          0 },
            { Intent::ClassQuest,   "classquest", 30 * SEC, 0,          0 },
            { Intent::Artisan,      "artisan",   30 * SEC,  0,          0 },
            { Intent::Supply,       "supply",    30 * SEC,  0,          0 },
            { Intent::Departure,    "leave",     20 * SEC,  0,          0 },
            { Intent::Fare,         "fare",      30 * SEC,  0,          0 },
            { Intent::Summon,       "summon",    60 * SEC,  0,          0 },
            { Intent::QuestOffer,   "questoffer", 30 * SEC, 0,          0 },
            // (the pull stance remembers the answer per area / pack itself)
            { Intent::Pull,         "pull",      15 * SEC,  0,          0 },
        };
    }

    IntentDef const& DefOf(Intent intent)
    {
        for (IntentDef const& def : INTENTS)
            if (def.intent == intent)
                return def;
        return INTENTS[0];
    }
}
}
