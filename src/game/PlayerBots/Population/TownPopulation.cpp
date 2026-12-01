#include "Population/TownPopulation.h"
#include "Population/HiddenSpot.h"
#include "Population/PlaceAnchors.h"
#include "Population/Observers.h"
#include "Population/PopulationIdentity.h"
#include "Population/PopulationMgr.h"
#include "Population/Settlements.h"
#include "Config/Config.h"
#include "Database/DatabaseEnv.h"
#include "GameObjectDefines.h"
#include "Log.h"
#include "Map.h"
#include "MapManager.h"
#include "ObjectMgr.h"
#include "SharedDefines.h"
#include "Timer.h"
#include "UnitDefines.h"
#include "Utilities/Random.h"
#include "World.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include <sstream>

namespace Population
{
    namespace
    {
        uint32 const TICK_MS = 5 * IN_MILLISECONDS;
        // Creatures this far beyond the core give the residents' levels.
        float const LEVEL_SCAN_YD = 400.0f;
        // Of the residents: walking between the anchors (sitting: SitterShareOf).
        float const MOVER_SHARE = 0.15f;
        // Neutral towns: residents of the observer's side this often (percent).
        uint32 const OWN_SIDE_PCT = 75;
        // Of the residents (a town of at least CIRCLE_TOWN_MIN): in talking groups of 2-4
        // (Life/Pastimes/ChatCircle.h, ambient flow doc §5) by a fire, the inn, the flight master.
        float const GATHER_SHARE = 0.3f;
        uint32 const CIRCLE_TOWN_MIN = 4;
        uint32 const CIRCLE_SIZE_MIN = 2, CIRCLE_SIZE_MAX = 4;
        uint32 const CIRCLE_TRIES = 6;
        // In front of the NPC / object; around a fire this far out.
        float const CIRCLE_MIN_YD = 5.0f, CIRCLE_MAX_YD = 9.0f;
        float const FIRE_CIRCLE_YD = 2.2f;
        // How long the talk lasts.
        uint32 const CIRCLE_MIN_MS = 90 * IN_MILLISECONDS, CIRCLE_MAX_MS = 240 * IN_MILLISECONDS;
        // Start area newcomers: this far from the start spot (not on it, where new characters
        // appear), no hunted creature this close (else the clearest of the tries).
        float const NEWCOMER_MIN_YD = 6.0f, NEWCOMER_MAX_YD = 25.0f;
        float const NEWCOMER_MOB_CLEAR_YD = 30.0f;
        uint32 const NEWCOMER_SPOT_TRIES = 8;
        // Their instructor: a veteran, there as long as the place is filled (the town empties
        // without a player: he goes too).
        uint8 const INSTRUCTOR_LEVEL = 60;
        uint32 const INSTRUCTOR_LIFETIME_MS = 6 * HOUR * IN_MILLISECONDS;

        // Where groups stand (weight per anchor type).
        uint32 CircleWeight(std::string const& type, bool object)
        {
            if (type == "fire")
                return 3;
            if (type == "inn" || type == "flight" || type == "quest")
                return 2;
            if ((type == "smith" && !object) || type == "vendor" || type == "mail")
                return 1;
            return 0;
        }

        // Residents at full hour factor and PopBot.Town.Scale 1 (user 2026-11-19: Goldshire
        // 10-15 in town, about 15-20 seen at its edge with the hunters around it).
        uint32 ResidentsOf(SettlementKind kind)
        {
            switch (kind)
            {
                case SettlementKind::Capital:   return 0;   // CityDirector
                case SettlementKind::StartArea: return 10;
                case SettlementKind::Town:      return 14;
                case SettlementKind::Camp:      return 4;
                case SettlementKind::Manual:    return 8;
            }
            return 0;
        }

        uint32 CapacityOf(std::string const& type)
        {
            if (type == "chair" || type == "trainer")
                return 1;
            if (type == "fire" || type == "inn" || type == "quest")
                return 3;
            return 2;
        }

        // Stand candidates per anchor type (the smith and the quest givers are busy).
        uint32 StandWeight(std::string const& type)
        {
            if (type == "smith" || type == "quest")
                return 3;
            if (type == "inn")
                return 2;
            if (type == "vendor" || type == "trainer" || type == "mail" || type == "flight")
                return 1;
            return 0;   // chairs and fires are for sitters
        }

        uint32 Clamp(int32 value, uint32 lo, uint32 hi)
        {
            if (value < int32(lo))
                return lo;
            if (uint32(value) > hi)
                return hi;
            return uint32(value);
        }

