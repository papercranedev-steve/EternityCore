#include "Commander/Coordination/Situation/Crisis/MoveOnAssigner.h"
#include "Commander/Coordination/TeamPlan.h"
#include "Commander/Perception/WorldModel.h"
#include "Timer.h"
#include <cstdio>

namespace Commander
{
    namespace
    {
        // Header "finish": seconds the party needs for what is left, < 0 = not measured.
        float FinishSec(WorldModel const& world)
        {
            RateFacts const& rates = world.rates;
            if (!rates.dealtMeasured || rates.dealtDps <= 0.0f)
                return -1.0f;
            return rates.enemyHealth / rates.dealtDps;
        }
    }

    void MoveOnAssigner::Assign(WorldModel const& world, TeamPlan& plan) const
    {
        MoveOnPlan& mo = plan.moveOn;
        RetreatPlan& r = plan.retreat;
        if (!world.HasPartyEnemy())
        {
            mo = MoveOnPlan();
            return;
        }
        if (!world.leaderActivity.engaged.empty())
            mo.leaderStarted = true;

        // Ours ended (done, timed out, stopped by the command): a timeout is not tried again.
        if (mo.running && !(r.active && r.withLeader))
        {
            mo.running = false;
            if (r.lastOutcome == RetreatOutcome::TimedOut)
                mo.gaveUp = true;
        }
        if (world.mapKind != MapKind::World || !world.humanInTeam)
            return;

        LeaderLeaveFacts const& leave = world.leaderLeave;
        uint32 const now = world.refreshedAtMs;
        if (r.active && r.withLeader)
        {
            mo.running = true;
            if (!leave.fights && !leave.turnedBack)
                return;
            r.active = false;
            r.lastOutcome = RetreatOutcome::Stopped;
            mo.running = false;
            ++mo.cancels;
            plan.notes.push_back(leave.fights ? "You attack: we fight again." : "You came back: we fight again.");
            return;
        }
        if (r.active || r.requested || mo.leaderStarted || mo.gaveUp)
            return;
        if (r.declinedAtMs && WorldTimer::getMSTimeDiff(r.declinedAtMs, now) < RETRY_MS)
            return;

        uint32 const need = LEAVE_MS + mo.cancels * CANCEL_EXTRA_MS;
        if (!leave.leaving || leave.leavingMs < need)
        {
            mo.finishUntilMs = 0;
            return;
        }

        if (!mo.finishUntilMs)
        {
            float const left = FinishSec(world);
            if (left >= 0.0f && left <= FINISH_SEC)
            {
                mo.finishUntilMs = now + uint32(FINISH_SEC * 1000.0f) + FINISH_SLACK_MS;
                if (!mo.finishUntilMs)
                    mo.finishUntilMs = 1;
                char buf[96];
                snprintf(buf, sizeof(buf), "You move on: we finish these first (about %.0f s).", left);
                plan.notes.push_back(buf);
                return;
            }
        }
        else if (int32(now - mo.finishUntilMs) < 0)
            return;

        char buf[128];
        snprintf(buf, sizeof(buf), "you move on, your back to the fight for %.1f s", leave.leavingMs / 1000.0f);
        r.requested = true;
        r.requestWithLeader = true;
        r.requestWhy = buf;
    }

    void MoveOnAssigner::Clear(TeamPlan& plan) const
    {
        if (plan.retreat.requestWithLeader)
        {
            plan.retreat.requested = false;
            plan.retreat.requestWithLeader = false;
        }
        if (plan.retreat.active && plan.retreat.withLeader)
        {
            plan.retreat.active = false;
            plan.retreat.lastOutcome = RetreatOutcome::Stopped;
            plan.notes.push_back("Running with you stopped: module 'moveon' is off.");
        }
        plan.moveOn = MoveOnPlan();
    }
}
