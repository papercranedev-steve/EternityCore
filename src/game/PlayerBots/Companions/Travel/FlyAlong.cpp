#include "Companions/Travel/FlyAlong.h"
#include "Commander/CommanderMgr.h"
#include "Life/Requests/RequestBoard.h"
#include "Shared/Phrases.h"
#include "Shared/BotChat.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "MotionMaster.h"
#include "Timer.h"
#include "Utilities/Random.h"
#include "Log.h"
#include <algorithm>

namespace Companions
{
namespace FlyAlong
{
    namespace
    {
        namespace Requests = Life::Requests;

        void Say(Player* me, Player* leader, std::vector<std::string> const& tags, char const* key, uint32 copper = 0)
        {
            BotShared::Phrases::Vars vars;
            vars["leader"] = leader->GetName();
            if (copper)
                vars["gold"] = BotShared::Phrases::Money(BotShared::I18n::OfParty(me), copper);
            std::string const text = BotShared::Phrases::Say(BotShared::I18n::OfParty(me), key, tags, vars);
            if (!text.empty())
                BotShared::BotChat::SayToParty(me, text);
        }

        // What the route costs (each hop's price, as ActivateTaxiPathTo adds them without an
        // npc). False: a hop with no path.
        bool FareOf(std::vector<uint32> const& route, uint32& fare)
        {
            fare = 0;
            for (size_t i = 1; i < route.size(); ++i)
            {
                uint32 path = 0, cost = 0;
                sObjectMgr.GetTaxiPath(route[i - 1], route[i], path, cost);
                if (!path)
                    return false;
                fare += cost;
            }
            return true;
        }

        TaxiNodesEntry const* SourceOf(State const& state)
        {
            return state.route.empty() ? nullptr : sObjectMgr.GetTaxiNodeEntry(state.route.front());
        }

        float DistToNode(Player const* me, TaxiNodesEntry const* node)
        {
            return me->GetDistance2d(node->x, node->y);
        }

        // He can pay `copper` for it now (on its map: his money is touched on this thread).
        bool CanLend(Player* me, Player* leader, uint32 copper)
        {
            return leader->IsInWorld() && leader->IsInMap(me) && leader->GetMoney() >= copper &&
                uint64(me->GetMoney()) + copper <= me->GetMaxMoney();
        }

        void Stay(Player* me, Player* leader, State& state, std::vector<std::string> const& tags, char const* key, uint32 copper = 0)
        {
            state.phase = State::Phase::None;
            Say(me, leader, tags, key, copper);
            if (!sCommanderMgr.SetStay(me, true))
                sLog.Out(LOG_BASIC, LOG_LVL_DETAIL, "[Companion] %s could not be told to wait at the flight master (no commander yet).", me->GetName());
        }

        void Hold(Player* me)
        {
            me->GetMotionMaster()->Clear(false, true);
            me->GetMotionMaster()->MoveIdle();
        }

        void StartBoarding(Player* me, State& state, uint32 now)
        {
            state.phase = State::Phase::Boarding;
            state.boardAtMs = now + urand(BOARD_MIN_MS, BOARD_MAX_MS);
            state.walkSinceMs = 0;
            Hold(me);
        }

