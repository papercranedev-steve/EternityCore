/*
 * Gandling boss module (header comment: match, teleport detection, plan, proposals).
 *
 * Known limits:
 *   - A teleport is only seen on the next refresh (0.2 - 1.2 s), and only from positions.
 *     A member who walks out of a room before the next refresh after landing is not marked.
 *   - The door state is not read: a bot walks back as soon as its room has no live guardian
 *     (the event then opens the door) or Gandling is gone (every door is open). Bot pathing
 *     ignores doors anyway (TargetedMovementGenerator only cuts paths for pets).
 *   - The walk to a guardian is a straight MoveTo to a point inside the attack range (the
 *     path finder does the rest); stance modules may still move a ranged bot or healer that
 *     stands in range (they have a lower tier, so only while this module proposes nothing).
 *   - A second member teleported into a room whose event runs (scenario 10, 1.3) finds the
 *     door open or shut and the first batch of guardians awake: the same fight.
 *   - The main group gets no help (no tank cooldowns, no hybrid healing, scenario 10, T+45s);
 *     the leader only gets a note.
 *   - A teleported player (the leader) is marked but nothing changes for the bots: following
 *     the leader in combat is official PartyBot code (scenario 10, 3.5).
 *   - Room bounds are a half-plane at the door plus a distance limit, on two floors split at
 *     UPPER_FLOOR_Z; stairs and corridors near the doors are guesses, not verified in game.
 *   - Rates (CombatRates) still mix the hall and the rooms into one fight.
 */

#include "Commander/Encounters/ScholomanceGandling.h"
#include "Commander/BotDirectives.h"
#include "Commander/Encounters/EncounterHelpers.h"
#include "Commander/Coordination/TeamPlan.h"
#include "Commander/Perception/Spatial/PackResolver.h"
#include "Commander/Perception/Values/ValueModel.h"
#include "TeamBotAI.h"
#include "Creature.h"
#include "Map.h"
#include "Player.h"
#include "Timer.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <list>

namespace Commander
{
    // Scenario 10, 1.4: landing points (spell_target_position of 17863 / 17939 / 17943 /
    // 17944 / 17946 / 17948) and gates (world DB `gameobject`, entries 177371-177377).
    ScholomanceGandling::Room const ScholomanceGandling::ROOMS[ScholomanceGandling::ROOM_COUNT] =
    {
        { "Polkelt",   { 274.9f,    1.3f, 85.3f }, { 209.065f,   0.011f, 88.911f }, 43196, true  },
        { "Krastinov", { 182.2f,  -95.4f, 85.3f }, { 181.244f, -29.112f, 88.910f }, 43203, true  },
        { "Malicia",   {  86.7f,   -2.0f, 85.3f }, { 151.773f,  -0.602f, 88.904f }, 43184, true  },
        { "Illucia",   { 266.0f,    0.9f, 75.3f }, { 204.326f,   0.011f, 76.168f }, 35798, false },
        { "Alexei",    { 178.7f,  -91.0f, 70.9f }, { 181.054f, -21.347f, 76.132f }, 43188, false },
        { "Ravenian",  { 103.3f,   -1.7f, 75.2f }, { 159.746f,  -0.767f, 76.168f }, 43187, false },
    };

    namespace
    {
        char const* const SOURCE = "gandling";

        // Gandling's spawn point, the middle of the hall: where a teleported bot walks back to
        // when the whole party is in rooms.
        Position3 HallCenter()
        {
            Position3 p;
            p.x = 180.771f;
            p.y = -5.429f;
            p.z = 75.570f;
            return p;
        }

        // Closer than this to where it walks back to: nothing to do.
        constexpr float RETURN_ARRIVED_YD = 6.0f;

        float Distance2d(Position3 const& a, Position3 const& b)
        {
            float const dx = a.x - b.x;
            float const dy = a.y - b.y;
            return std::sqrt(dx * dx + dy * dy);
        }

        // Fighting creature (enemies) or a listed one (targeted: ListEnemies).
        EnemyFacts const* FactsOf(WorldModel const& world, ObjectGuid guid)
        {
            if (EnemyFacts const* e = world.FindEnemy(guid))
                return e;
            return world.FindTargeted(guid);
        }