        std::string JoinIds(std::vector<uint32> const& ids)
        {
            std::ostringstream out;
            for (size_t i = 0; i < ids.size(); ++i)
                out << (i ? "," : "") << ids[i];
            return out.str();
        }

        template <class T>
        void Shuffle(std::vector<T>& v)
        {
            for (size_t i = v.size(); i > 1; --i)
                std::swap(v[i - 1], v[urand(0, uint32(i - 1))]);
        }

        float FacingTo(float x, float y, float tx, float ty)
        {
            float o = std::atan2(ty - y, tx - x);
            if (o < 0.0f)
                o += 2.0f * float(M_PI);
            return o;
        }

        // A stand spot at the anchor: in front of an NPC, all around an object.
        bool StandSpotAt(Map* map, TownAnchor const& a, Waypoint& out)
        {
            return a.object
                ? CityDirector::PickStandSpot(map, a.spot, 1.5f, 4.0f, float(M_PI), out)
                : CityDirector::PickStandSpot(map, a.spot, 3.0f, 6.0f, 0.8f, out);
        }

        // Of the residents, sitting (chairs, fires): a start area's crowd is outside at the
        // quest givers, not in the abbey's chairs (user 2026-11-19, Northshire looked empty).
        float SitterShareOf(SettlementKind kind)
        {
            switch (kind)
            {
                case SettlementKind::StartArea: return 0.15f;
                case SettlementKind::Camp:      return 0.25f;
                default:                        return 0.4f;
            }
        }
    }

    void TownDirector::LoadConfig()
    {
        m_enabled = sConfig.GetBoolDefault("PopBot.Town.Enable", true);
        m_scale = float(Clamp(sConfig.GetIntDefault("PopBot.Town.ScalePct", 100), 0, 300)) / 100.0f;
        m_emptyGraceMs = Clamp(sConfig.GetIntDefault("PopBot.City.EmptyGraceSec", 120), 0, 3600) * IN_MILLISECONDS;
    }

    TownState const* TownDirector::FindState(uint32 settlementId) const
    {
        for (TownState const& s : m_states)
            if (s.settlement->id == settlementId)
                return &s;
        return nullptr;
    }

