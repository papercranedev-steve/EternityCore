#include "Commander/Behaviors/Movement/Knockback.h"
#include "Commander/BotDirectives.h"
#include "TeamBotAI.h"
#include "Player.h"
#include "Map.h"
#include "GridMap.h"
#include "MotionMaster.h"
#include "MoveSpline.h"
#include "Log.h"
#include "Timer.h"
#include <algorithm>
#include <cmath>

namespace Commander
{
namespace Knockback
{
    namespace
    {
        float BodyRadius(Player const* me)
        {
            return std::min(MAX_BODY_RADIUS_YD, std::max(MIN_BODY_RADIUS_YD, me->GetObjectBoundingRadius()));
        }

        // A level line from (x, y, z) along (dx, dy), `len` long: how far along it a wall is
        // (vmaps and dynamic objects).
        bool WallAlong(Map const* map, float x, float y, float z, float dx, float dy, float len, float& hitYd)
        {
            if (len <= 0.0f)
                return false;
            float hx = x + dx * len, hy = y + dy * len, hz = z;
            if (!map->GetLosHitPosition(x, y, z, hx, hy, hz, 0.0f))
                return false;
            hitYd = std::max(0.0f, (hx - x) * dx + (hy - y) * dy);
            return true;
        }

        // The body (a circle of `radius` at the line height `z`) off the walls it overlaps:
        // each round away from the nearest one, so a corner takes two. Not when the way back is
        // closed too (a gap narrower than the body: it stays as it is).
        void PushOffWalls(Map const* map, float& x, float& y, float z, float radius)
        {
            for (uint32 round = 0; round < PUSH_ROUNDS; ++round)
            {
                float nearest = radius;
                float nx = 0.0f, ny = 0.0f;
                for (uint32 i = 0; i < PUSH_DIRS; ++i)
                {
                    float const a = 2.0f * M_PI_F * float(i) / float(PUSH_DIRS);
                    float const dx = std::cos(a), dy = std::sin(a);
                    float d;
                    if (WallAlong(map, x, y, z, dx, dy, radius, d) && d < nearest)
                    {
                        nearest = d;
                        nx = dx;
                        ny = dy;
                    }
                }
                float const push = radius - nearest;
                if (push <= 0.0f)
                    return;
                float d;
                if (WallAlong(map, x, y, z, -nx, -ny, push, d))
                    return;
                x -= nx * push;
                y -= ny * push;
            }
        }

        void Land(TeamBotAI* bot, KnockbackState& state, float x, float y, float z, uint32 airMs)
        {
            Player* me = bot->me;
            state.active = false;
            me->m_movementInfo.fallTime = airMs;
            me->m_movementInfo.jump = MovementInfo::JumpInfo();
            me->SetPosition(x, y, z, state.facing);

            // Fall damage as a client's landing (Player::HandleFall) from the highest point.
            if (me->IsAlive() && state.topZ - z >= FALL_DAMAGE_MIN_YD && state.topZ != 0.0f)
            {
                me->SetFallInformation(state.topZ);
                me->m_movementInfo.AddMovementFlag(MOVEFLAG_FALLINGFAR);
                MovementInfo landing = me->m_movementInfo;
                landing.ChangePosition(x, y, z, state.facing);
                me->HandleFall(landing);
            }
            me->SetFallInformation(0);
            me->m_movementInfo.RemoveMovementFlag(MOVEFLAG_JUMPING | MOVEFLAG_FALLINGFAR);
            me->m_movementInfo.fallTime = 0;
            me->SetLaunched(false);
            me->SendMovementPacket(MSG_MOVE_FALL_LAND, false);

            uint32 const now = WorldTimer::getMSTime();
            BotDirectives& directives = bot->Directives();
            if (directives.GetMovementOwner(now) == SOURCE)
                directives.ReleaseMovement();
            bot->WakeUp();
        }
    }

