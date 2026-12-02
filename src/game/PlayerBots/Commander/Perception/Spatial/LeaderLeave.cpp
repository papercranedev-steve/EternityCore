#include "Commander/Perception/Spatial/LeaderLeave.h"
#include "Commander/Perception/Spatial/LeaderRun.h"
#include "Timer.h"
#include <cmath>

namespace Commander
{
    namespace
    {
        bool IsOurEnemy(WorldModel const& world, ObjectGuid guid)
        {
            if (guid.IsEmpty())
                return false;
            EnemyFacts const* e = world.FindEnemy(guid);
            return e && !e->onAllyOnly;
        }

        // Keeps a timer running through breaks of up to `grace`: `since` = 0 when not on.
        void Track(bool now, uint32 nowMs, uint32 grace, uint32& since, uint32& last)
        {
            if (now)
            {
                if (!since)
                    since = nowMs;
                last = nowMs;
            }
            else if (since && WorldTimer::getMSTimeDiff(last, nowMs) > grace)
                since = 0;
        }
    }

    void LeaderLeave::Reset()
    {
        m_leaveSinceMs = 0;
        m_backSinceMs = 0;
    }

    void LeaderLeave::Annotate(WorldModel& world, uint32 nowMs)
    {
        LeaderLeaveFacts& f = world.leaderLeave;
        f = LeaderLeaveFacts();
        PartyMemberFacts const* leader = world.HasPartyEnemy() ? world.FindMember(world.leader) : nullptr;
        if (!leader)
        {
            Reset();
            m_hasLast = false;
            m_lastSelection = ObjectGuid();
            return;
        }

        bool const newSelection = leader->selection != m_lastSelection;
        m_lastSelection = leader->selection;
        Position3 const here = leader->pos;
        bool const hadLast = m_hasLast;
        Position3 const last = m_last;
        m_last = here;
        m_hasLast = true;

        // Header: controlled or dead, nothing counts.
        if (!leader->alive || leader->controlled)
        {
            Reset();
            return;
        }

        f.fights = IsOurEnemy(world, leader->victim) ||
                   (IsOurEnemy(world, leader->selection) && (leader->casting || newSelection));

        LeaderRunFacts const& run = world.leaderRun;
        bool away = false, back = false;
        if (run.hasCentre)
        {
            float ox = here.x - run.centre.x, oy = here.y - run.centre.y;
            float const len = std::sqrt(ox * ox + oy * oy);
            if (len >= 1.0f)
            {
                ox /= len;
                oy /= len;
                float const faceOut = std::cos(leader->orientation) * ox + std::sin(leader->orientation) * oy;
                away = run.running && faceOut >= FACING_AWAY_COS && !f.fights;
                if (hadLast)
                {
                    float const sx = here.x - last.x, sy = here.y - last.y;
                    float const step = std::sqrt(sx * sx + sy * sy);
                    back = step >= LeaderRun::MIN_STEP_YD && -(sx * ox + sy * oy) / step >= BACK_COS &&
                           -faceOut >= BACK_COS;
                }
            }
        }

        Track(away, nowMs, GRACE_MS, m_leaveSinceMs, m_leaveLastMs);
        Track(back, nowMs, GRACE_MS, m_backSinceMs, m_backLastMs);
        if (back || f.fights)
            m_leaveSinceMs = 0;
        if (away)
            m_backSinceMs = 0;

        f.leaving = m_leaveSinceMs != 0;
        f.leavingMs = f.leaving ? WorldTimer::getMSTimeDiff(m_leaveSinceMs, nowMs) : 0;
        f.turnedBack = m_backSinceMs && WorldTimer::getMSTimeDiff(m_backSinceMs, nowMs) >= TURN_BACK_MS;
    }
}