        // A healer that swings a weapon when it has to (HealerDamage.cpp MeleeClass).
        bool SwingsAsHealer(PartyMemberFacts const& m)
        {
            return m.classId == CLASS_PALADIN || m.classId == CLASS_SHAMAN;
        }

        // The walk this module started is under way: keep it (no new spline every tick).
        bool OwnWalk(TeamBotAI const* bot)
        {
            char const* owner = bot->Directives().GetMovementOwner(WorldTimer::getMSTime());
            return owner && !strcmp(owner, SOURCE) && bot->me->IsMoving();
        }

        void ProposeWalk(TeamBotAI const* bot, PartyMemberFacts const& self, Position3 const& to,
                         char const* reason, float benefit, std::vector<Proposal>& out)
        {
            Proposal p = EncounterHelpers::MakeReplace(SOURCE, ProposalTier::Urgent,
                OwnWalk(bot) ? BotActionType::KeepWalking : BotActionType::MoveTo);
            p.reason = reason;
            if (p.action.type == BotActionType::MoveTo)
            {
                float const speed = std::max(1.0f, bot->me->GetSpeed(MOVE_RUN));
                float const walkSec = PackResolver::Distance(self.pos, to) / speed;
                p.action.x = to.x;
                p.action.y = to.y;
                p.action.z = to.z;
                p.action.holdMs = uint32(walkSec * 1000.0f * 1.3f) + 500;
            }
            p.SetValue(benefit, 0.0f);
            out.push_back(p);
        }
    }

    bool ScholomanceGandling::InRoom(Position3 const& pos, uint32 room)
    {
        if (room >= ROOM_COUNT)
            return false;
        Room const& r = ROOMS[room];
        if ((pos.z > UPPER_FLOOR_Z) != r.upper)
            return false;
        // Past the door, seen from the hall: positive along door -> landing.
        float const dirX = r.landing.x - r.door.x;
        float const dirY = r.landing.y - r.door.y;
        if ((pos.x - r.door.x) * dirX + (pos.y - r.door.y) * dirY <= 0.0f)
            return false;
        return Distance2d(pos, r.landing) <= Distance2d(r.door, r.landing) + ROOM_MARGIN;
    }

    int32 ScholomanceGandling::RoomOf(Position3 const& pos)
    {
        for (uint32 i = 0; i < ROOM_COUNT; ++i)
            if (InRoom(pos, i))
                return int32(i);
        return NO_ROOM;
    }

    int32 ScholomanceGandling::LandingNear(Position3 const& pos)
    {
        for (uint32 i = 0; i < ROOM_COUNT; ++i)
            if (PackResolver::Distance(pos, ROOMS[i].landing) <= LANDING_RADIUS)
                return int32(i);
        return NO_ROOM;
    }

    bool ScholomanceGandling::Matches(WorldModel const& world, uint32 mapId) const
    {
        if (mapId != MAP_ID)
            return false;
        for (EnemyFacts const& e : world.enemies)
            if (e.entry == NPC_GANDLING || e.entry == NPC_RISEN_GUARDIAN)
                return true;
        return false;
    }

    void ScholomanceGandling::OnReset()
    {
        *this = ScholomanceGandling();
    }

    int32 ScholomanceGandling::TeleportedRoom(ObjectGuid member) const
    {
        for (Teleported const& t : m_teleported)
            if (t.member == member)
                return int32(t.room);
        return NO_ROOM;
    }

    int32 ScholomanceGandling::GuardianRoom(ObjectGuid guardian) const
    {
        for (Guardian const& g : m_guardians)
            if (g.guid == guardian)
                return g.room;
        return NO_ROOM;
    }

    bool ScholomanceGandling::IsGuardian(ObjectGuid guid) const
    {
        return std::any_of(m_guardians.begin(), m_guardians.end(),
            [guid](Guardian const& g) { return g.guid == guid; });
    }