        // Short of the fare: asks him for the rest, or waits at once when he cannot give it.
        void AskLoan(Player* me, Player* leader, State& state, std::vector<std::string> const& tags, uint32 missing)
        {
            if (!CanLend(me, leader, missing))
            {
                Stay(me, leader, state, tags, "fly.broke", missing);
                return;
            }
            if (!sRequestBoard.MayAsk(me->GetObjectGuid(), Requests::Intent::Fare))
            {
                Stay(me, leader, state, tags, "fly.wait");
                return;
            }
            BotShared::Phrases::Vars vars;
            vars["leader"] = leader->GetName();
            vars["gold"] = BotShared::Phrases::Money(BotShared::I18n::OfParty(me), missing);
            Requests::Ask ask;
            ask.intent = Requests::Intent::Fare;
            ask.text = BotShared::Phrases::Say(BotShared::I18n::OfParty(me), "fly.loan.ask", tags, vars);
            ask.options = {
                { "yes", BotShared::Phrases::Word(BotShared::I18n::OfParty(me), "fly.loan.opt.yes") },
                { "no", BotShared::Phrases::Word(BotShared::I18n::OfParty(me), "fly.loan.opt.no") },
            };
            ask.fallback = "no";
            state.requestId = sRequestBoard.Open(me, leader, ask);
            if (!state.requestId)
            {
                Stay(me, leader, state, tags, "fly.wait");
                return;
            }
            state.phase = State::Phase::Asking;
            Hold(me);
        }

        // In the air: his flight ends sooner than ours (he landed early) and that point is our
        // next stop: we land there too.
        void LandWithHim(Player* me, Player* leader, State& state)
        {
            if (leader->IsTaxiFlying())
            {
                auto const& his = leader->GetTaxi().GetTaxiDestinations();
                if (!his.empty())
                    state.leaderEnd = his.back();
            }
            auto const& mine = me->GetTaxi().GetTaxiDestinations();
            if (!state.leaderEnd || mine.size() <= 2 || mine.back() == state.leaderEnd ||
                me->GetTaxi().GetTaxiDestination() != state.leaderEnd)
                return;
            if (me->TaxiLandEarly())
                sLog.Out(LOG_BASIC, LOG_LVL_DETAIL, "[Companion] %s lands early with %s at taxi node %u.",
                    me->GetName(), leader->GetName(), state.leaderEnd);
        }

        // He has just taken off from a node next to it: fly after him, or ask for the fare.
        bool Start(Player* me, Player* leader, State& state, bool staying, std::vector<std::string> const& tags, uint32 now)
        {
            if (state.handled || staying || !leader->IsTaxiFlying())
                return false;
            state.handled = true;

            auto const& nodes = leader->GetTaxi().GetTaxiDestinations();
            state.route.assign(nodes.begin(), nodes.end());
            state.leaderEnd = state.route.empty() ? 0 : state.route.back();
            TaxiNodesEntry const* source = SourceOf(state);
            if (state.route.size() < 2 || !source || !me->IsAlive() || me->IsInCombat() ||
                source->map_id != me->GetMapId() || DistToNode(me, source) > FROM_YD)
                return false;

            uint32 fare = 0;
            if (!FareOf(state.route, fare))
                return false;
            if (me->GetMoney() >= fare)
                StartBoarding(me, state, now);
            else
                AskLoan(me, leader, state, tags, fare - me->GetMoney());
            return state.phase != State::Phase::None;
        }

        bool UpdateAsking(Player* me, Player* leader, State& state, bool staying, std::vector<std::string> const& tags, uint32 now)
        {
            Requests::Status const status = sRequestBoard.Poll(state.requestId);
            if (status.state == Requests::State::Open)
            {
                if (staying)
                {
                    sRequestBoard.Close(state.requestId, Requests::Outcome::Cancelled);
                    state.requestId = 0;
                    state.phase = State::Phase::None;
                    return false;
                }
                return !me->IsInCombat();
            }
            uint32 const id = state.requestId;
            state.requestId = 0;
            if (status.state == Requests::State::None)
            {
                state.phase = State::Phase::None;
                return false;
            }
            if (status.state != Requests::State::Answered || status.answer != "yes")
            {
                sRequestBoard.Close(id, status.state == Requests::State::Expired ? Requests::Outcome::Expired : Requests::Outcome::Declined);
                Stay(me, leader, state, tags, "fly.wait");
                return false;
            }
            sRequestBoard.Close(id, Requests::Outcome::Accepted);

            uint32 fare = 0;
            if (!FareOf(state.route, fare))
            {
                state.phase = State::Phase::None;
                return false;
            }
            uint32 const missing = me->GetMoney() >= fare ? 0 : fare - me->GetMoney();
            if (missing)
            {
                if (!CanLend(me, leader, missing))
                {
                    Stay(me, leader, state, tags, "fly.broke", missing);
                    return false;
                }
                leader->ModifyMoney(-int32(missing));
                me->ModifyMoney(int32(missing));
                leader->SaveInventoryAndGoldToDB();
                me->SaveInventoryAndGoldToDB();
                sLog.Out(LOG_BASIC, LOG_LVL_DETAIL, "[Companion] %s lent %s %u copper for the flight.", leader->GetName(), me->GetName(), missing);
            }
            Say(me, leader, tags, "fly.loan.thanks");
            StartBoarding(me, state, now);
            return true;
        }

