#include "Commander/Perception/Forecast/ThreatRoom.h"
#include "Commander/Perception/Forecast/FinishForecast.h"
#include "Commander/Perception/Forecast/ThreatGap.h"
#include "Commander/Perception/Forecast/ThreatView.h"
#include "Commander/Perception/Tanks.h"
#include "Commander/Perception/Values/ValueModel.h"
#include "Timer.h"
#include <algorithm>

namespace Commander
{
namespace ThreatRoom
{
    float OwnRate(WorldModel const& world, ObjectGuid who, EnemyFacts const& enemy)
    {
        if (ThreatEntry const* t = ThreatView::FindEntry(enemy, who))
            if (t->threatPerSec > 0.0f)
                return t->threatPerSec;
        float best = 0.0f;
        for (EnemyFacts const& e : world.enemies)
            if (ThreatEntry const* t = ThreatView::FindEntry(e, who))
                best = std::max(best, t->threatPerSec);
        if (best > 0.0f)
            return best;
        PartyMemberFacts const* me = world.FindMember(who);
        return me ? Value::FALLBACK_DPS_PER_LEVEL * float(me->level) : 0.0f;
    }

    bool Settling(WorldModel const& world, EnemyFacts const& enemy)
    {
        return enemy.firstSeenMs &&
               WorldTimer::getMSTimeDiff(enemy.firstSeenMs, world.refreshedAtMs) < uint32(NEW_ENEMY_SETTLE_SEC * 1000.0f);
    }

    namespace
    {
        float CoverSec(WorldModel const& world, EnemyFacts const& enemy, float tickSec)
        {
            return Settling(world, enemy) ? std::max(tickSec, NEW_ENEMY_LEAD_SEC) : tickSec;
        }

        // Header "Cast lump" and "Pending hit".
        float Lump(PartyMemberFacts const* m)
        {
            return m ? m->fillerCritThreat : 0.0f;
        }

        float Pending(PartyMemberFacts const* m, EnemyFacts const& enemy)
        {
            return m && m->pendingHit.target == enemy.guid ? m->pendingHit.threat : 0.0f;
        }
    }

    float HolderRate(WorldModel const& world, EnemyFacts const& enemy)
    {
        if (enemy.victim.IsEmpty())
            return 0.0f;
        if (ThreatEntry const* t = ThreatView::FindEntry(enemy, enemy.victim))
            if (t->threatPerSec > 0.0f)
                return t->threatPerSec;
        PartyMemberFacts const* holder = world.FindMember(enemy.victim);
        if (holder && !holder->isPet && holder->CanAct() && Tanks::IsTank(*holder))
            return ThreatGap::FillRate(world, *holder) * HOLDER_ESTIMATE_TRUST;
        return 0.0f;
    }

    float Growth(WorldModel const& world, ObjectGuid who, EnemyFacts const& enemy, float tickSec)
    {
        float const rate = HolderRate(world, enemy);
        if (rate <= 0.0f)
            return 0.0f;
        PartyMemberFacts const* m = world.FindMember(who);
        float const landSec = m && m->fillerCastMs ? float(FinishForecast::FillerLandMs(*m, enemy)) / 1000.0f : tickSec;
        ThreatEntry const* own = ThreatView::FindEntry(enemy, who);
        float const factor = own && !own->inMeleeReach ? ThreatView::RANGED_AGGRO_FACTOR : ThreatView::MELEE_AGGRO_FACTOR;
        return factor * rate * std::max(tickSec, landSec);
    }

    float Stop(WorldModel const& world, ObjectGuid who, EnemyFacts const& enemy, float tickSec)
    {
        PartyMemberFacts const* m = world.FindMember(who);
        float const share = STOP_SHARE * enemy.victimThreat;
        float const next = std::max(OwnRate(world, who, enemy) * CoverSec(world, enemy, tickSec), Lump(m));
        float const credited = std::max(0.0f, next - Growth(world, who, enemy, tickSec));
        return std::max(share, credited) + Pending(m, enemy);
    }

    float Enter(WorldModel const& world, ObjectGuid who, EnemyFacts const& enemy, float tickSec)
    {
        PartyMemberFacts const* m = world.FindMember(who);
        float const share = ENTER_SHARE * enemy.victimThreat;
        float const sec = std::max(ENTER_TICKS * tickSec, CoverSec(world, enemy, tickSec) + tickSec);
        float const next = std::max(OwnRate(world, who, enemy) * sec, Lump(m) * ENTER_LUMP_FACTOR);
        float const credited = std::max(0.0f, next - Growth(world, who, enemy, tickSec));
        return std::max(share, credited) + Pending(m, enemy);
    }
}
}