    void Order(TeamBotAI* bot, KnockbackState& state, float vcos, float vsin, float speedXY, float speedZ)
    {
        Player* me = bot->me;
        if (!me->IsInWorld() || me->IsBeingTeleported() || me->GetTransport() || me->IsTaxiFlying() ||
            (speedXY <= 0.0f && speedZ <= 0.0f))
            return;

        // Every other walk ends where it is; from here it moves like a client.
        bot->ClearMovementHold();
        bot->EndJumpCast();
        me->StopMoving(true);
        me->GetMotionMaster()->Clear(false, true);
        me->GetMotionMaster()->MoveIdle();

        uint32 const now = WorldTimer::getMSTime();
        state.active = true;
        state.start = Position3{ me->GetPositionX(), me->GetPositionY(), me->GetPositionZ() };
        state.last = state.start;
        state.vcos = vcos;
        state.vsin = vsin;
        state.speedXY = std::max(0.0f, speedXY);
        state.speedZ = speedZ;
        state.facing = me->GetOrientation();
        state.topZ = state.start.z;
        state.blocked = false;
        state.blockedX = state.start.x;
        state.blockedY = state.start.y;
        state.startMs = now;
        state.arcSec = 0.0f;
        state.arcZ = state.start.z;
        state.arcVz = speedZ;

        // Nothing starts a walk in the air.
        bot->Directives().HoldMovement(now, uint32(MAX_AIR_SEC * 1000.0f) + 300, SOURCE);

        uint32 const flags = me->GetUnitMovementFlags() & ~uint32(MOVEFLAG_MASK_MOVING | MOVEFLAG_WALK_MODE);
        me->SetUnitMovementFlags(flags | MOVEFLAG_JUMPING);
        me->m_movementInfo.fallTime = 0;
        me->m_movementInfo.jump.zspeed = -speedZ;       // a client sends it negative (up)
        me->m_movementInfo.jump.cosAngle = vcos;
        me->m_movementInfo.jump.sinAngle = vsin;
        me->m_movementInfo.jump.xyspeed = state.speedXY;
        me->SetPosition(state.start.x, state.start.y, state.start.z, state.facing);
        // What the clients around get when a client acks its knockback
        // (MovementPacketSender::SendKnockBackToObservers; HermesProxy turns it into
        // SMSG_MOVE_UPDATE_KNOCK_BACK). A plain MSG_MOVE_JUMP without a move direction flag
        // showed no flight on the 1.14 client: the bot appeared where it landed (user 2026-11-29).
        me->m_movementInfo.SetAsServerSide();
        WorldPacket data(MSG_MOVE_KNOCK_BACK);
#if SUPPORTED_CLIENT_BUILD > CLIENT_BUILD_1_8_4
        data << me->GetPackGUID();
#else
        data << me->GetGUID();
#endif
        data << me->m_movementInfo;
        data << vcos;
        data << vsin;
        data << state.speedXY;
        data << -speedZ;
        me->SendMovementMessageToSet(std::move(data), false);
        sLog.Out(LOG_BASIC, LOG_LVL_DETAIL, "[PartyBot Commander] %s knocked back: %.1f yd/s, %.1f up",
                 me->GetName(), speedXY, speedZ);
    }

