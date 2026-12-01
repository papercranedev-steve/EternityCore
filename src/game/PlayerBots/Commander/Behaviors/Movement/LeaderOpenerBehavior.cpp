#include "Commander/Behaviors/Movement/LeaderOpenerBehavior.h"
#include "Commander/BotDirectives.h"
#include "Commander/Coordination/TeamPlan.h"
#include "Commander/Perception/Spatial/AdvanceRoute.h"
#include "Commander/Perception/Spatial/AggroRange.h"
#include "Commander/Perception/Spatial/PackResolver.h"
#include "TeamBotAI.h"
#include "Creature.h"
#include "Map.h"
#include "Player.h"
#include "Timer.h"
#include <cstring>

namespace Commander
{
    namespace
    {
        char const* const SOURCE = "opener";

        Proposal Make(ProposalTier tier, BotActionType type)
        {
            Proposal p;
            p.tier = tier;
            p.score = 5.0f;
            p.source = SOURCE;
            p.action.type = type;
            return p;
        }

        Position3 PositionOf(WorldObject const* obj)
        {
            Position3 p;
            p.x = obj->GetPositionX();
            p.y = obj->GetPositionY();
            p.z = obj->GetPositionZ();
            return p;
        }
    }

    bool LeaderOpenerBehavior::AppliesTo(TeamBotAI const* bot) const
    {
        return bot->GetRole() == ROLE_TANK || bot->GetRole() == ROLE_MELEE_DPS;
    }

    void LeaderOpenerBehavior::Propose(TeamBotAI const* bot, WorldModel const& /*world*/,
                                       TeamPlan const& plan, std::vector<Proposal>& out) const
    {
        Player* me = bot->me;
        uint32 const now = WorldTimer::getMSTime();
        BotDirectives const& directives = bot->Directives();
        char const* const owner = directives.GetMovementOwner(now);
        bool const ours = owner && !strcmp(owner, SOURCE);
        LeaderOpenerPlan const& opener = plan.leaderOpener;

        if (!opener.Active())
        {
            if (ours)
                out.push_back(Make(ProposalTier::Urgent, BotActionType::StopMove));
            return;
        }
        if (me->IsInCombat() || bot->IsResting() || me->HasUnitState(UNIT_STATE_ROOT))
            return;
        // Another module walks it.
        if (directives.IsMovementHeld(now) && !ours)
            return;
        Creature* c = me->GetMap()->GetCreature(opener.target);
        if (!c || !c->IsAlive() || c->IsInCombat())
            return;

        if (ours && directives.GetMovementHoldRemaining(now) > RENEW_MS)
        {
            out.push_back(Make(ProposalTier::Assigned, me->IsMoving() ? BotActionType::KeepWalking : BotActionType::Hold));
            return;
        }

        Position3 const here = PositionOf(me);
        Position3 const at = PositionOf(c);
        float const reach = AggroRange::Reach(c, me, AggroRange::STILL_MARGIN);
        float const stopYd = reach > 0.0f ? reach + AdvanceRoute::STOP_BACK_YD : MELEE_STAND_YD;
        Position3 to = here;
        if (PackResolver::Distance(here, at) > stopYd + ARRIVED_YD)
        {
            AdvanceRoute::Leg const leg = AdvanceRoute::Toward(me, at, MAX_WALK_YD);
            if (!leg.path)
                return;
            if (leg.yd > ARRIVED_YD)
                to = leg.end;
        }
        Proposal p = Make(ProposalTier::Assigned, BotActionType::MoveTo);
        p.action.x = to.x;
        p.action.y = to.y;
        p.action.z = to.z;
        p.action.holdMs = HOLD_MS;
        out.push_back(p);
    }
}