    void ScholomanceGandling::Refresh(TeamBotAI* bot, WorldModel const& world)
    {
        uint32 const now = world.refreshedAtMs;

        Map* map = bot && bot->me->IsInWorld() ? bot->me->GetMap() : nullptr;

        EnemyFacts const* gandling = EncounterHelpers::FindEnemyByEntry(world, NPC_GANDLING);
        m_gandlingAlive = gandling != nullptr;
        if (gandling)
            m_gandling = gandling->guid;
        // Seen before and dead (or gone) now: the instance script opened every door.
        m_gandlingGone = false;
        if (!m_gandling.IsEmpty() && map)
        {
            Creature const* boss = map->GetCreature(m_gandling);
            m_gandlingGone = !boss || !boss->IsAlive();
        }

        // Teleports: big jump onto a landing point.
        std::vector<LastPos> positions;
        for (PartyMemberFacts const& m : world.party)
        {
            if (m.isPet)
                continue;
            positions.push_back({ m.guid, m.pos });
            if (!m.alive)
                continue;

            LastPos const* previous = nullptr;
            for (LastPos const& p : m_lastPos)
                if (p.guid == m.guid)
                    previous = &p;
            bool const jumped = !previous || PackResolver::Distance(previous->pos, m.pos) > TELEPORT_JUMP_YARDS;
            int32 const room = jumped ? LandingNear(m.pos) : NO_ROOM;
            if (room == NO_ROOM)
                continue;

            // New teleport (also into another room, or into the same room a second time).
            m_teleported.erase(std::remove_if(m_teleported.begin(), m_teleported.end(),
                [&m](Teleported const& t) { return t.member == m.guid; }), m_teleported.end());
            Teleported t;
            t.member = m.guid;
            t.room = uint32(room);
            t.sinceMs = now;
            m_teleported.push_back(t);

            if (m.isBot && m.role == ROLE_HEALER)
            {
                Player* healer = bot ? bot->me->GetMap()->GetPlayer(m.guid) : nullptr;
                char buf[200];
                snprintf(buf, sizeof(buf), "Gandling sent healer %s to the %s room: no heals in the hall until the room is cleared.",
                    healer ? healer->GetName() : "?", ROOMS[room].name);
                Note(buf);
                Say(EncounterHelpers::Line("voice.boss.gandling.healer", VoiceTier::Urgent, m.guid));
            }
        }
        m_lastPos.swap(positions);

        // Marks last while the member is alive and still inside the room.
        m_teleported.erase(std::remove_if(m_teleported.begin(), m_teleported.end(),
            [&world](Teleported const& t)
            {
                PartyMemberFacts const* m = world.FindMember(t.member);
                return !m || !m->alive || !InRoom(m->pos, t.room);
            }), m_teleported.end());

        // Guardians fighting us: by position, else by the room of the marked member they are hitting.
        m_guardians.clear();
        for (EnemyFacts const& e : world.enemies)
        {
            if (e.entry != NPC_RISEN_GUARDIAN)
                continue;
            Guardian g;
            g.guid = e.guid;
            g.room = RoomOf(e.pos);
            if (g.room == NO_ROOM && !e.victim.IsEmpty())
                g.room = TeleportedRoom(e.victim);
            m_guardians.push_back(g);
        }

        // The ones still asleep in a room with a marked member (header): the enemy lists hold
        // fighting creatures only.
        if (!map)
            return;
        std::vector<uint32> scanned;
        for (Teleported const& t : m_teleported)
        {
            if (std::find(scanned.begin(), scanned.end(), t.room) != scanned.end())
                continue;
            scanned.push_back(t.room);
            Player* inside = map->GetPlayer(t.member);
            if (!inside || !inside->IsInWorld())
                continue;
            std::list<Creature*> found;
            inside->GetCreatureListWithEntryInGrid(found, NPC_RISEN_GUARDIAN, ROOM_SCAN_YD);
            for (Creature* c : found)
            {
                if (!c->IsAlive() || IsGuardian(c->GetObjectGuid()))
                    continue;
                Position3 at;
                at.x = c->GetPositionX();
                at.y = c->GetPositionY();
                at.z = c->GetPositionZ();
                if (!InRoom(at, t.room))
                    continue;
                Guardian g;
                g.guid = c->GetObjectGuid();
                g.room = int32(t.room);
                m_guardians.push_back(g);
            }
        }
    }

