/*
 * Shared bot facts (PlayerBots/Shared): how many Soul Shards a warlock keeps (user 2026-12-05:
 * by the shard spells it knows and its bag room; the bags were full of shards).
 *
 * Wanted, by the spells it knows (summoning not counted yet, user 2026-12-05):
 *   Create Soulstone (any rank)  SOULSTONE  the next stone (one per 30 min cooldown)
 *   Shadowburn (any rank)        SHADOWBURN cast only when it kills, and a kill within 5 s
 *                                gives the shard back: spares for a resist or a heal, or a
 *                                second one before the first enemy dies
 * Room: shards do not stack. A soul bag (subclass ITEM_SUBCLASS_SOUL_CONTAINER) holds only
 * shards, so its slots cost nothing: up to SOUL_BAG_FILL of them are filled whatever the
 * spells want. In the plain bags (and the backpack) shards take at most one slot in
 * PLAIN_SLOTS_PER_SHARD; the soulstone's shard comes first.
 *
 * Spare: shards in plain bags over what is kept (those in soul bags count first). Shared/
 * BagSorting treats them as trash (destroyed when room is needed, never sold: a vendor pays 0).
 *
 * Map thread of the player.
 */

#ifndef MANGOS_BOTSHARED_SOUL_SHARDS_H
#define MANGOS_BOTSHARED_SOUL_SHARDS_H

#include "Common.h"
#include <vector>

class Item;
class Player;

namespace BotShared
{
    namespace SoulShards
    {
        constexpr uint32 ITEM = 6265;
        constexpr uint32 SOULSTONE = 1;
        constexpr uint32 SHADOWBURN = 2;
        constexpr uint32 SOUL_BAG_FILL = 10;
        constexpr uint32 PLAIN_SLOTS_PER_SHARD = 10;

        // Shards to keep (header); 0 for a player that knows no shard spell and has no soul bag.
        uint32 Keep(Player const* player);
        // Shards Shadowburn must leave: the soulstone's, when it knows Create Soulstone.
        uint32 Reserved(Player const* player);
        // Shards in plain bags over Keep (header).
        std::vector<Item const*> Spare(Player const* player);
    }
}

#endif
