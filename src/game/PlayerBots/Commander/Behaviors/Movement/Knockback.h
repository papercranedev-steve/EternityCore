/*
 * PartyBot Commander layer 4 (hands): flying back from a knockback (Arcane Blast, Wing Buffet,
 * Thermaplugg's Knock Away, ...).
 *
 * A knockback (Unit::KnockBack) only tells the controlling client how fast to fly
 * (SMSG_MOVE_KNOCK_BACK); the client moves the character. A bot has no client, so it stayed
 * where it stood and only lost its cast (user 2026-11-29: Prince Tortheldrin's Arcane Blast did
 * nothing to a bot tank). Unit::KnockBack hands a bot to its AI (PlayerAI::MoveKnockedBack), and
 * this flies it as a client would, the way JumpCast moves a jump:
 *   Order: stop every other walk (spline, Backpedal, TrailFollow, JumpCast), a movement hold
 *   for the flight, MOVEFLAG_JUMPING with the knockback as the jump info (direction,
 *   horizontal speed, z speed sent negative as a client does) and MSG_MOVE_KNOCK_BACK to the
 *   clients around, as they get it for a client's knockback, so they draw the flight (a plain
 *   MSG_MOVE_JUMP showed none); the orientation is kept (it flies backwards, facing the caster).
 *   Update, every frame: Player::SetPosition at x0 + v t along the direction and
 *   z0 + vz t - g t^2 / 2. A wall (vmaps and dynamic objects between the last and the new point,
 *   at half its height) stops the horizontal part where the body touches it: the body is a
 *   circle of its bounding radius (a client collides with its width, the centre alone went half
 *   into walls hit at a slant or brushed at a corner, user 2026-11-29), so three lines are
 *   checked, the centre one reaching a radius ahead and one at each side; where it stops, and
 *   where it lands, it is pushed off walls closer than the radius (PushOffWalls). It falls on
 *   from there. Rising, the head is checked too (a line from the last head to the new one): a
 *   ceiling or an overhang stops the rise there and it falls from that height, as a client
 *   bumps its head. Down when, coming down (never while rising) after MIN_AIR_SEC, the ground
 *   (or the water surface) is reached that is at most FALL_STEP_UP_YD above the last frame's
 *   feet, or after MAX_AIR_SEC. Before 2026-11-29 (wyrmthalak-20261129-231325) the ground was
 *   looked for MAX_GROUND_STEP_YD above the feet also while rising, and no head check: a rogue
 *   knocked up beside a pillar rose into its top and was put on it, 6.5 yd up, where the clients
 *   (which had it bump and fall) and the server disagreed.
 *   Land: MSG_MOVE_FALL_LAND, fall damage from the highest point as Player::HandleFall gives a
 *   client's fall, the hold released; the bot update picks its walk again.
 * While flying the bot update does nothing (IsFlying, as Landing::IsFalling).
 *
 * Map thread of the bot (Order from the spell effect on its map, Update from UpdateFrameHands).
 */

#ifndef MANGOS_COMMANDER_KNOCKBACK_H
#define MANGOS_COMMANDER_KNOCKBACK_H

#include "Common.h"
#include "Commander/Perception/WorldModel.h"
#include "Commander/Perception/Spatial/KnockbackLanding.h"

class TeamBotAI;
class Player;

namespace Commander
{
    // Per bot (TeamBotAI member). Plain data.
    struct KnockbackState
    {
        bool active = false;
        Position3 start;
        Position3 last;             // where the last frame put it
        float vcos = 0.0f;          // the way it flies
        float vsin = 0.0f;
        float speedXY = 0.0f;
        float speedZ = 0.0f;        // up, positive
        float facing = 0.0f;
        float topZ = 0.0f;          // highest point so far (fall damage)
        bool blocked = false;       // hit a wall: no more horizontal movement
        float blockedX = 0.0f;      // where it stopped at the wall (the body clear of it)
        float blockedY = 0.0f;
        uint32 startMs = 0;
        // The vertical part from `arcSec` after the start: z = arcZ + arcVz s - g s^2 / 2
        // (s = seconds since arcSec). The start, or where the head hit a ceiling (arcVz 0).
        float arcSec = 0.0f;
        float arcZ = 0.0f;
        float arcVz = 0.0f;
    };

    namespace Knockback
    {
        constexpr char const* SOURCE = "Knockback";
        // Shared with the eyes' landing estimate (Perception/Spatial/KnockbackLanding.h).
        constexpr float GRAVITY = KnockbackLanding::GRAVITY;
        constexpr float MIN_AIR_SEC = KnockbackLanding::MIN_AIR_SEC;
        constexpr float MAX_AIR_SEC = KnockbackLanding::MAX_AIR_SEC;
        constexpr float MAX_GROUND_STEP_YD = KnockbackLanding::MAX_GROUND_STEP_YD;
        // The body's width when its bounding radius is smaller (a client's capsule is ~0.3 yd).
        constexpr float MIN_BODY_RADIUS_YD = 0.3f;
        // ... and when larger (a tauren's bounding radius is ~1 yd, its capsule much narrower).
        constexpr float MAX_BODY_RADIUS_YD = 0.6f;
        // Kept between the body and a wall it stops at (the side lines start this far inside).
        constexpr float WALL_GAP_YD = 0.1f;
        // PushOffWalls: lines around the centre, and rounds (two: a corner).
        constexpr uint32 PUSH_DIRS = 8;
        constexpr uint32 PUSH_ROUNDS = 2;
        constexpr float FALL_DAMAGE_MIN_YD = KnockbackLanding::FALL_DAMAGE_MIN_YD;
        // Coming down, the ground it lands on may be at most this far above the feet of the
        // last frame (a slope met falling); MAX_GROUND_STEP_YD put it on a ledge top 3 yd
        // above its feet, inside the wall below it.
        constexpr float FALL_STEP_UP_YD = 1.0f;
        // Kept between the head and a ceiling it hits.
        constexpr float CEILING_GAP_YD = 0.1f;

        // From TeamBotAI::MoveKnockedBack (Unit::KnockBack, the cast already interrupted).
        // speedZ: up, positive (the spell's value / 10).
        void Order(TeamBotAI* bot, KnockbackState& state, float vcos, float vsin, float speedXY, float speedZ);

        // Every frame from TeamBotAI::UpdateFrameHands.
        void Update(TeamBotAI* bot, KnockbackState& state);

        // In the air: the bot update does nothing.
        inline bool IsFlying(KnockbackState const& state) { return state.active; }
    }
}

#endif