    void Update(TeamBotAI* bot, KnockbackState& state)
    {
        if (!state.active)
            return;
        Player* me = bot->me;
        if (!me->IsInWorld() || me->IsBeingTeleported() || me->GetTransport())
        {
            state.active = false;
            me->SetLaunched(false);
            return;
        }

        float const t = WorldTimer::getMSTimeDiff(state.startMs, WorldTimer::getMSTime()) / 1000.0f;
        uint32 const airMs = uint32(t * 1000.0f);
        float x = state.blocked ? state.blockedX : state.start.x + state.vcos * state.speedXY * t;
        float y = state.blocked ? state.blockedY : state.start.y + state.vsin * state.speedXY * t;
        float const arc = std::max(0.0f, t - state.arcSec);
        float z = state.arcZ + state.arcVz * arc - 0.5f * GRAVITY * arc * arc;
        float const height = me->GetCollisionHeight();
        float const halfHeight = height * 0.5f;
        float const radius = BodyRadius(me);
        Map const* map = me->GetMap();

        // A wall the body runs into between the last point and this one: the horizontal part
        // stops where it touches. The centre line reaches a radius further; the side lines
        // (each started only when the centre sees its start) catch a slant or a corner.
        if (!state.blocked && (x != state.last.x || y != state.last.y))
        {
            float const lineZ = state.last.z + halfHeight;
            float const step = std::sqrt((x - state.last.x) * (x - state.last.x) + (y - state.last.y) * (y - state.last.y));
            float stopAt = step;
            bool hit = false;
            float d;
            if (WallAlong(map, state.last.x, state.last.y, lineZ, state.vcos, state.vsin, step + radius, d))
            {
                stopAt = std::min(stopAt, d - radius);
                hit = true;
            }
            float const side = radius - WALL_GAP_YD;
            float const px = -state.vsin, py = state.vcos;
            for (float const s : { side, -side })
            {
                float const sideX = s > 0.0f ? px : -px, sideY = s > 0.0f ? py : -py;
                if (WallAlong(map, state.last.x, state.last.y, lineZ, sideX, sideY, side, d))
                    continue;   // already against a wall at that side: flying along it
                if (WallAlong(map, state.last.x + px * s, state.last.y + py * s, lineZ, state.vcos, state.vsin, step, d))
                {
                    stopAt = std::min(stopAt, d - WALL_GAP_YD);
                    hit = true;
                }
            }
            if (hit)
            {
                float const flown = std::max(0.0f, stopAt);
                x = state.last.x + state.vcos * flown;
                y = state.last.y + state.vsin * flown;
                PushOffWalls(map, x, y, lineZ, radius);
                state.blocked = true;
                state.blockedX = x;
                state.blockedY = y;
            }
        }

        // Rising: the head meets a ceiling or an overhang between the last frame and this one.
        // The rise ends there and it falls from that height (header).
        bool rising = state.arcVz - GRAVITY * arc > 0.0f;
        if (rising && z > state.last.z)
        {
            float hx = x, hy = y, hz = z + height;
            if (map->GetLosHitPosition(state.last.x, state.last.y, state.last.z + height, hx, hy, hz, 0.0f))
            {
                z = std::max(state.last.z, hz - height - CEILING_GAP_YD);
                state.arcSec = t;
                state.arcZ = z;
                state.arcVz = 0.0f;
                rising = false;
            }
        }

        // Coming down only: the ground under it, at most a small step above the last feet
        // (header; a ledge top it rose beside is not climbed onto).
        float ground = INVALID_HEIGHT;
        if (!rising || !me->IsAlive())
            ground = KnockbackLanding::LandingZ(map, x, y, std::max(z, state.last.z) + FALL_STEP_UP_YD);
        bool const hasGround = ground > INVALID_HEIGHT;
        if (!me->IsAlive() || t >= MAX_AIR_SEC || (t >= MIN_AIR_SEC && hasGround && z <= ground))
        {
            float landZ = hasGround ? ground : z;
            // Down next to a wall (a lower part of it, or one met falling): off it, when the
            // ground there is the same step.
            if (hasGround)
            {
                float px = x, py = y;
                PushOffWalls(map, px, py, landZ + halfHeight, radius);
                if (px != x || py != y)
                {
                    float const there = KnockbackLanding::LandingZ(map, px, py, landZ + MAX_GROUND_STEP_YD);
                    if (there > INVALID_HEIGHT && std::fabs(there - landZ) <= MAX_GROUND_STEP_YD)
                    {
                        x = px;
                        y = py;
                        landZ = there;
                    }
                }
            }
            Land(bot, state, x, y, landZ, airMs);
            return;
        }

        state.topZ = std::max(state.topZ, z);
        me->m_movementInfo.fallTime = airMs;
        me->SetPosition(x, y, z, state.facing);
        state.last = Position3{ x, y, z };
    }
}
}
