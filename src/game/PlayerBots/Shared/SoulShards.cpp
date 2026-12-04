#include "Shared/SoulShards.h"
#include "Shared/Inventory.h"
#include "Bag.h"
#include "Item.h"
#include "ItemPrototype.h"
#include "Player.h"
#include <algorithm>
#include <initializer_list>

namespace BotShared
{
namespace SoulShards
{
    namespace
    {
        // Create Soulstone (Minor, Lesser, -, Greater, Major).
        std::initializer_list<uint32> const CREATE_SOULSTONE = { 693, 20752, 20755, 20756, 20757 };
        // Shadowburn ranks 1-6 (rank 1 is the talent).
        std::initializer_list<uint32> const SHADOWBURN_RANKS = { 17877, 18867, 18868, 18869, 18870, 18871 };

        bool KnowsAny(Player const* player, std::initializer_list<uint32> spells)
        {
            return std::any_of(spells.begin(), spells.end(), [player](uint32 id) { return player->HasSpell(id); });
        }

        bool IsSoulBag(ItemPrototype const* proto)
        {
            return proto && proto->Class == ITEM_CLASS_CONTAINER && proto->SubClass == ITEM_SUBCLASS_SOUL_CONTAINER;
        }

        struct Slots
        {
            uint32 plain = 0;   // the backpack and the plain bags
            uint32 soul = 0;
        };

        Slots CountSlots(Player const* player)
        {
            Slots s;
            s.plain = INVENTORY_SLOT_ITEM_END - INVENTORY_SLOT_ITEM_START;
            for (uint8 i = INVENTORY_SLOT_BAG_START; i < INVENTORY_SLOT_BAG_END; ++i)
            {
                Item const* bag = player->GetItemByPos(INVENTORY_SLOT_BAG_0, i);
                ItemPrototype const* proto = bag ? bag->GetProto() : nullptr;
                if (!proto || proto->Class != ITEM_CLASS_CONTAINER)
                    continue;
                if (IsSoulBag(proto))
                    s.soul += proto->ContainerSlots;
                else if (proto->SubClass == ITEM_SUBCLASS_CONTAINER)
                    s.plain += proto->ContainerSlots;
            }
            return s;
        }

        bool InSoulBag(Player const* player, Item const* item)
        {
            uint8 const bagSlot = item->GetBagSlot();
            if (bagSlot == INVENTORY_SLOT_BAG_0)
                return false;
            Item const* bag = player->GetItemByPos(INVENTORY_SLOT_BAG_0, bagSlot);
            return bag && IsSoulBag(bag->GetProto());
        }
    }

    uint32 Keep(Player const* player)
    {
        uint32 const wanted = (KnowsAny(player, CREATE_SOULSTONE) ? SOULSTONE : 0) +
                              (KnowsAny(player, SHADOWBURN_RANKS) ? SHADOWBURN : 0);
        Slots const slots = CountSlots(player);
        uint32 const room = slots.soul + slots.plain / PLAIN_SLOTS_PER_SHARD;
        return std::max(std::min(wanted, room), std::min(slots.soul, SOUL_BAG_FILL));
    }

    uint32 Reserved(Player const* player)
    {
        return std::min(KnowsAny(player, CREATE_SOULSTONE) ? SOULSTONE : 0, Keep(player));
    }

    std::vector<Item const*> Spare(Player const* player)
    {
        std::vector<Item const*> plain;
        uint32 inSoulBags = 0;
        for (Item const* item : Inventory::BagItems(player))
        {
            if (item->GetEntry() != ITEM)
                continue;
            if (InSoulBag(player, item))
                inSoulBags += item->GetCount();
            else
                plain.push_back(item);
        }
        uint32 const keep = Keep(player);
        uint32 kept = std::min(inSoulBags, keep);
        std::vector<Item const*> spare;
        for (Item const* item : plain)
        {
            if (kept < keep)
                kept += item->GetCount();
            else
                spare.push_back(item);
        }
        return spare;
    }
}
}
