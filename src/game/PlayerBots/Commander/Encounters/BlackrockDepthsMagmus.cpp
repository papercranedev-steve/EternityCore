/*
 * Magmus module (header comment: script, the statues, the door pocket, limits).
 */

#include "Commander/Encounters/BlackrockDepthsMagmus.h"
#include "Commander/Encounters/EncounterHelpers.h"
#include "Commander/Perception/Spatial/HazardZones.h"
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
        l.tankAt.z = TANK_AT_Z;
        l.rangedAt.x = RANGED_AT_X;
        l.rangedAt.y = RANGED_AT_Y;
        l.rangedAt.z = RANGED_AT_Z;
        for (PartyMemberFacts const& m : world.party)
            if (m.alive && !m.isPet)
                l.points += Value::Points(world, GOUT_TICK * GOUT_TICKS);
        return l;
    }

    // Header "Facts": every statue's circle, for every role, the whole fight.
    void BlackrockDepthsMagmus::AddFacts(WorldModel& world)
    {
        for (uint32 i = 0; i < STATUE_COUNT; ++i)
        {
            ScriptedHazard h;
            h.spellId = SPELL_GOUT_TICK;
            h.center.x = STATUE_X[i];
            h.center.y = STATUE_Y[i];
            h.center.z = STATUE_Z;
            h.hasCenter = true;
            h.level = STATUE_LEVEL;
            h.intervalSec = GOUT_INTERVAL_SEC;
            h.roles = HAZARD_HEALER | HAZARD_RANGED | HAZARD_MELEE | HAZARD_TANK;
            world.scriptedHazards.push_back(h);
        }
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