    void TownDirector::LoadAnchors(Settlements const& settlements)
    {
        std::vector<TownState> states;
        for (Settlement const& s : settlements.All())
        {
            if (!ResidentsOf(s.kind))
                continue;
            TownState t;
            t.settlement = &s;
            // keep presence across reloads
            for (TownState const& old : m_states)
            {
                if (old.settlement->mapId == s.mapId && std::fabs(old.settlement->x - s.x) < 1.0f && std::fabs(old.settlement->y - s.y) < 1.0f)
                {
                    t.playerPresent = old.playerPresent;
                    t.lastPlayerSeenMs = old.lastPlayerSeenMs;
                }
            }
            states.push_back(std::move(t));
        }

        auto townAt = [&states](uint32 mapId, float x, float y) -> TownState*
        {
            TownState* best = nullptr;
            float bestDist = 0.0f;
            for (TownState& t : states)
            {
                Settlement const& s = *t.settlement;
                if (s.mapId != mapId)
                    continue;
                float const d = std::sqrt((x - s.x) * (x - s.x) + (y - s.y) * (y - s.y));
                if (d <= s.coreYd + ANCHOR_MARGIN_YD && (!best || d < bestDist))
                {
                    best = &t;
                    bestDist = d;
                }
            }
            return best;
        };

        auto addAnchor = [](TownState& t, TownAnchor anchor) -> bool
        {
            // Same spawn for several patches / duplicates: keep one.
            for (TownAnchor const& a : t.anchors)
                if (a.spot.type == anchor.spot.type && std::fabs(a.spot.x - anchor.spot.x) < 1.0f && std::fabs(a.spot.y - anchor.spot.y) < 1.0f)
                    return false;
            t.anchors.push_back(std::move(anchor));
            return true;
        };

        uint32 const patch = sWorld.GetWowPatch();
        uint32 npcCount = 0, objectCount = 0;

        std::vector<uint32> npcEntries;
        for (auto const& itr : sObjectMgr.GetCreatureInfoMap())
            if (itr.second && NpcAnchorType(itr.second.get()))
                npcEntries.push_back(itr.first);
        if (!npcEntries.empty())
        {
            std::unique_ptr<QueryResult> result = WorldDatabase.PQuery(
                "SELECT `id`, `map`, `position_x`, `position_y`, `position_z`, `orientation` FROM `creature` "
                "WHERE `map` IN (0, 1) AND `patch_min` <= %u AND `patch_max` >= %u AND `id` IN (%s) "
                "AND `guid` NOT IN (SELECT `guid` FROM `game_event_creature`)",
                patch, patch, JoinIds(npcEntries).c_str());
            if (result)
            {
                do
                {
                    Field* f = result->Fetch();
                    CreatureInfo const* info = sObjectMgr.GetCreatureTemplate(f[0].GetUInt32());
                    TownState* t = townAt(f[1].GetUInt32(), f[2].GetFloat(), f[3].GetFloat());
                    char const* type = NpcAnchorType(info);
                    if (!t || !type)
                        continue;
                    TownAnchor a;
                    a.spot.type = type;
                    a.spot.label = info->name;
                    a.spot.x = f[2].GetFloat();
                    a.spot.y = f[3].GetFloat();
                    a.spot.z = f[4].GetFloat();
                    a.spot.o = f[5].GetFloat();
                    a.spot.capacity = CapacityOf(a.spot.type);
                    if (addAnchor(*t, std::move(a)))
                        ++npcCount;
                } while (result->NextRow());
            }
        }

        std::vector<uint32> objectEntries;
        for (auto const& itr : sObjectMgr.GetGameObjectInfoMap())
            if (itr.second && ObjectAnchorType(itr.second.get()))
                objectEntries.push_back(itr.first);
        if (!objectEntries.empty())
        {
            std::unique_ptr<QueryResult> result = WorldDatabase.PQuery(
                "SELECT `id`, `map`, `position_x`, `position_y`, `position_z`, `orientation` FROM `gameobject` "
                "WHERE `map` IN (0, 1) AND `patch_min` <= %u AND `patch_max` >= %u AND `id` IN (%s) "
                "AND `guid` NOT IN (SELECT `guid` FROM `game_event_gameobject`)",
                patch, patch, JoinIds(objectEntries).c_str());
            if (result)
            {
                do
                {
                    Field* f = result->Fetch();
                    GameObjectInfo const* info = sObjectMgr.GetGameObjectTemplate(f[0].GetUInt32());
                    TownState* t = townAt(f[1].GetUInt32(), f[2].GetFloat(), f[3].GetFloat());
                    char const* type = info ? ObjectAnchorType(info) : nullptr;
                    if (!t || !type)
                        continue;
                    TownAnchor a;
                    a.spot.type = type;
                    a.spot.label = info->name;
                    a.spot.x = f[2].GetFloat();
                    a.spot.y = f[3].GetFloat();
                    a.spot.z = f[4].GetFloat();
                    a.spot.o = f[5].GetFloat();
                    a.spot.capacity = CapacityOf(a.spot.type);
                    a.object = true;
                    if (info->type == GAMEOBJECT_TYPE_CHAIR)
                        a.chairEntry = info->id;
                    if (addAnchor(*t, std::move(a)))
                        ++objectCount;
                } while (result->NextRow());
            }
        }

        // Where the residents go during their day (same order as the anchors).
        for (TownState& t : states)
        {
            auto places = std::make_shared<std::vector<PlaceAnchor>>();
            bool const startArea = t.settlement->kind == SettlementKind::StartArea;
            for (TownAnchor const& a : t.anchors)
            {
                PlaceAnchor p;
                p.type = a.spot.type;
                p.x = a.spot.x;
                p.y = a.spot.y;
                p.z = a.spot.z;
                p.o = a.spot.o;
                p.object = a.object;
                p.exactSpot = a.spot.exactSpot;
                p.chairEntry = a.chairEntry;
                p.visitWeight = VisitWeight(p.type, startArea);
                places->push_back(std::move(p));
            }
            t.places = std::move(places);
        }

        // A start area's newcomers: every class its races can be, both genders.
        for (TownState& t : states)
        {
            Settlement const& s = *t.settlement;
            if (s.kind != SettlementKind::StartArea || !s.raceMask)
                continue;
            for (uint8 classId = 1; classId < MAX_CLASSES; ++classId)
            {
                uint32 mask = 0;
                for (uint8 race = 1; race < MAX_RACES; ++race)
                    if (((1u << (race - 1)) & s.raceMask) && Identity::IsValidCombo(race, classId))
                        mask |= 1u << (race - 1);
                if (!mask)
                    continue;
                for (uint8 gender : { uint8(GENDER_MALE), uint8(GENDER_FEMALE) })
                {
                    NewcomerSlot slot;
                    slot.classId = classId;
                    slot.gender = gender;
                    slot.raceMask = mask;
                    t.newcomers.push_back(slot);
                }
            }
        }

        // The levels the place is for: what lives around it (middle half of the creatures).
        for (TownState& t : states)
        {
            Settlement const& s = *t.settlement;
            std::vector<uint8> lows, highs;
            for (FieldSpot const* spot : m_spots.Around(s.mapId, s.x, s.y, 0.0f, s.coreYd + LEVEL_SCAN_YD))
            {
                lows.push_back(spot->levelMin);
                highs.push_back(spot->levelMax);
            }
            if (lows.empty())
                continue;
            std::sort(lows.begin(), lows.end());
            std::sort(highs.begin(), highs.end());
            t.levelMin = uint8(Clamp(lows[lows.size() / 4], 1, 60));
            t.levelMax = uint8(Clamp(highs[highs.size() * 3 / 4] + 2, t.levelMin, 60));
        }

        m_states = std::move(states);
        sLog.Out(LOG_BASIC, LOG_LVL_MINIMAL, "[PopBot] Town anchors: %u NPCs, %u objects in %u places.",
            npcCount, objectCount, uint32(m_states.size()));
    }

