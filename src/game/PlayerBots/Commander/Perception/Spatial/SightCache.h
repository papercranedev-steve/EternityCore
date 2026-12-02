/*
 * PartyBot Commander layer 1 (eyes): line of sight from a position field cell to a target,
 * kept for the fight and shared by the stance modules (2026-11-14,
 * stockade-20261114-224312: the mage's 48 sight checks per tick went to the same nearest cells
 * behind the corridor wall; the cells that saw into the prisoners' cell were never reached).
 *
 * Heights as Spell::CheckCast (WorldObject::IsWithinLOSInMap): from the viewer's collision
 * height above `from`, to TARGET_HEIGHT above the target's feet (GetLosCheckPosition). The
 * stance modules checked eye to eye at 2 yd before; the spell's line is lower and could
 * disagree at a doorway.
 *
 * Cells(viewer, from, to, budget): from the centre of `from`'s field cell (at from.z) to the
 * centre of `to`'s cell (at to.z). The answer is kept per pair of cells; it is checked again
 * when either height differs by more than Z_TOLERANCE (another floor), the viewer's height
 * step differs, or it is older than KEEP_MS (a door opened). A check not kept costs one of
 * `budget`; with none left the answer is Unknown (the caller decides which side that is).
 * Live(viewer, from, to): the same line now, exact positions, nothing kept: the final check
 * of the spot a module takes.
 *
 * LiveFromCell(viewer, cell, to): Live from the ground the viewer will stand on at a cell.
 *
 * Point(eyeHeight, from, to, budget) / LivePoint(eyeHeight, from, to): the line of a spell cast
 * at a point (a ground area spell, TeamBotAI::CanTryToCastSpellAt -> WorldObject::IsWithinLOS):
 * from `eyeHeight` above `from` to POINT_HEIGHT above `to`, on the map of the last build
 * (SetMap, PositionFieldBuilder). For the brain, which has positions and no units
 * (2026-11-29, rivendare-20261129-011514: the area phase planned a Blizzard from a spot that
 * did not see its centre; the cast check refused it for 21 s and the mage cast nothing).
 * Point keeps its answers per pair of cells like Cells (its own table: another target height).
 *
 * Aggro(eyeHeight, from, to, budget): the line of a creature's proximity aggro (AggroRange.h)
 * from a point it will stand on, for the patrol zone (PatrolZone.h, user 2026-12-02: a patrol
 * does not aggro through a wall). Kept like Point, its own table.
 *
 * Knock(a, b, height, budget): a knockback flight across an edge the field does not link, a wall
 * or the ground beyond (KnockbackLanding.h), kept per pair of cells.
 *
 * PathFailed / MarkPathFailed: a short memo of failed path checks (below), kept here since the
 * same modules use it on the same cells. StandFailed / MarkStandFailed: the same for a cell the
 * bot stood on and did not see the target from.
 *
 * Owned by PositionFieldBuilder (kept across builds, dropped with the field), reached through
 * PositionField::sight. Map thread of the party.
 */

#ifndef MANGOS_COMMANDER_SIGHT_CACHE_H
#define MANGOS_COMMANDER_SIGHT_CACHE_H

#include "Commander/Perception/WorldModel.h"
#include <unordered_map>
#include <vector>

class Unit;
class Map;

namespace Commander
{
    class SightCache
    {
    public:
        static constexpr float TARGET_HEIGHT = 1.0f;
        static constexpr float Z_TOLERANCE = 1.0f;
        static constexpr float EYE_STEP = 0.25f;
        static constexpr uint32 KEEP_MS = 30 * 1000;
        static constexpr size_t MAX_ENTRIES = 60000;

        enum class Sight : uint8 { Unknown, Yes, No };

        static bool Live(Unit const* viewer, Position3 const& from, Position3 const& to);
        // Live from where the viewer will stand on a field cell: the cell's z is the navmesh's,
        // the bot stands on the ground (Map::GetHeight, within STAND_Z_TOLERANCE of the cell).
        // On a grazing line the two disagreed (stockade-20261125-221620: the hunters on the
        // ramp below the platform walked between two cells for 8 s, each seen from the other).
        static constexpr float STAND_Z_TOLERANCE = 1.0f;
        static bool LiveFromCell(Unit const* viewer, Position3 const& cell, Position3 const& to);
        Sight Cells(Unit const* viewer, Position3 const& from, Position3 const& to, uint32& budget);

        // A spell at a point (header). WorldObject::IsWithinLOS's default target height.
        static constexpr float POINT_HEIGHT = 2.0f;
        void SetMap(Map const* map);
        bool LivePoint(float eyeHeight, Position3 const& from, Position3 const& to) const;
        Sight Point(float eyeHeight, Position3 const& from, Position3 const& to, uint32& budget);

