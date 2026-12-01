#include "Commander/ThreatFeed.h"
#include "Commander/CommanderMgr.h"
#include "Commander/Commands/PlayerChat.h"
#include "Commander/Perception/WorldModel.h"
#include "Commander/Perception/Forecast/ThreatView.h"
#include "Commander/Perception/Tanks.h"
#include "Commander/Team.h"
#include "Shared/GameNames.h"
#include "TeamBotAI.h"
#include "Group.h"
#include "Map.h"
#include "Player.h"
#include "WorldSession.h"
#include "Timer.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace Commander
{
    namespace
    {
        char const* const PREFIX = "PBTHR";
        size_t const MAX_ROWS = 10;
        size_t const MAX_ENEMY_LINES = 12;

        // In the reader's client language: the addon compares the target line with UnitName("target").
        std::string NameOf(Map* map, ObjectGuid guid, Player const* reader)
        {
            if (guid.IsEmpty())
                return "-";
            if (Unit* unit = map->GetUnit(guid))
                return BotShared::GameNames::UnitName(unit, reader);
            return "?";
        }

        std::string Num(float value)
        {
            if (std::isinf(value) || std::isnan(value))
                return "-";
            char buf[32];
            snprintf(buf, sizeof(buf), "%.0f", value);
            return buf;
        }

        void Send(Player* player, std::string const& body)
        {
            PlayerChat::SendAddonMessage(player, PREFIX, body);
        }

        // Highest threat on the list of anyone but the victim (0 / empty guid = nobody else).
        float SecondThreat(EnemyFacts const& e, ObjectGuid* who)
        {
            float second = 0.0f;
            for (ThreatEntry const& t : e.threat)
                if (t.onList && t.guid != e.victim && t.threat > second)
                {
                    second = t.threat;
                    *who = t.guid;
                }
            return second;
        }

        void AddTarget(Map* map, EnemyFacts const& e, Player const* reader, std::vector<std::string>& out)
        {
            char buf[256];
            snprintf(buf, sizeof(buf), "T;%s;%.0f;%s", NameOf(map, e.guid, reader).c_str(), e.healthPct,
                NameOf(map, e.victim, reader).c_str());
            out.push_back(buf);

            size_t rows = 0;
            for (ThreatEntry const& t : e.threat)
            {
                if (++rows > MAX_ROWS)
                    break;
                std::string flags;
                if (t.guid == e.victim)
                    flags += 'v';
                if (t.inMeleeReach)
                    flags += 'm';
                if (!t.onList)
                    flags += 'n';
                if (!t.partySide)
                    flags += 'o';
                float const headroom = t.partySide ? ThreatView::Headroom(e, t.guid) : ThreatView::NO_LIMIT;
                snprintf(buf, sizeof(buf), "R;%s;%s;%s;%s;%s", NameOf(map, t.guid, reader).c_str(), Num(t.threat).c_str(),
                    Num(t.threatPerSec).c_str(), t.guid == e.victim ? "-" : Num(headroom).c_str(), flags.c_str());
                out.push_back(buf);
            }
        }

        void AddEnemyLines(Map* map, WorldModel const& world, Player const* reader, std::vector<std::string>& out)
        {
            size_t lines = 0;
            for (EnemyFacts const& e : world.enemies)
            {
                if (++lines > MAX_ENEMY_LINES)
                    break;
                ObjectGuid closest;
                float const lead = ThreatView::VictimLead(e, &closest);
                PartyMemberFacts const* victim = world.FindMember(e.victim);
                char const* flags = victim && Tanks::IsTank(*victim) ? "t" : "";
                ObjectGuid secondGuid;
                float const second = SecondThreat(e, &secondGuid);
                char buf[256];
                snprintf(buf, sizeof(buf), "A;%s;%.0f;%s;%s;%s;%s;%s;%s;%s", NameOf(map, e.guid, reader).c_str(), e.healthPct,
                    NameOf(map, e.victim, reader).c_str(), Num(e.victimThreat).c_str(), Num(lead).c_str(),
                    NameOf(map, closest, reader).c_str(), Num(second).c_str(), flags, NameOf(map, secondGuid, reader).c_str());
                out.push_back(buf);
            }
        }
    }

    char const* ThreatWatchName(ThreatWatch mode)
    {
        switch (mode)
        {
            case ThreatWatch::Target: return "target";
            case ThreatWatch::All:    return "all";
            default:                  return "off";
        }
    }

    void ThreatFeed::Push(TeamBotAI* bot, WorldModel const& world, uint32 nowMs)
    {
        if (m_lastPushMs && WorldTimer::getMSTimeDiff(m_lastPushMs, nowMs) < INTERVAL_MS)
            return;
        m_lastPushMs = nowMs;

        Map* map = bot->me->GetMap();
        for (Player* member : Team::Members(bot->me))
        {
            if (!member || !member->IsInWorld() || member->GetMap() != map || !member->GetSession())
                continue;
            ThreatWatch const mode = sCommanderMgr.GetThreatWatch(member->GetObjectGuid());
            if (mode == ThreatWatch::Off)
                continue;

            std::vector<std::string> lines;
            if (EnemyFacts const* target = world.FindEnemy(member->GetSelectionGuid()))
                AddTarget(map, *target, member, lines);
            if (mode == ThreatWatch::All)
                AddEnemyLines(map, world, member, lines);

            bool& sentEmpty = m_sentEmpty[member->GetObjectGuid().GetRawValue()];
            if (lines.empty() && sentEmpty)
                continue;
            sentEmpty = lines.empty();

            Send(member, "B");
            for (std::string const& line : lines)
                Send(member, line);
            Send(member, "E");
        }
    }
}