        bool UpdateBoarding(Player* me, Player* leader, State& state, bool staying, uint32 now)
        {
            TaxiNodesEntry const* source = SourceOf(state);
            if (staying || !me->IsAlive() || !source || source->map_id != me->GetMapId())
            {
                state.phase = State::Phase::None;
                return false;
            }
            // (a fight first: no take-off in combat; it boards once it is over)
            if (me->IsInCombat())
            {
                state.walkSinceMs = 0;
                return false;
            }

            if (DistToNode(me, source) > BOARD_YD)
            {
                if (!state.walkSinceMs)
                {
                    state.walkSinceMs = now;
                    me->GetMotionMaster()->MovePoint(0, source->x, source->y, source->z, MOVE_PATHFINDING | MOVE_RUN_MODE);
                }
                else if (WorldTimer::getMSTimeDiff(state.walkSinceMs, now) >= WALK_GIVE_UP_MS)
                {
                    sLog.Out(LOG_BASIC, LOG_LVL_DETAIL, "[Companion] %s did not reach taxi node %u to fly after %s.",
                        me->GetName(), state.route.front(), leader->GetName());
                    state.phase = State::Phase::None;
                    return false;
                }
                return true;
            }
            if (int32(now - state.boardAtMs) < 0)
                return true;

            uint32 fare = 0;
            if (!FareOf(state.route, fare) || me->GetMoney() < fare)
            {
                state.phase = State::Phase::None;
                return false;
            }
            Hold(me);
            // (his route: the nodes are his, not checked against its own)
            if (!me->ActivateTaxiPathTo(state.route, nullptr, 0, true))
            {
                sLog.Out(LOG_BASIC, LOG_LVL_DETAIL, "[Companion] %s could not take the flight from node %u after %s.",
                    me->GetName(), state.route.front(), leader->GetName());
                state.phase = State::Phase::None;
                return false;
            }
            state.phase = State::Phase::Flying;
            sLog.Out(LOG_BASIC, LOG_LVL_DETAIL, "[Companion] %s flies after %s (nodes %u -> %u, %u copper).", me->GetName(),
                leader->GetName(), state.route.front(), state.route.back(), fare);
            return true;
        }
    }

    bool Update(Player* me, Player* leader, State& state, bool staying, std::vector<std::string> const& tags)
    {
        if (me->IsTaxiFlying())
        {
            state.phase = State::Phase::Flying;
            LandWithHim(me, leader, state);
            return true;
        }
        if (state.phase == State::Phase::Flying)
            state.phase = State::Phase::None;  // landed

        uint32 const now = std::max<uint32>(WorldTimer::getMSTime(), 1);
        switch (state.phase)
        {
            case State::Phase::Asking:
                return UpdateAsking(me, leader, state, staying, tags, now);
            case State::Phase::Boarding:
                return UpdateBoarding(me, leader, state, staying, now);
            default:
                break;
        }

        // He is down again: the next take-off is a new one.
        if (!leader->IsTaxiFlying())
        {
            state.handled = false;
            return false;
        }
        return Start(me, leader, state, staying, tags, now);
    }
}
}
