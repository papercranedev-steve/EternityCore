/*
 * PartyBot Commander layer 2 (situation): a player of the team started a ritual object that
 * needs more hands (Perception/Spatial/OpenRituals.h: Archaedas' altar and the Altar of the
 * Keepers in Uldaman, the Blackrock Altar; three of one group each). Bots near it go and click
 * it until it has enough. His click is his consent: bots never start one (it starts a boss).
 *
 * Who goes: free bots of the team (alive, out of combat, not told to stay, not in a warlock's
 * summoning ritual) within JOIN_YD of the object; others than the main tank first (the tank
 * stays free for what wakes up), then the nearest. Not enough of them: one line says how many
 * are missing. Helpers that did not get there in GIVE_UP_MS are let go (not again until the
 * player starts it anew). A fight ends it all.
 *
 * The hands (walking there, clicking, keeping still in the channel) are the bot's
 * (TeamBotAI::RitualToJoin, ClickRitualObject; PartyBotAI::UpdateAI).
 *
 * Map thread of the party.
 */

#ifndef MANGOS_COMMANDER_RITUAL_JOIN_H
#define MANGOS_COMMANDER_RITUAL_JOIN_H

#include "Common.h"

class TeamBotAI;

namespace Commander
{
    class PartyCommander;

    namespace RitualJoin
    {
        float constexpr JOIN_YD = 40.0f;
        uint32 constexpr GIVE_UP_MS = 45 * IN_MILLISECONDS;

        void Step(TeamBotAI* bot, PartyCommander& commander, uint32 nowMs);
    }
}

#endif
