/*
 * PartyBot Commander layer 1 (perception), spatial: what a player sees on his screen (user
 * 2026-12-05: the companions following behind him fell behind the camera, off his screen).
 *
 * The server does not know the client's camera. Assumed: it is CAMERA_BACK_YD behind the
 * character along his facing (a moving player turns with the mouse, the camera with him),
 * looks HALF_FOV to either side, and pitched down it shows the ground from SEEN_BEHIND_YD
 * behind the character on, up to VIEW_YD from him. Height is left out.
 * Inside() is how many yards a point is within that area (negative: outside by that much), so
 * a caller can keep a margin from the screen's edge.
 *
 * Facts only; any thread that may read the viewer's position.
 */

#ifndef MANGOS_COMMANDER_PLAYER_VIEW_H
#define MANGOS_COMMANDER_PLAYER_VIEW_H

#include "Common.h"

class Player;
class Unit;

namespace Commander
{
namespace PlayerView
{
    constexpr float CAMERA_BACK_YD = 10.0f;
    constexpr float HALF_FOV = 0.8f;            // radians, about 46 degrees
    constexpr float SEEN_BEHIND_YD = 6.0f;
    constexpr float VIEW_YD = 45.0f;

    // Yards (x, y) lies within what `viewer` sees; negative: outside by that much.
    float Inside(Unit const* viewer, float x, float y);

    // A person plays `player` (not a bot): whose screen counts.
    bool IsWatched(Player const* player);
}
}

#endif
