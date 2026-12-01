#include "Population/DrillGround.h"
#include "Population/CityPopulation.h"
#include "Population/FieldSpots.h"
#include "GridMap.h"
#include "Map.h"
#include "Utilities/Random.h"
#include <algorithm>
#include <cmath>

namespace Population
{
namespace DrillGrounds
{
    namespace
    {
        // The instructor this far from the start spot.
        float const INSTRUCTOR_MIN_YD = 13.0f, INSTRUCTOR_MAX_YD = 30.0f;
        // The front rank this far in front of him, the next one behind it; side by side this far apart.
        float const FRONT_YD = 4.5f, RANK_GAP_YD = 2.2f, FILE_GAP_YD = 2.0f;
        // No rank spot this close to the start spot (new characters appear there).
        float const START_CLEAR_YD = 4.0f;
        // Ground of the ranks: this far above or below his feet at most.
        float const FLAT_YD = 2.5f;
        float const MOB_CLEAR_YD = 30.0f;
        uint32 const TRIES = 30;

        float Dist2d(float ax, float ay, float bx, float by)
        {
            return std::sqrt((ax - bx) * (ax - bx) + (ay - by) * (ay - by));
        }

        bool Clear(float x, float y, std::vector<KeepAway> const& keepAway)
        {
            for (KeepAway const& k : keepAway)
                if (Dist2d(x, y, k.x, k.y) < k.yd)
                    return false;
            return true;
        }

        // The ranks in front of `at` looking along `angle`; false when a spot is not on the ground
        // or too near something of the camp.
        bool Ranks(Map* map, Waypoint const& at, float angle, uint32 count, float startX, float startY,
                   std::vector<KeepAway> const& keepAway, std::vector<Waypoint>& out)
        {
            out.clear();
            uint32 const files = (count + 1) / 2;
            float const ax = std::cos(angle), ay = std::sin(angle);
            float const sx = -ay, sy = ax;      // to his left
            for (uint32 i = 0; i < count; ++i)
            {
                uint32 const rank = i / files;
                uint32 const inRank = rank == 0 ? files : count - files;
                float const along = FRONT_YD + float(rank) * RANK_GAP_YD;
                float const side = (float(i % files) - float(inRank - 1) / 2.0f) * FILE_GAP_YD;
                Waypoint w;
                w.x = at.x + ax * along + sx * side;
                w.y = at.y + ay * along + sy * side;
                w.z = map->GetHeight(w.x, w.y, at.z + 4.0f);
                if (w.z <= INVALID_HEIGHT || std::fabs(w.z - at.z) > FLAT_YD ||
                    Dist2d(w.x, w.y, startX, startY) < START_CLEAR_YD || !Clear(w.x, w.y, keepAway) ||
                    !map->isInLineOfSight(at.x, at.y, at.z + 2.0f, w.x, w.y, w.z + 1.5f))
                    return false;
                // All facing him the same way (a formation, not a crowd).
                w.faceX = w.x - ax * 5.0f;
                w.faceY = w.y - ay * 5.0f;
                out.push_back(w);
            }
            return true;
        }
    }

    bool Plan(Map* map, uint32 mapId, float x, float y, float z, uint32 count, FieldSpots& creatures,
              std::vector<KeepAway> const& keepAway, DrillGround& out)
    {
        out = DrillGround();
        if (!map || !count)
            return false;

        CityAnchor start;
        start.x = x;
        start.y = y;
        start.z = z;

        float bestClear = -1.0f;
        for (uint32 tries = 0; tries < TRIES && bestClear < MOB_CLEAR_YD; ++tries)
        {
            start.o = frand(0.0f, 2.0f * float(M_PI));
            Waypoint at;
            if (!CityDirector::PickStandSpot(map, start, INSTRUCTOR_MIN_YD, INSTRUCTOR_MAX_YD, float(M_PI), at) ||
                !Clear(at.x, at.y, keepAway))
                continue;
            // The ranks towards the start spot (else beside him, else behind him).
            float const towardStart = std::atan2(y - at.y, x - at.x);
            for (float turn : { 0.0f, float(M_PI) / 2.0f, -float(M_PI) / 2.0f, float(M_PI) })
            {
                float const angle = towardStart + turn;
                std::vector<Waypoint> ranks;
                if (!Ranks(map, at, angle, count, x, y, keepAway, ranks))
                    continue;
                float const midX = at.x + std::cos(angle) * (FRONT_YD + RANK_GAP_YD / 2.0f);
                float const midY = at.y + std::sin(angle) * (FRONT_YD + RANK_GAP_YD / 2.0f);
                float clear = MOB_CLEAR_YD;
                for (FieldSpot const* mob : creatures.Around(mapId, midX, midY, 0.0f, MOB_CLEAR_YD))
                    clear = std::min(clear, Dist2d(mob->x, mob->y, midX, midY));
                if (clear > bestClear)
                {
                    bestClear = clear;
                    out.ready = true;
                    out.instructor = at;
                    out.instructor.faceX = midX;
                    out.instructor.faceY = midY;
                    out.ranks = std::move(ranks);
                }
                break;
            }
        }
        // The classes mixed through the ranks (slots come class by class).
        for (size_t i = out.ranks.size(); i > 1; --i)
            std::swap(out.ranks[i - 1], out.ranks[urand(0, uint32(i - 1))]);
        return out.ready;
    }
}
}