    TownTargets TownDirector::TargetsFor(TownState const& town, float hourFactor) const
    {
        uint32 seats = 0, room = 0;
        for (TownAnchor const& a : town.anchors)
        {
            room += a.spot.capacity;
            if (a.spot.type == "chair" || a.spot.type == "fire")
                seats += a.spot.capacity;
        }

        TownTargets t;
        t.total = std::min(room, uint32(std::lround(float(ResidentsOf(town.settlement->kind)) * m_scale * hourFactor)));
        t.sitter = std::min(seats, uint32(std::lround(float(t.total) * SitterShareOf(town.settlement->kind))));
        t.mover = std::min(t.total - t.sitter, uint32(std::lround(float(t.total) * MOVER_SHARE)));
        if (t.total >= CIRCLE_TOWN_MIN)
            t.gatherer = std::min(t.total - t.sitter - t.mover, uint32(std::lround(float(t.total) * GATHER_SHARE)));
        return t;
    }

    bool TownDirector::PickHiddenSpot(uint32 settlementId, float x, float y, float z, Observers const& observers, Waypoint& out) const
    {
        TownState const* town = FindState(settlementId);
        if (!town)
            return false;
        Map* map = sMapMgr.FindMap(town->settlement->mapId, 0);
        if (!map)
            return false;

        std::vector<Waypoint> known;
        for (TownAnchor const& a : town->anchors)
        {
            Waypoint w;
            if (a.spot.type != "chair" && StandSpotAt(map, a, w))
                known.push_back(w);
        }
        return Population::PickHiddenSpot(map, known, x, y, z, observers, out);
    }

    void TownDirector::FillResident(TownState const& town, CityRole role, SpawnRequest& out) const
    {
        Settlement const& s = *town.settlement;
        out = SpawnRequest();
        out.kind = BotKind::Town;
        out.settlementId = s.id;
        out.role = role;
        out.places = town.places;
        out.mapId = s.mapId;
        out.minLevel = town.levelMin;
        out.maxLevel = town.levelMax;
        // The side that lives here; both: mostly the observer's.
        if (s.alliance && s.horde)
        {
            uint32 const own = town.observerTeam == HORDE ? HORDE : ALLIANCE;
            out.team = urand(0, 99) < OWN_SIDE_PCT ? own : (own == HORDE ? ALLIANCE : HORDE);
        }
        else
            out.team = s.horde ? HORDE : ALLIANCE;
        // A start area: only the races beginning there.
        out.raceMask = s.raceMask;
    }

