/*
 * Copyright (C) 2005-2011 MaNGOS <http://getmangos.com/>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
 */

#ifndef MANGOS_TARGETEDMOVEMENTGENERATOR_H
#define MANGOS_TARGETEDMOVEMENTGENERATOR_H

#include "MovementGenerator.h"
#include "FollowerReference.h"
#include "FollowStyle.h"
#include "PathFinder.h"
#include "Unit.h"

class TargetedMovementGeneratorBase
{
    public:
        explicit TargetedMovementGeneratorBase(Unit &target) { i_target.link(&target, this); }
        void stopFollowing() { }
    protected:
        FollowerReference i_target;
};

template<class T, typename D>
class TargetedMovementGeneratorMedium
: public MovementGeneratorMedium< T, D >, public TargetedMovementGeneratorBase
{
    protected:
        TargetedMovementGeneratorMedium(Unit &target, float offset, float angle) :
            TargetedMovementGeneratorBase(target), m_checkDistanceTimer(0), m_fOffset(offset),
            m_fAngle(angle), m_bRecalculateTravel(false), m_bTargetReached(false),
            m_bReachable(true), m_fTargetLastX(0), m_fTargetLastY(0), m_fTargetLastZ(0), m_bTargetOnTransport(false)
        {
        }
        ~TargetedMovementGeneratorMedium() override {}

    public:

        void UpdateAsync(T&, uint32 diff);

        bool IsReachable() const override
        {
            return m_bReachable;
        }

        Unit* GetTarget() const { return i_target.getTarget(); }

        void UnitSpeedChanged() override { m_bRecalculateTravel=true; }
        void UpdateFinalDistance(float fDistance) override;
        bool IsFarEnoughToMoveStationaryFollower(T&) const;

    protected:
        virtual void _setTargetLocation(T &) = 0;

        ShortTimeTracker m_checkDistanceTimer;

        float m_fOffset;
        float m_fAngle;
        bool m_bRecalculateTravel : 1;
        bool m_bTargetReached : 1;
        bool m_bReachable;

        float m_fTargetLastX;
        float m_fTargetLastY;
        float m_fTargetLastZ;
        bool  m_bTargetOnTransport;
};

template<class T>
class ChaseMovementGenerator : public TargetedMovementGeneratorMedium<T, ChaseMovementGenerator<T> >
{
    public:
        explicit ChaseMovementGenerator(Unit &target)
            : TargetedMovementGeneratorMedium<T, ChaseMovementGenerator<T> >(target) {}
        ChaseMovementGenerator(Unit &target, float offset, float angle)
            : TargetedMovementGeneratorMedium<T, ChaseMovementGenerator<T> >(target, offset, angle) {}
        ~ChaseMovementGenerator() override {}

        MovementGeneratorType GetMovementGeneratorType() const override { return CHASE_MOTION_TYPE; }

        bool Update(T &, uint32 const&);
        void Initialize(T &);
        void Finalize(T &);
        void Interrupt(T &);
        void Reset(T &);
        void MovementInform(T &);

        static void _clearUnitStateMove(T &u) { u.ClearUnitState(UNIT_STATE_CHASE_MOVE); }
        static void _addUnitStateMove(T &u)  { u.AddUnitState(UNIT_STATE_CHASE_MOVE); }
        bool EnableWalking() const { return false;}
        bool _lostTarget(T &u) const { return u.GetVictim() != this->GetTarget(); }
        void _reachTarget(T &);
    private:
        ShortTimeTracker m_spreadTimer{ 0 };
        ShortTimeTracker m_leashExtensionTimer{ 5000 };
        bool m_bIsSpreading = false;
        bool m_bCanSpread = true;
        uint8 m_uiSpreadAttempts = 0;

        void _setTargetLocation(T &) final;
        void DoBackMovement(T &, Unit* target);
        void DoSpreadIfNeeded(T &, Unit* target);
        bool TargetDeepInBounds(T &, Unit* target) const;
        bool TargetWithinBoundsPercentDistance(T &, Unit* target, float pct) const;

        // Needed to compile with gcc for some reason.
        using TargetedMovementGeneratorMedium<T, ChaseMovementGenerator<T> >::i_target;
        using TargetedMovementGeneratorMedium<T, ChaseMovementGenerator<T> >::m_fAngle;
        using TargetedMovementGeneratorMedium<T, ChaseMovementGenerator<T> >::m_fOffset;
        using TargetedMovementGeneratorMedium<T, ChaseMovementGenerator<T> >::m_fTargetLastX;
        using TargetedMovementGeneratorMedium<T, ChaseMovementGenerator<T> >::m_fTargetLastY;
        using TargetedMovementGeneratorMedium<T, ChaseMovementGenerator<T> >::m_fTargetLastZ;
        using TargetedMovementGeneratorMedium<T, ChaseMovementGenerator<T> >::m_checkDistanceTimer;
        using TargetedMovementGeneratorMedium<T, ChaseMovementGenerator<T> >::m_bTargetOnTransport;
        using TargetedMovementGeneratorMedium<T, ChaseMovementGenerator<T> >::m_bRecalculateTravel;
        using TargetedMovementGeneratorMedium<T, ChaseMovementGenerator<T> >::m_bTargetReached;
        using TargetedMovementGeneratorMedium<T, ChaseMovementGenerator<T> >::m_bReachable;
};

