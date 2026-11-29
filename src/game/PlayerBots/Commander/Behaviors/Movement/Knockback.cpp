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
        // The height it comes down to at (x, y): the ground, or the water surface above it.
        float LandingZ(Player const* me, float x, float y, float searchFromZ)
        {
            float const ground = me->GetMap()->GetHeight(x, y, searchFromZ);
            float const water = me->GetTerrain()->GetWaterLevel(x, y, searchFromZ);
            if (water > INVALID_HEIGHT && water > ground)
                return water;
            return ground;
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
        state.blockedDist = 0.0f;
        state.startMs = now;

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
        float dist = state.blocked ? state.blockedDist : state.speedXY * t;
        float x = state.start.x + state.vcos * dist;
        float y = state.start.y + state.vsin * dist;
        float const z = state.start.z + state.speedZ * t - 0.5f * GRAVITY * t * t;
        float const halfHeight = me->GetCollisionHeight() * 0.5f;

        // A wall between the last point and this one: the horizontal part stops there.
        if (!state.blocked && (x != state.last.x || y != state.last.y))
        {
            float hx = x;
            float hy = y;
            float hz = z + halfHeight;
            if (me->GetMap()->GetLosHitPosition(state.last.x, state.last.y, state.last.z + halfHeight,
                                                hx, hy, hz, -WALL_BACKOFF_YD))
            {
                state.blocked = true;
                state.blockedDist = std::max(0.0f, std::sqrt((hx - state.start.x) * (hx - state.start.x) +
                                                             (hy - state.start.y) * (hy - state.start.y)));
                dist = state.blockedDist;
                x = state.start.x + state.vcos * dist;
                y = state.start.y + state.vsin * dist;
            }
        }

        float const ground = LandingZ(me, x, y, std::max(z, state.last.z) + MAX_GROUND_STEP_YD);
        bool const hasGround = ground > INVALID_HEIGHT;
        if (!me->IsAlive() || t >= MAX_AIR_SEC || (t >= MIN_AIR_SEC && hasGround && z <= ground))
        {
            Land(bot, state, x, y, hasGround ? ground : z, airMs);
            return;
        }

        state.topZ = std::max(state.topZ, z);
        me->m_movementInfo.fallTime = airMs;
        me->SetPosition(x, y, z, state.facing);
        state.last = Position3{ x, y, z };
    }
}
}
