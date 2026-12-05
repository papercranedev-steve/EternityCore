#include "Commander/Perception/Spatial/PlayerView.h"
#include "TeamBotAI.h"
#include "Player.h"
#include <algorithm>
#include <cmath>

namespace Commander
{
namespace PlayerView
{
    float Inside(Unit const* viewer, float x, float y)
    {
        float const o = viewer->GetOrientation();
        float const fx = std::cos(o), fy = std::sin(o);
        // From the camera: f along his facing, s to the side.
        float const rx = x - (viewer->GetPositionX() - CAMERA_BACK_YD * fx);
        float const ry = y - (viewer->GetPositionY() - CAMERA_BACK_YD * fy);
        float const f = rx * fx + ry * fy;
        float const s = std::fabs(-rx * fy + ry * fx);
        // (the distance to the edge of the view, positive inside)
        float const edge = f * std::sin(HALF_FOV) - s * std::cos(HALF_FOV);
        float const front = f - (CAMERA_BACK_YD - SEEN_BEHIND_YD);
        float const reach = VIEW_YD - viewer->GetDistance2d(x, y);
        return std::min(edge, std::min(front, reach));
    }

    bool IsWatched(Player const* player)
    {
        return player && !(player->AI() && dynamic_cast<TeamBotAI const*>(player->AI()));
    }
}
}
