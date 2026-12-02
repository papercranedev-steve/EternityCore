/*
 * PartyBot Commander layer 1 (eyes): is the leader leaving the fight on his way somewhere, or
 * coming back to it? (user 2026-12-02: in the open world a fight a bot or the player picked up
 * on the way must not stop the player; the bots read him and run with him. Move-on doc
 * .kiro/docs/2026-12-02-move-on.md.) MoveOnAssigner decides from these facts.
 *
 * Per refresh, while the party fights (WorldModel::HasPartyEnemy), after LeaderRun:
 *   fights    his auto attack is on an enemy of ours, he casts with one selected, or he
 *             selected one since the last refresh (a selection kept from before is no sign).
 *   leaving   LeaderRunFacts::running (moving away from the fight's centre, not casting),
 *             facing away from the centre (cos >= FACING_AWAY_COS), not fighting. Short breaks
 *             (a turn around a rock) up to GRACE_MS do not end it; leavingMs counts from the
 *             first such refresh. Backing off while facing the fight is no leave (kiting).
 *   turned    steps of at least LeaderRun::MIN_STEP_YD towards the centre (cos >= BACK_COS)
 *   back      while facing it (cos >= BACK_COS), for TURN_BACK_MS, short breaks up to GRACE_MS.
 *             Standing still is no turn: he may be waiting for the bots.
 * While he is controlled (feared, stunned, charmed) or dead nothing counts: the steps are not
 * his (user 2026-12-02), both timers restart.
 * Facts only, no decision. State across refreshes, one per PartyCommander.
 */

#ifndef MANGOS_COMMANDER_LEADER_LEAVE_H
#define MANGOS_COMMANDER_LEADER_LEAVE_H

#include "Commander/Perception/WorldModel.h"

namespace Commander
{
    class LeaderLeave
    {
    public:
        static constexpr float FACING_AWAY_COS = 0.3f;
        static constexpr float BACK_COS = 0.5f;
        static constexpr uint32 GRACE_MS = 800;
        static constexpr uint32 TURN_BACK_MS = 1000;

        void Annotate(WorldModel& world, uint32 nowMs);

    private:
        void Reset();

        bool m_hasLast = false;
        Position3 m_last;
        ObjectGuid m_lastSelection;
        uint32 m_leaveSinceMs = 0;      // 0 = not leaving
        uint32 m_leaveLastMs = 0;
        uint32 m_backSinceMs = 0;       // 0 = not coming back
        uint32 m_backLastMs = 0;
    };
}

#endif