    bool TownDirector::BuildCircle(TownState const& town, uint32 size, std::vector<SpawnRequest>& out) const
    {
        Settlement const& s = *town.settlement;
        Map* map = sMapMgr.FindMap(s.mapId, 0);
        if (!map || size < 2)
            return false;

        // Where people stand together: by a fire, the inn, the flight master, a quest giver.
        std::vector<TownAnchor const*> spots;
        for (TownAnchor const& a : town.anchors)
        {
            uint32 const weight = CircleWeight(a.spot.type, a.object);
            for (uint32 w = 0; w < weight; ++w)
                spots.push_back(&a);
        }
        Shuffle(spots);

        uint32 tries = 0;
        for (TownAnchor const* a : spots)
        {
            if (++tries > CIRCLE_TRIES)
                break;
            auto circle = std::make_shared<Life::Pastimes::ChatCircle>();
            circle->size = size;
            circle->radiusYd = Life::Pastimes::ChatCircles::RadiusFor(size);
            if (a->spot.type == "fire")
            {
                // Around the fire itself.
                circle->x = a->spot.x;
                circle->y = a->spot.y;
                circle->z = a->spot.z;
                circle->radiusYd = std::max(circle->radiusYd, FIRE_CIRCLE_YD);
            }
            else
            {
                // A few steps in front of the NPC or object, in the open.
                Waypoint w;
                if (!CityDirector::PickStandSpot(map, a->spot, CIRCLE_MIN_YD, CIRCLE_MAX_YD, 1.0f, w))
                    continue;
                circle->x = w.x;
                circle->y = w.y;
                circle->z = w.z;
            }
            circle->startAngle = frand(0.0f, 2.0f * float(M_PI));
            circle->untilMs = WorldTimer::getMSTime() + urand(CIRCLE_MIN_MS, CIRCLE_MAX_MS);

            std::vector<SpawnRequest> requests;
            for (uint32 slot = 0; slot < size; ++slot)
            {
                float x, y;
                Life::Pastimes::ChatCircles::SlotPosition(*circle, slot, x, y);
                float const z = map->GetHeight(x, y, circle->z + 2.0f);
                if (z <= INVALID_HEIGHT || std::fabs(z - circle->z) > 1.0f ||
                    !map->isInLineOfSight(circle->x, circle->y, circle->z + 1.5f, x, y, z + 1.5f))
                    break;
                SpawnRequest r;
                FillResident(town, CityRole::Gatherer, r);
                r.x = x;
                r.y = y;
                r.z = z;
                r.hasFacePoint = true;
                r.faceX = circle->x;
                r.faceY = circle->y;
                r.o = FacingTo(x, y, circle->x, circle->y);
                r.circle = circle;
                r.circleSlot = slot;
                requests.push_back(std::move(r));
            }
            if (requests.size() != size)
                continue;
            out = std::move(requests);
            return true;
        }
        return false;
    }

    bool TownDirector::BuildRequest(TownState const& town, CityRole role, CityCounts const& counts, SpawnRequest& out) const
    {
        Settlement const& s = *town.settlement;
        Map* map = sMapMgr.FindMap(s.mapId, 0);
        if (!map)
            return false;

        FillResident(town, role, out);

        auto hasRoom = [&](size_t i)
        {
            return i >= counts.anchorUse.size() || counts.anchorUse[i] < town.anchors[i].spot.capacity;
        };

        if (role == CityRole::Mover)
        {
            std::vector<TownAnchor const*> spots;
            for (TownAnchor const& a : town.anchors)
                if (StandWeight(a.spot.type))
                    spots.push_back(&a);
            Shuffle(spots);
            for (TownAnchor const* a : spots)
            {
                Waypoint w;
                if (StandSpotAt(map, *a, w))
                    out.route.push_back(w);
                if (out.route.size() >= 6)
                    break;
            }
            if (out.route.size() < 2)
                return false;
            Waypoint const& start = out.route.front();
            out.x = start.x;
            out.y = start.y;
            out.z = start.z;
            out.hasFacePoint = true;
            out.faceX = start.faceX;
            out.faceY = start.faceY;
            out.o = FacingTo(start.x, start.y, start.faceX, start.faceY);
            return true;
        }

        // Sitter: a free chair (most of the time) or a place by a fire. Stand: an anchor with room.
        std::vector<int32> candidates;
        for (size_t i = 0; i < town.anchors.size(); ++i)
        {
            if (!hasRoom(i))
                continue;
            std::string const& type = town.anchors[i].spot.type;
            uint32 const weight = role == CityRole::Sitter
                ? (type == "chair" ? 3 : type == "fire" ? 1 : 0)
                : StandWeight(type);
            for (uint32 w = 0; w < weight; ++w)
                candidates.push_back(int32(i));
        }
        Shuffle(candidates);

        for (int32 index : candidates)
        {
            TownAnchor const& a = town.anchors[index];
            if (a.chairEntry)
            {
                // Beside the chair (the AI sits down on it: GameObject::Use, and gets back
                // here when it stands up). Not in the chair: no path leads out of its
                // collision (Life/Errands/Trip/StepOff.h).
                Waypoint w;
                if (!CityDirector::PickStandSpot(map, a.spot, 1.0f, 2.2f, float(M_PI), w))
                    continue;
                out.anchorIndex = index;
                out.chairEntry = a.chairEntry;
                out.x = w.x;
                out.y = w.y;
                out.z = w.z;
                out.hasFacePoint = true;
                out.faceX = a.spot.x;
                out.faceY = a.spot.y;
                out.o = FacingTo(w.x, w.y, a.spot.x, a.spot.y);
                return true;
            }

            Waypoint w;
            bool const ok = role == CityRole::Sitter
                ? CityDirector::PickStandSpot(map, a.spot, 2.0f, 4.0f, float(M_PI), w)
                : StandSpotAt(map, a, w);
            if (!ok)
                continue;
            out.anchorIndex = index;
            out.x = w.x;
            out.y = w.y;
            out.z = w.z;
            out.hasFacePoint = true;
            out.faceX = w.faceX;
            out.faceY = w.faceY;
            out.o = FacingTo(w.x, w.y, w.faceX, w.faceY);
            return true;
        }
        return false;
    }

