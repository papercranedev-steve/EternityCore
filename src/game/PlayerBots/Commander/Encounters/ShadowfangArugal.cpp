/*
 * Archmage Arugal module (header comment: script, the classic play, layout, doctrine).
 */

#include "Commander/Encounters/ShadowfangArugal.h"
#include "Commander/Encounters/EncounterHelpers.h"
#include "Commander/Perception/Spatial/SafeRoute.h"
#include "Commander/Perception/WorldModel.h"

namespace Commander
{
    bool ShadowfangArugal::Matches(WorldModel const& world, uint32 mapId) const
    {
        return mapId == MAP_ID && EncounterHelpers::HasEnemyEntry(world, NPC_ARUGAL);
    }

    void ShadowfangArugal::OnReset()
    {
        *this = ShadowfangArugal();
    }

    bool ShadowfangArugal::OnLedge(EnemyFacts const& e)
    {
        Position3 a;
        a.x = LEDGE_A_X;
        a.y = LEDGE_A_Y;
        Position3 b;
        b.x = LEDGE_B_X;
        b.y = LEDGE_B_Y;
        return SafeRoute::Distance2d(e.pos, a) <= AT_POINT_YD || SafeRoute::Distance2d(e.pos, b) <= AT_POINT_YD;
    }

    void ShadowfangArugal::ShapeDoctrine(WorldModel const& world, TeamPlan& plan)
    {
        EnemyFacts const* boss = EncounterHelpers::FindEnemyByEntry(world, NPC_ARUGAL);
        if (!boss || !OnLedge(*boss))
        {
            m_ledgeNoted = false;
            return;
        }
        plan.doctrine.Enemy(boss->guid).stamps |= STAMP_NO_MELEE;
        if (!m_ledgeNoted)
        {
            m_ledgeNoted = true;
            Note("Arugal on a ledge: no melee, wait for him on his platform.");
        }
    }

    void ShadowfangArugal::Layout(WorldModel const& world, BossLayout& out) const
    {
        EnemyFacts const* boss = EncounterHelpers::FindEnemyByEntry(world, NPC_ARUGAL);
        if (!boss)
            return;
        out.active = true;
        out.boss = boss->guid;
        out.tankAt.x = SPAWN_X;
        out.tankAt.y = SPAWN_Y;
        out.tankAt.z = SPAWN_Z;
        out.rangedAt.x = RANGED_AT_X;
        out.rangedAt.y = RANGED_AT_Y;
        out.rangedAt.z = RANGED_AT_Z;
    }
}
