/*
 * PartyBot Commander eyes: ritual objects a player of the team has started and that wait for
 * more hands. Facts only; who joins is the situation layer's (Situation/RitualJoin.h).
 *
 * The objects (VMaNGOS GAMEOBJECT_TYPE_SUMMONING_RITUAL, 18, without an owner): Uldaman's Altar
 * of Archaedas (133234) and Altar of the Keepers (130511), the Blackrock Altar (175706); each
 * needs `reqParticipants` (3) of one group. A user channels the object's animation spell on it
 * (GameObject::AddUniqueUse); moving or casting ends the channel and takes him off
 * (Spell.cpp RemoveUniqueUse). When enough channel, the first user casts the object's spell
 * and the object turns GO_STATE_ACTIVE. A warlock's summoning portal has an owner and is not
 * one of these (Situation/Summon.h).
 *
 * Map thread of the party.
 */

#ifndef MANGOS_COMMANDER_OPEN_RITUALS_H
#define MANGOS_COMMANDER_OPEN_RITUALS_H

#include "Common.h"
#include "ObjectGuid.h"
#include <vector>

class GameObject;
class Player;

namespace Commander
{
    struct OpenRitual
    {
        ObjectGuid object;
        uint32 entry = 0;
        ObjectGuid starter;         // a player of the team (not a bot) channelling on it
        uint32 need = 0;            // participants it needs
        uint32 have = 0;            // participants channelling now
        float x = 0.0f, y = 0.0f, z = 0.0f;
    };

    namespace OpenRituals
    {
        // Rituals players of `anchor`'s team (on its map) channel on, still short of hands.
        std::vector<OpenRitual> Of(Player* anchor);
        // `go` is such a ritual object, not done yet (not GO_STATE_ACTIVE, its spell not gone off).
        bool IsOpen(GameObject* go);
        // A helper of `member`'s team channelling on the ownerless ritual `go` lets go: the
        // ritual has gone off (GameObject::IsRitualFinished), or the player who started it
        // stopped channelling. A helper's visual channel does not end by itself (a persistent
        // altar stays), and a bot in it neither fights nor heals.
        bool ShouldLeave(GameObject* go, Player const* member);
    }
}

#endif