    std::vector<DrillGrounds::KeepAway> TownDirector::DrillKeepAway(Settlement const& s) const
    {
        using DrillGrounds::KeepAway;
        std::vector<KeepAway> out;
        float const r = DrillGrounds::REACH_YD;
        uint32 const patch = sWorld.GetWowPatch();

        // Every creature of the camp (not only the anchors: guards, ambient NPCs), by its spawn.
        std::unique_ptr<QueryResult> result = WorldDatabase.PQuery(
            "SELECT `id`, `position_x`, `position_y` FROM `creature` WHERE `map` = %u AND `patch_min` <= %u AND `patch_max` >= %u "
            "AND `position_x` BETWEEN %f AND %f AND `position_y` BETWEEN %f AND %f "
            "AND `guid` NOT IN (SELECT `guid` FROM `game_event_creature`)",
            s.mapId, patch, patch, s.x - r, s.x + r, s.y - r, s.y + r);
        if (result)
        {
            do
            {
                Field* f = result->Fetch();
                CreatureInfo const* info = sObjectMgr.GetCreatureTemplate(f[0].GetUInt32());
                if (!info || info->type == CREATURE_TYPE_CRITTER)
                    continue;
                bool const giver = (info->npc_flags & UNIT_NPC_FLAG_QUESTGIVER) != 0;
                out.push_back({ f[1].GetFloat(), f[2].GetFloat(), giver ? DrillGrounds::QUEST_GIVER_YD : DrillGrounds::CREATURE_YD });
            } while (result->NextRow());
        }

        // Fires, tents, crates ... A fire is a cooking fire (spell focus 4) with a trap on it that
        // burns (Valley of Trials: Fire 3084 + Campfire 2061 at one spot).
        result = WorldDatabase.PQuery(
            "SELECT `id`, `position_x`, `position_y` FROM `gameobject` WHERE `map` = %u AND `patch_min` <= %u AND `patch_max` >= %u "
            "AND `position_x` BETWEEN %f AND %f AND `position_y` BETWEEN %f AND %f "
            "AND `guid` NOT IN (SELECT `guid` FROM `game_event_gameobject`)",
            s.mapId, patch, patch, s.x - r, s.x + r, s.y - r, s.y + r);
        if (result)
        {
            do
            {
                Field* f = result->Fetch();
                GameObjectInfo const* info = sObjectMgr.GetGameObjectTemplate(f[0].GetUInt32());
                if (!info)
                    continue;
                bool const fire = (info->type == GAMEOBJECT_TYPE_SPELL_FOCUS && info->spellFocus.focusId == 4) ||
                                  info->type == GAMEOBJECT_TYPE_TRAP;
                out.push_back({ f[1].GetFloat(), f[2].GetFloat(), fire ? DrillGrounds::FIRE_YD : DrillGrounds::OBJECT_YD });
            } while (result->NextRow());
        }
        return out;
    }

    bool TownDirector::BuildInstructor(TownState const& town, SpawnRequest& out) const
    {
        Settlement const& s = *town.settlement;
        std::vector<uint8> races;
        for (uint8 race = 1; race < MAX_RACES; ++race)
            if (((1u << (race - 1)) & s.raceMask) && Identity::IsValidCombo(race, CLASS_WARRIOR))
                races.push_back(race);
        if (races.empty() || !town.drill.ready)
            return false;

        FillResident(town, CityRole::Instructor, out);
        out.places.reset();
        out.race = races[urand(0, uint32(races.size()) - 1)];
        out.raceMask = 1u << (out.race - 1);
        out.classId = CLASS_WARRIOR;
        out.level = INSTRUCTOR_LEVEL;
        out.minLevel = INSTRUCTOR_LEVEL;
        out.maxLevel = INSTRUCTOR_LEVEL;
        out.lifetimeMs = INSTRUCTOR_LIFETIME_MS;
        Waypoint const& w = town.drill.instructor;
        out.x = w.x;
        out.y = w.y;
        out.z = w.z;
        out.hasFacePoint = true;
        out.faceX = w.faceX;
        out.faceY = w.faceY;
        out.o = FacingTo(w.x, w.y, w.faceX, w.faceY);
        return true;
    }

