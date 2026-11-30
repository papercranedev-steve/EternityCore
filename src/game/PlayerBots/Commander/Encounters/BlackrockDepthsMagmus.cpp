/*
 * Magmus module (header comment: script, the statues, the door pocket, limits).
 */

#include "Commander/Encounters/BlackrockDepthsMagmus.h"
#include "Commander/Encounters/EncounterHelpers.h"
#include "Commander/Perception/Values/ValueModel.h"
#include "Commander/Perception/WorldModel.h"

namespace Commander
{
    bool BlackrockDepthsMagmus::Matches(WorldModel const& world, uint32 mapId) const
    {
        return mapId == MAP_ID && EncounterHelpers::HasEnemyEntry(world, NPC_MAGMUS);
    }

    BossLayout BlackrockDepthsMagmus::Places(WorldModel const& world, ObjectGuid boss)
    {
        BossLayout l;
        l.active = true;
        l.boss = boss;
        l.tankAt.x = TANK_AT_X;
        l.tankAt.y = TANK_AT_Y;
        l.tankAt.z = FLOOR_Z;
        l.rangedAt.x = RANGED_AT_X;
        l.rangedAt.y = RANGED_AT_Y;
        l.rangedAt.z = FLOOR_Z;
        for (PartyMemberFacts const& m : world.party)
            if (m.alive && !m.isPet)
                l.points += Value::Points(world, GOUT_TICK * GOUT_TICKS);
        return l;
    }

    void BlackrockDepthsMagmus::BeforePull(WorldModel const& world, std::vector<BossPrep>& out) const
    {
        for (PackFacts const& pack : world.packs)
            for (PackCreature const& c : pack.members)
                if (c.entry == NPC_MAGMUS)
                {
                    BossPrep prep;
                    prep.boss = c.guid;
                    prep.bossPos = c.pos;
                    prep.layout = Places(world, c.guid);
                    out.push_back(prep);
                    return;
                }
    }

    void BlackrockDepthsMagmus::Layout(WorldModel const& world, BossLayout& out) const
    {
        if (EnemyFacts const* boss = EncounterHelpers::FindEnemyByEntry(world, NPC_MAGMUS))
            out = Places(world, boss->guid);
    }
}