    bool ScholomanceGandling::RoomHasGuardian(int32 room) const
    {
        return room != NO_ROOM && std::any_of(m_guardians.begin(), m_guardians.end(),
            [room](Guardian const& g) { return g.room == room; });
    }

    void ScholomanceGandling::ListEnemies(TeamBotAI* bot, WorldModel const& /*world*/, std::vector<Creature*>& out) const
    {
        if (!bot || !bot->me->IsInWorld())
            return;
        Map* map = bot->me->GetMap();
        for (Guardian const& g : m_guardians)
            if (g.room != NO_ROOM)
                if (Creature* c = map->GetCreature(g.guid))
                    out.push_back(c);
    }

    void ScholomanceGandling::OfferDuties(WorldModel const& /*world*/, TeamPlan const& /*plan*/,
                                          std::vector<DutyNeed>& needs) const
    {
        // Guardian intercepts only for someone in the same room: taken off before the
        // allocation, so a bot left out can still get another duty.
        for (DutyNeed& n : needs)
        {
            if (n.kind != DutyKind::Intercept || !IsGuardian(n.target))
                continue;
            int32 const room = GuardianRoom(n.target);
            auto const elsewhere = [this, room](DutyCandidate const& c)
            {
                return room == NO_ROOM || TeleportedRoom(c.bot) != room;
            };
            for (DutyCandidate const& c : n.candidates)
            {
                if (!elsewhere(c))
                    continue;
                n.rejected.push_back(c);
                n.rejected.back().why = "gandling: not in the guardian's room";
            }
            n.candidates.erase(std::remove_if(n.candidates.begin(), n.candidates.end(), elsewhere),
                               n.candidates.end());
        }
    }

    void ScholomanceGandling::AdjustPlan(WorldModel const& world, TeamPlan& plan)
    {
        // The party focus stays on Gandling while he can be fought; guardians are the
        // teleported bot's job (Propose).
        if (m_gandlingAlive && !plan.focus.enemy.IsEmpty() && IsGuardian(plan.focus.enemy))
        {
            EnemyFacts const* gandling = world.FindEnemy(m_gandling);
            if (gandling && gandling->acting)
                EncounterHelpers::SetFocus(world, plan, *gandling, "gandling: guardians are the teleported member's");
            else
                EncounterHelpers::ClearFocus(world, plan);
        }

        // A healer alone in a room with its guardians is a team of one that nobody else helps:
        // it deals damage like a healer that is the only one who can (HealerDamage.cpp, the
        // coverage's Damage), unless the player set its tier.
        for (HealerDamageDuty& duty : plan.healerDamage.healers)
        {
            if (m_gandlingGone || !RoomHasGuardian(TeleportedRoom(duty.bot)))
                continue;
            PartyMemberFacts const* m = world.FindMember(duty.bot);
            if (!m || m->healerDamageSet >= 0)
                continue;
            duty.tier = HEALER_DAMAGE_FULL;
            duty.noReserve = !m->canShootWand && !SwingsAsHealer(*m);
            duty.melee = SwingsAsHealer(*m);
            duty.reason = "gandling: alone in a room with its guardians";
        }
    }