        // A creature's proximity aggro line (header "Aggro"): from `eyeHeight` above the ground
        // at `from` (a patrol's track point: its height is interpolated between waypoints, so
        // the ground within FROM_GROUND_YD of it is taken; a line started under a hill saw
        // nothing) to AGGRO_TARGET_HEIGHT above `to` (WorldObject::GetLosCheckPosition), on the
        // map of the last build. Kept per pair of cells in its own table.
        // Without `budget`: AGGRO_QUERY_BUDGET checks per build (SetMap), for readers with
        // no budget of their own (PatrolZone).
        static constexpr float AGGRO_TARGET_HEIGHT = 1.0f;
        static constexpr float FROM_GROUND_YD = 3.0f;
        static constexpr uint32 AGGRO_QUERY_BUDGET = 200;
        Sight Aggro(float eyeHeight, Position3 const& from, Position3 const& to, uint32& budget);
        Sight Aggro(float eyeHeight, Position3 const& from, Position3 const& to) { return Aggro(eyeHeight, from, to, m_aggroQueries); }

        // The walk of `walker` to the cell of `to` failed SafeRoute::PathIsSafe (`tight`: on the
        // hard line) within PATH_FAIL_MS, from the cell it stands in now. The stance modules
        // check the path on a few cells per tick; without this the same failing cells came
        // first every tick (stockade-20261115-000917). Moving to another cell, or the time,
        // lets it be tried again (an idle creature walked off).
        static constexpr uint32 PATH_FAIL_MS = 3000;
        bool PathFailed(Unit const* walker, Position3 const& to, bool tight) const;
        void MarkPathFailed(Unit const* walker, Position3 const& to, bool tight);

        // `viewer` stood on the cell of `spot` and its Live line to the cell of `target` failed,
        // within STAND_FAIL_MS. The search checks a cell from afar; standing there is the
        // final answer, so the cell is not taken again for that target (the same loop as
        // above, whatever made the two checks disagree). The target moving to another cell,
        // or the time, lets it be tried again.
        static constexpr uint32 STAND_FAIL_MS = 10000;
        bool StandFailed(Unit const* viewer, Position3 const& spot, Position3 const& target) const;
        // From where `viewer` stands now.
        void MarkStandFailed(Unit const* viewer, Position3 const& target);

        // A knockback flight across the edge from the cell of `a` to the neighbour cell of `b`
        // that the field does not link (KnockbackLanding::Estimate, tank knockback doc
        // 2026-11-14-tank-fight-spot.md 18): a level line `height` above a.z between the two
        // centres hits a wall (Map::GetLosHitPosition: vmaps and dynamic objects, the flight's
        // own check in Behaviors/Movement/Knockback), else the ground under b
        // (KnockbackLanding::LandingZ, searched from a.z + its MAX_GROUND_STEP_YD; none: a
        // drop into nothing). Kept per pair of cells like Cells (KEEP_MS, Z_TOLERANCE on a.z).
        // False: not known (no map yet, or `budget` spent).
        struct KnockEdge
        {
            bool wall = false;
            bool hasGround = false;
            float groundZ = 0.0f;
        };
        bool Knock(Position3 const& a, Position3 const& b, float height, KnockEdge& out, uint32& budget);

    private:
        struct KnockEntry
        {
            float fromZ = 0.0f;
            uint32 atMs = 0;
            uint8 height = 0;
            KnockEdge edge;
        };
        std::unordered_map<uint64, KnockEntry> m_knocks;
        uint32 m_knocksMapId = 0;

        struct StandFail
        {
            uint64 viewer = 0;      // ObjectGuid raw
            int32 atX = 0, atY = 0, targetX = 0, targetY = 0;
            uint32 atMs = 0;
        };
        std::vector<StandFail> m_standFails;

        struct PathFail
        {
            uint64 walker = 0;      // ObjectGuid raw
            int32 fromX = 0, fromY = 0, toX = 0, toY = 0;
            bool tight = false;
            uint32 atMs = 0;
        };
        std::vector<PathFail> m_pathFails;

        struct Entry
        {
            float fromZ = 0.0f;
            float toZ = 0.0f;
            uint32 atMs = 0;
            uint8 eye = 0;
            bool sees = false;
        };
        std::unordered_map<uint64, Entry> m_entries;
        uint32 m_mapId = 0;
        std::unordered_map<uint64, Entry> m_points;
        std::unordered_map<uint64, Entry> m_aggro;
        uint32 m_aggroQueries = 0;
        Map const* m_map = nullptr;
        uint32 m_pointsMapId = 0;

        // A kept answer of `table` for the pair of cells, or Unknown when there is none.
        Sight Kept(std::unordered_map<uint64, Entry> const& table, uint64 key, uint8 eye,
                   Position3 const& from, Position3 const& to, uint32 now) const;
        static void Keep(std::unordered_map<uint64, Entry>& table, uint64 key, uint8 eye,
                         Position3 const& from, Position3 const& to, uint32 now, bool sees);
    };
}

#endif