template<class T>
class FollowMovementGenerator : public TargetedMovementGeneratorMedium<T, FollowMovementGenerator<T> >
{
    public:
        explicit FollowMovementGenerator(Unit &target)
            : TargetedMovementGeneratorMedium<T, FollowMovementGenerator<T> >(target){}
        FollowMovementGenerator(Unit &target, float offset, float angle)
            : TargetedMovementGeneratorMedium<T, FollowMovementGenerator<T> >(target, offset, angle) {}
        // FollowStyle.h: human-like start, stop and facing.
        FollowMovementGenerator(Unit &target, float offset, float angle, FollowStyle const& style)
            : TargetedMovementGeneratorMedium<T, FollowMovementGenerator<T> >(target, offset, angle),
              m_style(style), m_styled(true), m_heading(style.heading),
              m_headingX(target.GetPositionX()), m_headingY(target.GetPositionY()) {}
        ~FollowMovementGenerator() {}

        bool HasStyle() const { return m_styled; }
        // The leader's direction of travel the offset angle is measured from (with a style).
        float GetHeading() const { return m_heading; }
        float GetOffset() const { return m_fOffset; }
        float GetAngle() const { return m_fAngle; }
        // FollowStyle.h: the follower's speed times `rate` (1: its own speed), from the next move on.
        void SetSpeedRate(float rate) { m_speedRate = rate < 1.0f ? 1.0f : rate; }
        float GetSpeedRate() const { return m_speedRate; }
        bool IsFarEnoughToMoveStationaryFollower(T &) const;

        MovementGeneratorType GetMovementGeneratorType() const { return FOLLOW_MOTION_TYPE; }

        bool Update(T &, uint32 const&);
        void Initialize(T &);
        void Finalize(T &);
        void Interrupt(T &);
        void Reset(T &);
        void MovementInform(T &);

        static void _clearUnitStateMove(T &u) { u.ClearUnitState(UNIT_STATE_FOLLOW_MOVE); }
        static void _addUnitStateMove(T &u)  { u.AddUnitState(UNIT_STATE_FOLLOW_MOVE); }
        bool EnableWalking() const;
        bool _lostTarget(T &) const { return false; }
        void _reachTarget(T &) {}
    private:
        void _updateSpeed(T &u);
        void _setTargetLocation(T &) final;
        // FollowStyle: track the leader's direction of travel, delay a standing start, turn
        // a standing follower to the leader.
        void UpdateHeading();
        // Called every update; `targetMoved` on the distance checks that saw the leader move.
        bool StartNow(T &, uint32 diff, bool targetMoved);
        void UpdateIdleFacing(T &, uint32 diff);

        FollowStyle m_style;
        bool m_styled = false;
        bool m_forceMove = false;   // first move of this generator
        bool m_noEarlyStop = false; // that move runs to its end (the caller moved the offset)
        float m_heading = 0.0f;
        float m_headingX = 0.0f;
        float m_headingY = 0.0f;
        int32 m_reactLeftMs = -1;   // -1: not waiting
        int32 m_faceLeftMs = -1;
        float m_speedRate = 1.0f;

        // Needed to compile with gcc for some reason.
        using TargetedMovementGeneratorMedium<T, FollowMovementGenerator<T> >::i_target;
        using TargetedMovementGeneratorMedium<T, FollowMovementGenerator<T> >::m_fAngle;
        using TargetedMovementGeneratorMedium<T, FollowMovementGenerator<T> >::m_fOffset;
        using TargetedMovementGeneratorMedium<T, FollowMovementGenerator<T> >::m_fTargetLastX;
        using TargetedMovementGeneratorMedium<T, FollowMovementGenerator<T> >::m_fTargetLastY;
        using TargetedMovementGeneratorMedium<T, FollowMovementGenerator<T> >::m_fTargetLastZ;
        using TargetedMovementGeneratorMedium<T, FollowMovementGenerator<T> >::m_checkDistanceTimer;
        using TargetedMovementGeneratorMedium<T, FollowMovementGenerator<T> >::m_bTargetOnTransport;
        using TargetedMovementGeneratorMedium<T, FollowMovementGenerator<T> >::m_bRecalculateTravel;
        using TargetedMovementGeneratorMedium<T, FollowMovementGenerator<T> >::m_bTargetReached;
        using TargetedMovementGeneratorMedium<T, FollowMovementGenerator<T> >::m_bReachable;
};

#endif
