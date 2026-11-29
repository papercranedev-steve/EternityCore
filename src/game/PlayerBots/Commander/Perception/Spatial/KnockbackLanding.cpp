#include "Commander/Perception/Spatial/KnockbackLanding.h"
#include "Commander/Perception/Spatial/PositionField.h"
#include "Commander/Perception/Spatial/SightCache.h"
#include "Map.h"
#include "GridMap.h"
#include <algorithm>
#include <cmath>

namespace Commander
{
namespace KnockbackLanding
{
    namespace
    {
        // The FieldDir of a step of one cell (dx, dy in -1..1, not both 0).
        uint8 DirOf(int32 dx, int32 dy)
        {
            for (uint8 d = 0; d < FIELD_DIRS; ++d)
            {
                int32 sx, sy;
                PositionField::Step(d, sx, sy);
                if (sx == dx && sy == dy)
                    return d;
            }
            return FIELD_E;
        }
    }

    float LandingZ(Map const* map, float x, float y, float searchFromZ)
    {
        float const ground = map->GetHeight(x, y, searchFromZ);
        float const water = map->GetTerrain()->GetWaterLevel(x, y, searchFromZ);
        if (water > INVALID_HEIGHT && water > ground)
            return water;
        return ground;
    }

    float FallDamageShare(float fallYd)
    {
        if (fallYd < FALL_DAMAGE_MIN_YD)
            return 0.0f;
        return std::min(1.0f, std::max(0.0f, 0.018f * fallYd - 0.2426f));
    }

    Flat FlatFlight(float speedXY, float speedZ)
    {
        Flat f;
        float const vz = std::max(0.0f, speedZ);
        f.airSec = std::min(MAX_AIR_SEC, std::max(MIN_AIR_SEC, 2.0f * vz / GRAVITY));
        f.yd = std::max(0.0f, speedXY) * f.airSec;
        f.peakYd = vz * vz / (2.0f * GRAVITY);
        return f;
    }

    Landing Estimate(PositionField const& field, Position3 const& from, float angle, float speedXY, float speedZ,
                     float halfHeight, uint32& budget)
    {
        Landing out;
        int32 cx = PositionField::CellOf(from.x), cy = PositionField::CellOf(from.y);
        FieldCell const* cell = field.At(cx, cy);
        if (!cell || !cell->standable)
            return out;
        out.valid = true;
        Flat const flat = FlatFlight(speedXY, speedZ);
        float const dirX = std::cos(angle), dirY = std::sin(angle);
        float const startZ = cell->z;
        float z = startZ;
        out.idle = cell->idle;
        float flown = 0.0f;
        while (flown < flat.yd)
        {
            float const step = std::min(STEP_YD, flat.yd - flown);
            float const nx = from.x + dirX * (flown + step), ny = from.y + dirY * (flown + step);
            int32 const ncx = PositionField::CellOf(nx), ncy = PositionField::CellOf(ny);
            if (ncx != cx || ncy != cy)
            {
                FieldCell const* next = field.At(ncx, ncy);
                if (!next)
                {
                    out.unknown = true;
                    break;
                }
                uint8 const dir = DirOf(std::max(-1, std::min(1, ncx - cx)), std::max(-1, std::min(1, ncy - cy)));
                if (cell->links & (1 << dir))
                    z = next->z;
                else
                {
                    Position3 a = field.CenterOf(cx, cy);
                    a.z = z;
                    Position3 const b = field.CenterOf(ncx, ncy);
                    SightCache::KnockEdge edge;
                    if (!field.sight || !field.sight->Knock(a, b, halfHeight, edge, budget))
                    {
                        out.unknown = true;
                        break;
                    }
                    if (edge.wall)
                    {
                        out.wall = true;
                        break;
                    }
                    if (!edge.hasGround || edge.groundZ < z - MAX_GROUND_STEP_YD)
                    {
                        // Over the edge: it comes down below, the rest of the flight not followed.
                        out.ledge = true;
                        z = edge.hasGround ? edge.groundZ : z - NO_GROUND_DROP_YD;
                        flown += step;
                        out.idle |= next->idle;
                        break;
                    }
                    // Open (a rail below its middle, a crate the walk goes round): on.
                    z = edge.groundZ;
                }
                cell = next;
                cx = ncx;
                cy = ncy;
                out.idle |= cell->idle;
            }
            flown += step;
        }
        out.flownYd = flown;
        out.at.x = from.x + dirX * flown;
        out.at.y = from.y + dirY * flown;
        out.at.z = z;
        out.fallYd = std::max(0.0f, startZ + flat.peakYd - z);
        return out;
    }
}
}
