#include "Commander/Encounters/UldamanArchaedas.h"
#include "Commander/Encounters/EncounterHelpers.h"

namespace Commander
{
    bool UldamanArchaedas::Matches(WorldModel const& world, uint32 mapId) const
    {
        return mapId == MAP_ID && EncounterHelpers::HasEnemyEntry(world, NPC_ARCHAEDAS);
    }

    bool UldamanArchaedas::IsMinion(uint32 entry)
    {
        // Custodian, Guardian, Hallshaper, Vault Warder.
        return entry == 7309 || entry == 7076 || entry == 7077 || entry == 10120;
    }

    void UldamanArchaedas::AddFacts(WorldModel& world)
    {
        EnemyFacts const* boss = EncounterHelpers::FindEnemyByEntry(world, NPC_ARCHAEDAS);
        if (!boss || !boss->health)
            return;
        ObjectGuid const guid = boss->guid;
        for (EnemyFacts& e : world.enemies)
            if (IsMinion(e.entry))
                e.vanishesWith = guid;
    }
}
