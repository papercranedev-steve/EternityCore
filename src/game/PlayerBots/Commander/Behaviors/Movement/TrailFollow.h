/*
 * PartyBot Commander layer 3 (cerebellum) with its hands: follow the leader the way he went
 * (user, 2026-11-15). MoveFollow walks the navmesh path; after a shortcut the navmesh does not
 * know (the Gnomeregan drop to the lower level, the Blackrock Depths window jump into the lava)
 * it walks a long detour or finds no path, and out of combat the bot is teleported only at
 * 100 yd. The leader's recorded trail (Perception/Spatial/LeaderTrail.h) is copied instead.
 *
 * Consider (bot update, in place of the follow spot check while the bot follows: no victim,
 * no stance control, no movement hold), at most every CHECK_EVERY_MS, only when the bot is
 * CHECK_FROM_YD or more from the leader:
 *   - the trail ends within TRAIL_END_YD of the leader, the leader stands on the ground (not in
 *     the air, alive, no transport), neither is on a transport;
 *   - the navmesh path to the leader: none (NOPATH / INCOMPLETE) = length infinite;
 *   - the trail way: a walk to an entry point (trail points within ENTRY_RADIUS_YD, the
 *     MAX_ENTRY_CHECKS with the least straight distance + trail left checked with a navmesh
 *     path that reaches them) + the trail from there;
 *   - taken when the path is DETOUR_RATIO times the trail way and DETOUR_MIN_SAVED_YD longer;
 *   - not through lava (a point the leader stood in lava at) below MAGMA_MIN_HEALTH_PCT health:
 *     the bot waits (the leader may not be fit for the way he went: he may heal on the other
 *     side, or die there, then there is nothing to follow: the leader must be alive).
 * Walk (Update every frame): one spline per leg, MotionMaster idle, as a client would go:
 *   Approach  navmesh path to the entry point (when farther than ON_TRAIL_YD);
 *   Run       straight through the recorded Ground / Swim points up to the next Takeoff (at
 *             most MAX_LEG_POINTS), no pathfinding;
 *   Jump      Takeoff -> Land of a jump the leader made (TrailPoint::jumped): a client's jump, no
 *             spline (the 1.12 spline has no arc: the bot flew straight). MSG_MOVE_JUMP with
 *             the real jump speed up (JumpCast::JUMP_Z_SPEED), the way to the landing at the
 *             speed that lands there on time (the descent through the landing's height), the
 *             position every frame along that arc (as JumpCast) and a MSG_MOVE_HEARTBEAT every
 *             JUMP_BEAT_MS (what the clients around draw it by), MSG_MOVE_FALL_LAND on the
 *             landing point. A landing the jump cannot reach (higher than its top) falls to
 *             the Fall leg's straight spline.
 *   Fall      Takeoff -> Land of a walk off an edge as a falling spline (MoveSplineInit::SetFall:
 *             the fall elevation), or straight when the landing is not lower. Under a
 *             movement hold (owner SOURCE) for its duration: nothing starts a follow or chase
 *             in the air, and the bot update returns at once (IsFalling: a cast's StopMoving
 *             would leave it hanging). A spline takes no fall damage; the leader did.
 *             (a Jump leg holds and returns the same way)
 * Ends at the trail's end (the original follow goes on), when another movement generator or
 * module takes the bot, a victim, stance control or a cast that moving breaks comes (not in
 * the air: the hearthstone with the leader's, Companions/Travel/HearthAlong), the bot cannot move
 * freely, is not where the leg ended (LEG_END_YD), or after the walk's time twice + 5 s.
 * Team mates on the same trail go one after another (QUEUE_GAP_YD), not on top of each other.
 *
 * Map thread of the bot.
 */

#ifndef MANGOS_COMMANDER_TRAIL_FOLLOW_H
#define MANGOS_COMMANDER_TRAIL_FOLLOW_H

#include "Common.h"
#include "ObjectGuid.h"
#include "Commander/Perception/Spatial/LeaderTrail.h"
#include <vector>

class TeamBotAI;
class Player;

namespace Commander
{
    // Per bot (TeamBotAI member). Plain data.
    struct TrailFollowState
    {
        enum class Leg : uint8 { None, Approach, Run, Fall, Jump };

        // A Jump leg's flight (no spline: the position every frame, as a client's jump).
        bool jumpActive = false;
        Position3 jumpFrom;
        Position3 jumpTo;
        float jumpFacing = 0.0f;
        float jumpSpeedXY = 0.0f;
        float jumpSec = 0.0f;
        uint32 jumpStartMs = 0;
        uint32 jumpBeatMs = 0;          // the last heartbeat sent in the air

        bool active = false;
        std::vector<TrailPoint> route;  // the trail from the entry point on
        size_t next = 0;                // the first route point no leg has gone to yet
        Leg leg = Leg::None;
        Position3 legEnd;
        ObjectGuid leader;
        uint32 nextCheckMs = 0;
        uint32 deadlineMs = 0;
    };

    namespace TrailFollow
    {
        constexpr char const* SOURCE = "trail";

        constexpr float CHECK_FROM_YD = 15.0f;
        constexpr uint32 CHECK_EVERY_MS = 1000;
        constexpr float TRAIL_END_YD = 8.0f;
        constexpr float ENTRY_RADIUS_YD = 30.0f;
        constexpr uint32 MAX_ENTRY_CHECKS = 4;
        constexpr float ON_TRAIL_YD = 2.0f;
        constexpr float DETOUR_RATIO = 1.5f;
        constexpr float DETOUR_MIN_SAVED_YD = 15.0f;
        constexpr float MAGMA_MIN_HEALTH_PCT = 60.0f;
        constexpr size_t MAX_LEG_POINTS = 40;      // MONSTER_MOVE packs offsets: keep legs short
        constexpr float LEG_END_YD = 3.0f;
        constexpr float FALL_MIN_DROP_YD = 1.0f;
        constexpr float JUMP_MIN_YD = 0.5f;        // a shorter jump (straight up) is a plain leg
        // The 1.14 client moves another player only by the packets it gets: with the jump packet
        // and the landing alone it played the jump in place and the bot appeared at the landing
        // (user 2026-11-30). A client sends a heartbeat every 500 ms; the arc is short, so this
        // one is faster.
        constexpr uint32 JUMP_BEAT_MS = 50;
        // The queue: two bots standing together started the same trail in the same second and
        // ran on top of each other along it (Wildfire and Darriey, user 2026-12-04). A bot waits
        // while a team mate walking the same leader's trail is within QUEUE_GAP_YD of its entry
        // point, or still walks to an entry within QUEUE_GAP_YD of it (Approach); it checks
        // again every QUEUE_RECHECK_MS (the original follow goes on meanwhile). Same speed:
        // the gap stays.
        constexpr float QUEUE_GAP_YD = 3.5f;
        constexpr uint32 QUEUE_RECHECK_MS = 200;

        // Bot update while following. True: walking the trail (no MoveFollow, no follow spot check).
        bool Consider(TeamBotAI* bot, TrailFollowState& state, Player const* leader);

        // Every frame from PartyBotAI::UpdateAI.
        void Update(TeamBotAI* bot, TrailFollowState& state);

        // In a Fall leg's spline or a Jump leg's flight: the bot update does nothing (a cast stops
        // the spline in the air).
        bool IsFalling(Player const* me, TrailFollowState const& state);

        // Player commands (TeamBotAI::ClearMovementHold): stops the walk where the bot is.
        void Stop(TeamBotAI* bot, TrailFollowState& state);
    }
}

#endif