    void ScholomanceGandling::Propose(TeamBotAI const* bot, WorldModel const& world,
                                      TeamPlan const& plan, std::vector<Proposal>& out) const
    {
        Player* me = bot->me;
        ObjectGuid const self = me->GetObjectGuid();
        int32 const room = TeleportedRoom(self);
        if (room == NO_ROOM)
            return;
        PartyMemberFacts const* myFacts = world.FindMember(self);
        if (!myFacts || !myFacts->CanAct())
            return;

        // The closest guardian of my room or hitting me, one under a control last. Once Gandling
        // is gone every door is open: only the ones that hit the bot are its fight.
        EnemyFacts const* best = nullptr;
        float bestKey = 0.0f;
        for (Guardian const& g : m_guardians)
        {
            EnemyFacts const* e = FactsOf(world, g.guid);
            if (!e || !e->acting || !e->health)
                continue;
            if (e->victim != self && (m_gandlingGone || g.room != room))
                continue;
            float const key = PackResolver::Distance(myFacts->pos, e->pos) +
                              (e->crowdControlled ? CONTROLLED_PENALTY_YD : 0.0f);
            if (!best || key < bestKey)
            {
                best = e;
                bestKey = key;
            }
        }

        if (!best)
        {
            // Nothing to fight here: back to the party. The guardians appear 2 s after the
            // teleport, so not at once. The bot is in combat all the time: the original follow
            // would not bring it.
            if (!m_gandlingGone)
                for (Teleported const& t : m_teleported)
                    if (t.member == self && WorldTimer::getMSTimeDiff(t.sinceMs, world.refreshedAtMs) < SPAWN_GRACE_MS)
                        return;
            PartyMemberFacts const* anchor = nullptr;
            float anchorKey = 0.0f;
            for (PartyMemberFacts const& m : world.party)
            {
                if (m.isPet || !m.alive || m.guid == self || TeleportedRoom(m.guid) != NO_ROOM)
                    continue;
                float const key = PackResolver::Distance(myFacts->pos, m.pos) - (m.role == ROLE_TANK ? 1000.0f : 0.0f);
                if (!anchor || key < anchorKey)
                {
                    anchor = &m;
                    anchorKey = key;
                }
            }
            Position3 const to = anchor ? anchor->pos : HallCenter();
            if (PackResolver::Distance(myFacts->pos, to) <= RETURN_ARRIVED_YD)
                return;
            ProposeWalk(bot, *myFacts, to,
                        m_gandlingGone ? "Gandling is gone, the doors are open: back to the party"
                                       : "the room is clear: back to the party",
                        MIN_GUARD_POINTS, out);
            return;
        }

        float const benefit = std::max(float(MIN_GUARD_POINTS), Value::HitLoss(world, *best, *myFacts, GUARD_HORIZON_SEC));
        Unit const* current = me->GetVictim();
        bool const onIt = current && current->GetObjectGuid() == best->guid;

        // Melee: the stance module's own chase, from here (it walks the whole way and swings).
        if (plan.InMelee(self, bot->GetRole()))
        {
            Proposal p = EncounterHelpers::MakeReplace(SOURCE, ProposalTier::Urgent, BotActionType::Chase, best->guid);
            p.action.x = M_PI_F;            // (behind it)
            p.reason = "teleported by Gandling, fight the room's guardians";
            p.SetValue(benefit, 0.0f);
            out.push_back(p);
            return;
        }

        // Ranged and healers: walk into the attack range of the guardian (asleep, it is not
        // coming), then hit it; the rotation goes on from there.
        float const range = std::min(MAX_RANGE_YD, myFacts->attackRangeYd > 0.0f ? myFacts->attackRangeYd : DEFAULT_RANGE_YD);
        float const standYd = std::max(5.0f, range - RANGE_MARGIN_YD);
        float const gapYd = PackResolver::Distance(myFacts->pos, best->pos) - best->boundingRadius;
        if (gapYd > standYd)
        {
            // The point on the line to the guardian, standYd from it.
            float const dx = myFacts->pos.x - best->pos.x;
            float const dy = myFacts->pos.y - best->pos.y;
            float const length = std::max(0.1f, std::sqrt(dx * dx + dy * dy));
            Position3 to = best->pos;
            to.x += dx / length * (standYd * 0.9f);
            to.y += dy / length * (standYd * 0.9f);
            ProposeWalk(bot, *myFacts, to, "teleported by Gandling: into range of the room's guardians", benefit, out);
            return;
        }
        if (onIt)
            return;     // the rotation goes on
        Proposal p = EncounterHelpers::MakeReplace(SOURCE, ProposalTier::Urgent, BotActionType::Attack, best->guid);
        p.reason = "teleported by Gandling, fight the room's guardians";
        p.SetValue(benefit, 0.0f);
        out.push_back(p);
    }
}