    bool TownDirector::BuildNewcomer(TownState const& town, size_t slotIndex, SpawnRequest& out)
    {
        Settlement const& s = *town.settlement;
        Map* map = sMapMgr.FindMap(s.mapId, 0);
        if (!map)
            return false;

        NewcomerSlot const& slot = town.newcomers[slotIndex];
        FillResident(town, CityRole::Newcomer, out);
        // He waits here (PopulationBotAI::UpdateIdle), no day in the place.
        out.places.reset();
        out.classId = slot.classId;
        out.gender = slot.gender;
        out.raceMask = slot.raceMask;
        out.level = 1;
        out.minLevel = 1;
        out.maxLevel = 1;

        // His place in the ranks, facing the instructor.
        if (town.drill.ready && slotIndex < town.drill.ranks.size())
        {
            Waypoint const& w = town.drill.ranks[slotIndex];
            out.x = w.x;
            out.y = w.y;
            out.z = w.z;
            out.hasFacePoint = true;
            out.faceX = w.faceX;
            out.faceY = w.faceY;
            out.o = FacingTo(w.x, w.y, w.faceX, w.faceY);
            return true;
        }

        // No drill ground: around the start spot, facing it, away from what the new players hunt.
        CityAnchor start;
        start.x = s.x;
        start.y = s.y;
        start.z = s.z;
        start.o = frand(0.0f, 2.0f * float(M_PI));
        bool found = false;
        float bestClear = -1.0f;
        Waypoint best;
        for (uint32 tries = 0; tries < NEWCOMER_SPOT_TRIES; ++tries)
        {
            Waypoint w;
            if (!CityDirector::PickStandSpot(map, start, NEWCOMER_MIN_YD, NEWCOMER_MAX_YD, float(M_PI), w))
                continue;
            float clear = NEWCOMER_MOB_CLEAR_YD;
            for (FieldSpot const* mob : m_spots.Around(s.mapId, w.x, w.y, 0.0f, NEWCOMER_MOB_CLEAR_YD))
                clear = std::min(clear, std::sqrt((mob->x - w.x) * (mob->x - w.x) + (mob->y - w.y) * (mob->y - w.y)));
            if (clear > bestClear)
            {
                bestClear = clear;
                best = w;
                found = true;
            }
            if (clear >= NEWCOMER_MOB_CLEAR_YD)
                break;
        }
        if (!found)
            return false;
        out.x = best.x;
        out.y = best.y;
        out.z = best.z;
        out.hasFacePoint = true;
        out.faceX = best.faceX;
        out.faceY = best.faceY;
        out.o = FacingTo(best.x, best.y, best.faceX, best.faceY);
        return true;
    }

    void TownDirector::TickNewcomers(PopulationMgr& mgr, TownState& town, CityCounts const& counts)
    {
        if (town.newcomers.empty())
            return;

        Settlement const& s = *town.settlement;
        if (!town.drillPlanned)
        {
            if (Map* map = sMapMgr.FindMap(s.mapId, 0))
            {
                town.drillPlanned = true;
                if (!DrillGrounds::Plan(map, s.mapId, s.x, s.y, s.z, uint32(town.newcomers.size()), m_spots,
                                        DrillKeepAway(s), town.drill))
                    sLog.Out(LOG_BASIC, LOG_LVL_DETAIL, "[PopBot] No drill ground near the start spot of settlement %u.", s.id);
            }
        }

        // Someone is about to log in here: everybody at once. Otherwise a few at a time.
        uint32 const maxQueued = town.arriving ? uint32(town.newcomers.size()) + 1 : 3;
        uint32 queued = 0;
        if (!counts.instructor)
        {
            SpawnRequest request;
            if (BuildInstructor(town, request))
            {
                request.prewarm = town.arriving;
                if (!mgr.QueueSpawn(request))
                    return;
                ++queued;
            }
        }
        for (size_t i = 0; i < town.newcomers.size(); ++i)
        {
            NewcomerSlot const& slot = town.newcomers[i];
            if (queued >= maxQueued)
                return;
            uint32 const key = CityCounts::NewcomerKey(slot.classId, slot.gender);
            if (std::find(counts.newcomers.begin(), counts.newcomers.end(), key) != counts.newcomers.end())
                continue;
            SpawnRequest request;
            if (!BuildNewcomer(town, i, request))
                continue;
            request.prewarm = town.arriving;
            if (!mgr.QueueSpawn(request))
                return;
            ++queued;
        }
    }

