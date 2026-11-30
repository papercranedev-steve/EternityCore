/*
 * Archmage Arugal module (header comment: script, the play, layout, doctrine).
 */

#include "Commander/Encounters/ShadowfangArugal.h"
#include "Commander/BotDirectives.h"
#include "Commander/Encounters/EncounterHelpers.h"
#include "Commander/Perception/Spatial/PackResolver.h"
#include "Commander/Perception/Spatial/SafeRoute.h"
#include "Commander/Perception/WorldModel.h"
#include "TeamBotAI.h"
#include "Player.h"
#include "Timer.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace Commander
{
    namespace
    {
        char const* const SOURCE = "sfk-arugal";

        Position3 Camp()
        {
            Position3 p;
            p.x = ShadowfangArugal::CAMP_X;
            p.y = ShadowfangArugal::CAMP_Y;
            p.z = ShadowfangArugal::CAMP_Z;
            return p;
        }

        Position3 Spawn()
        {
            Position3 p;
            p.x = ShadowfangArugal::SPAWN_X;
            p.y = ShadowfangArugal::SPAWN_Y;
            p.z = ShadowfangArugal::SPAWN_Z;
            return p;
        }
    }

    bool ShadowfangArugal::Matches(WorldModel const& world, uint32 mapId) const
    {
        return mapId == MAP_ID && EncounterHelpers::HasEnemyEntry(world, NPC_ARUGAL);
    }

    void ShadowfangArugal::OnReset()
    {
        *this = ShadowfangArugal();
    }

    bool ShadowfangArugal::Near2d(Position3 const& p, float x, float y, float yd)
    {
        Position3 at;
        at.x = x;
        at.y = y;
        return SafeRoute::Distance2d(p, at) <= yd;
    }

    BossLayout ShadowfangArugal::Places(ObjectGuid boss, Position3 const& tankAt)
    {
        BossLayout l;
        l.active = true;
        l.boss = boss;
        l.tankAt = tankAt;
        l.rangedAt.x = RANGED_AT_X;
        l.rangedAt.y = RANGED_AT_Y;
        l.rangedAt.z = RANGED_AT_Z;
        return l;
    }

    void ShadowfangArugal::AddFacts(WorldModel& world)
    {
        EnemyFacts const* boss = EncounterHelpers::FindEnemyByEntry(world, NPC_ARUGAL);
        if (!boss)
        {
            m_noMelee = false;
            m_atA = false;
            return;
        }
        uint32 const now = world.refreshedAtMs;
        if (!m_startMs)
            m_startMs = now ? now : 1;
        float const elapsedSec = float(now - m_startMs) / 1000.0f;

        m_bossPos = boss->pos;
        m_atA = Near2d(boss->pos, LEDGE_A_X, LEDGE_A_Y, AT_POINT_YD);
        bool const atB = Near2d(boss->pos, LEDGE_B_X, LEDGE_B_Y, AT_POINT_YD);
        if (!m_lastMovedMs || SafeRoute::Distance2d(boss->pos, m_lastPos) > MOVED_YD)
        {
            m_lastPos = boss->pos;
            m_lastMovedMs = now ? now : 1;
        }
        if (m_atA || atB || SafeRoute::Distance2d(boss->pos, Spawn()) > PORTED_FROM_SPAWN_YD)
            m_ported = true;

        // Header "the play": past the opening he is out of the melee's reach unless he is at A.
        bool const away = m_ported || elapsedSec >= LEAVE_SEC;
        // No port by GIVE_UP_SEC: the fight stays where it is.
        bool const gaveUp = !m_ported && elapsedSec >= GIVE_UP_SEC;
        // No more ports (his mana ran out, event 427509): the melee go to him if he can be reached.
        bool const stuckAtHome = m_ported && !m_atA && !atB && now - m_lastMovedMs >= STAY_RELEASE_MS;
        m_noMelee = away && !m_atA && !gaveUp && !stuckAtHome;
    }

    void ShadowfangArugal::ShapeDoctrine(WorldModel const& world, TeamPlan& plan)
    {
        EnemyFacts const* boss = EncounterHelpers::FindEnemyByEntry(world, NPC_ARUGAL);
        if (!boss || !m_noMelee)
        {
            m_campNoted = false;
            return;
        }
        plan.doctrine.Enemy(boss->guid).stamps |= STAMP_NO_MELEE;
        if (!m_campNoted)
        {
            m_campNoted = true;
            Note(m_ported ? "Arugal is not at ledge A: no melee, the tank and melee wait on the ledge for him."
                          : "Arugal ports soon: the tank and melee walk to ledge A and wait there.");
        }
    }

    void ShadowfangArugal::Propose(TeamBotAI const* bot, WorldModel const& world, TeamPlan const& plan,
                                   std::vector<Proposal>& out) const
    {
        if (!m_noMelee || plan.retreat.active)
            return;
        CombatBotRoles const role = bot->GetRole();
        if (role != ROLE_TANK && role != ROLE_MELEE_DPS)
            return;
        Player* me = bot->me;
        PartyMemberFacts const* self = world.FindMember(me->GetObjectGuid());
        if (!self || !self->CanAct() || me->HasUnitState(UNIT_STATE_ROOT))
            return;

        // A walk under way: this module's own (keep it), another module's is left alone.
        if (bot->IsMovementHeld())
        {
            char const* owner = bot->Directives().GetMovementOwner(WorldTimer::getMSTime());
            if (owner && !strcmp(owner, SOURCE) && me->IsMoving())
            {
                Proposal keep = EncounterHelpers::MakeReplace(SOURCE, ProposalTier::Assigned, BotActionType::KeepWalking);
                keep.reason = "the walk to the ledge A camp is under way";
                keep.score = 0.0f;
                out.push_back(keep);
            }
            return;
        }

        Position3 const camp = Camp();
        float const yd = SafeRoute::Distance2d(self->pos, camp);
        if (yd <= CAMP_ARRIVE_YD && std::fabs(self->pos.z - camp.z) <= CAMP_ARRIVE_DZ_YD)
            return;     // there: the idle wait (MeleeStanceBehavior) keeps it, the chase starts when he comes
        // (the grid walk is longer than the line: header, 68 yd from the platform to the balcony)
        float const speed = std::max(1.0f, me->GetSpeed(MOVE_RUN));
        Proposal p = EncounterHelpers::MakeReplace(SOURCE, ProposalTier::Assigned, BotActionType::MoveTo);
        p.action.x = camp.x;
        p.action.y = camp.y;
        p.action.z = camp.z;
        p.action.holdMs = uint32(yd * PATH_FACTOR / speed * 1000.0f) + HOLD_EXTRA_MS;
        p.reason = "Arugal is out of reach: wait for him on ledge A";
        p.SetValue(CAMP_POINTS, 0.0f);
        out.push_back(p);
    }

    void ShadowfangArugal::BeforePull(WorldModel const& world, std::vector<BossPrep>& out) const
    {
        for (PackFacts const& pack : world.packs)
            for (PackCreature const& c : pack.members)
                if (c.entry == NPC_ARUGAL)
                {
                    BossPrep prep;
                    prep.boss = c.guid;
                    prep.bossPos = c.pos;
                    prep.layout = Places(c.guid, Spawn());
                    out.push_back(prep);
                    return;
                }
    }

    void ShadowfangArugal::Layout(WorldModel const& world, BossLayout& out) const
    {
        EnemyFacts const* boss = EncounterHelpers::FindEnemyByEntry(world, NPC_ARUGAL);
        if (!boss)
            return;
        // The opening at his spawn; then the camp while he is out of reach; else where he stands
        // (at A the camp is 3.5 yd from him; stuck at HOME the melee go there).
        Position3 const tankAt = m_noMelee ? Camp() : m_ported ? boss->pos : Spawn();
        out = Places(boss->guid, tankAt);
    }
}