    void TownDirector::TickTown(PopulationMgr& mgr, TownState& town, float hourFactor, uint32 nowMs)
    {
        PlaceKey const place = PlaceKey::Town(town.settlement->id);
        if (town.playerPresent)
            town.lastPlayerSeenMs = nowMs;

        CityCounts counts = mgr.CountPlace(place, town.anchors.size());
        if (!town.playerPresent)
        {
            if ((counts.total || !counts.newcomers.empty() || counts.instructor) && nowMs - town.lastPlayerSeenMs >= m_emptyGraceMs)
                mgr.DespawnPlace(place);
            return;
        }
        TickNewcomers(mgr, town, counts);
        if (town.anchors.empty())
            return;

        TownTargets const targets = TargetsFor(town, hourFactor);

        // The hour changed: one leaves per tick.
        if (counts.total > targets.total + 2)
        {
            mgr.DespawnOnePlace(place);
            return;
        }

        // Someone is about to log in here: everybody at once. Otherwise a few at a time.
        uint32 const maxQueued = town.arriving ? targets.total : 3;

        // A talking group (all its members at once).
        if (counts.gatherer + CIRCLE_SIZE_MIN <= targets.gatherer && counts.total + CIRCLE_SIZE_MIN <= targets.total)
        {
            uint32 const room = std::min(targets.gatherer - counts.gatherer, targets.total - counts.total);
            uint32 const size = std::min(room, urand(CIRCLE_SIZE_MIN, CIRCLE_SIZE_MAX));
            std::vector<SpawnRequest> group;
            if (BuildCircle(town, size, group))
            {
                for (SpawnRequest& r : group)
                {
                    r.prewarm = town.arriving;
                    if (!mgr.QueueSpawn(r))
                        break;
                    ++counts.total;
                    ++counts.gatherer;
                }
                if (!town.arriving)
                    return;
            }
        }

        for (uint32 queued = 0; queued < maxQueued && counts.total < targets.total; ++queued)
        {
            CityRole role = CityRole::Stand;
            if (counts.sitter < targets.sitter)
                role = CityRole::Sitter;
            else if (counts.mover < targets.mover)
                role = CityRole::Mover;

            SpawnRequest request;
            if (!BuildRequest(town, role, counts, request))
            {
                // No free seat / stand spot: try the other kind once.
                role = role == CityRole::Stand ? CityRole::Sitter : CityRole::Stand;
                if (!BuildRequest(town, role, counts, request))
                    break;
            }
            request.prewarm = town.arriving;
            if (!mgr.QueueSpawn(request))
                break;

            ++counts.total;
            if (role == CityRole::Sitter)
                ++counts.sitter;
            else if (role == CityRole::Mover)
                ++counts.mover;
            else
                ++counts.stand;
            if (request.anchorIndex >= 0 && size_t(request.anchorIndex) < counts.anchorUse.size())
                ++counts.anchorUse[request.anchorIndex];
        }
    }

    void TownDirector::Update(PopulationMgr& mgr, Observers const& observers, uint32 nowMs)
    {
        if (nowMs < m_nextTickMs)
            return;
        m_nextTickMs = nowMs + TICK_MS;

        if (!m_enabled)
        {
            for (TownState const& t : m_states)
                mgr.DespawnPlace(PlaceKey::Town(t.settlement->id));
            return;
        }

        for (TownState& t : m_states)
        {
            t.playerPresent = false;
            t.arriving = false;
            float nearest = 0.0f;
            for (Observer const& o : observers.All())
            {
                Settlement const& s = *t.settlement;
                if (o.travelling || o.mapId != s.mapId)
                    continue;
                float const edge = std::sqrt((o.x - s.x) * (o.x - s.x) + (o.y - s.y) * (o.y - s.y)) - s.coreYd;
                if (edge > ACTIVE_YD)
                    continue;
                if (!t.playerPresent || edge < nearest)
                {
                    nearest = edge;
                    t.observerTeam = o.team;
                }
                t.playerPresent = true;
                t.arriving |= o.arriving;
            }
        }

        float const hourFactor = mgr.GetCityDirector().HourFactor();
        for (TownState& t : m_states)
            TickTown(mgr, t, hourFactor, nowMs);
    }
}
