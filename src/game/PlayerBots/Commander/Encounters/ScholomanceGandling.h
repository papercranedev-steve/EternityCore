/*
 * PartyBot Commander boss module: Darkmaster Gandling, Scholomance (combat scenario 10).
 *
 * Match: map 289 and Gandling (1853) or a Risen Guardian (11598) among the enemies. Risen
 * Guardians have no world spawns; they only come from the Shadow Portal room events, so one in
 * combat with us means somebody is (or was) fighting in a room. After Gandling dies the module
 * stays active until the last guardian is dead.
 *
 * Phases: none. Gandling uses Shadow Portal (17950) every 20-35 s on a random non-top-threat
 * player in sight; the target's threat is wiped and it is sent to one of six rooms, whose door
 * closes and 3-4 Risen Guardians appear (scenario 10, 1.3).
 *
 * Teleport detection (Refresh, from positions only):
 *   a member moved more than TELEPORT_JUMP_YARDS since the previous refresh and is now within
 *   LANDING_RADIUS of one of the six landing points (scenario 10, 1.4) -> "member in room R".
 *   On the first refresh of a fight (no previous position) being near a landing point is
 *   enough. The mark stays while the member is inside room R (InRoom: same floor, past the
 *   door, not farther from the landing point than the door plus ROOM_MARGIN) and alive.
 *   Guardians are put in a room by the same test (or by the room of the marked member they hit).
 *
 * The room's guardians (Refresh): the live ones a scan around a marked member finds
 *   (GetCreatureListWithEntryInGrid, ROOM_SCAN_YD, kept when InRoom) and the ones fighting us.
 *   They spawn asleep 17-49 yd from the landing point and only wake within 18 yd, so the scan is
 *   what finds them: the eyes' enemy lists hold fighting creatures only (gandling-20261130-
 *   180504: a rogue stood 55 s at the landing point, a healer 100 s, no guardian awake).
 *
 * Plan:
 *   - A note for the leader when a healer is teleported (once per teleport, Refresh).
 *   - ListEnemies: the room's guardians, so the eyes have their facts (WorldModel::targeted).
 *   - OfferDuties: intercept candidates on guardians are taken off unless the bot is in the
 *     guardian's room (kept in `rejected` for the log): FocusAssigner intercepts "summon on a
 *     non-tank bot" by distance only, so a ranged bot in the hall within 40 yd of a guardian
 *     behind a closed door would be sent after it. Before the allocation, so that bot can
 *     still get another duty.
 *   - AdjustPlan: while Gandling is alive and acting, a party focus on a guardian is moved
 *     back to him. A teleported healer with guardians in its room is a team of one: it
 *     deals damage (HealerDamageDuty FULL, as when nobody else deals damage; melee for a
 *     paladin or shaman) unless the player set its tier.
 *
 * Proposals (a teleported bot, any role, Urgent):
 *   Guardians in its room (or hitting it) and Gandling alive: fight the closest one, a
 *     guardian under a control last.
 *       melee (TeamPlan::InMelee): Chase it (walks there, then swings).
 *       ranged, healer: walk to its attack range (MoveTo, then KeepWalking while the walk is
 *       its own), Attack it from there unless it is the victim already.
 *     The current target is Gandling behind a closed door, which never becomes invalid, so
 *     the original rotation would keep chasing him.
 *     benefit = Value::HitLoss of that guardian on the bot for GUARD_HORIZON_SEC (at least
 *     MIN_GUARD_POINTS), cost = 0 (the current target is out of reach: nothing is given up).
 *   No guardian left, or Gandling gone (every door open) and none hits the bot: walk back to
 *     the party (closest member outside the rooms, the tank first; else the hall's middle),
 *     after SPAWN_GRACE_MS from the teleport (the guardians appear 2 s after it). The bot is
 *     in combat all the time, so the original follow would not bring it.
 *
 * Not done here: the main room tank (ThreatBehavior already skips enemies 40+ yd away or out
 * of sight), Gandling's interrupt immunity (CastValues::CanStop reads the profile's immune mask).
 *
 * Known limits: see the .cpp file comment at the top.
 */

#ifndef MANGOS_COMMANDER_ENCOUNTER_SCHOLOMANCE_GANDLING_H
#define MANGOS_COMMANDER_ENCOUNTER_SCHOLOMANCE_GANDLING_H

#include "Commander/Encounters/IEncounter.h"
#include "Commander/Coordination/TeamPlan.h"
#include "Commander/Perception/WorldModel.h"
#include "ObjectGuid.h"
#include <string>
#include <vector>

namespace Commander
{
    class ScholomanceGandling : public IEncounter
    {
    public:
        static constexpr uint32 MAP_ID = 289;
        static constexpr uint32 NPC_GANDLING = 1853;
        static constexpr uint32 NPC_RISEN_GUARDIAN = 11598;
        static constexpr uint32 ROOM_COUNT = 6;
        static constexpr int32 NO_ROOM = -1;

        // Landing points are 78-95 yd from the hall; a normal refresh step is a few yards.
        static constexpr float TELEPORT_JUMP_YARDS = 40.0f;
        static constexpr float LANDING_RADIUS = 10.0f;
        // Room bound: no farther from the landing point than the door is, plus this.
        static constexpr float ROOM_MARGIN = 10.0f;
        // Upper rooms are at z ~85-89, lower rooms and the hall at z ~71-76.
        static constexpr float UPPER_FLOOR_Z = 81.0f;

        static constexpr float GUARD_HORIZON_SEC = 10.0f;
        static constexpr float MIN_GUARD_POINTS = 1.0f;

        // Guardian scan around a marked member (rooms are at most 70 yd deep, the guardians
        // stand 17-49 yd from the landing point).
        static constexpr float ROOM_SCAN_YD = 80.0f;
        // The guardians appear 2 s after the teleport: no walk back before this.
        static constexpr uint32 SPAWN_GRACE_MS = 5000;
        // A ranged bot or healer stands this far inside its attack range (default range when
        // the kit reports none, and the longest range used).
        static constexpr float RANGE_MARGIN_YD = 3.0f;
        static constexpr float DEFAULT_RANGE_YD = 25.0f;
        static constexpr float MAX_RANGE_YD = 30.0f;
        // A guardian under a control counts as this much farther (the others first).
        static constexpr float CONTROLLED_PENALTY_YD = 100.0f;

        struct Room
        {
            char const* name;
            Position3 landing;      // spell_target_position of the teleport spell
            Position3 door;         // gameobject position of the room's gate
            uint32 doorGuid;        // world DB gameobject guid (scenario 10, 1.4)
            bool upper;
        };

        static Room const ROOMS[ROOM_COUNT];

        char const* GetId() const override { return "gandling"; }
        bool Matches(WorldModel const& world, uint32 mapId) const override;
        void Refresh(TeamBotAI* bot, WorldModel const& world) override;
        void ListEnemies(TeamBotAI* bot, WorldModel const& world, std::vector<Creature*>& out) const override;
        void OfferDuties(WorldModel const& world, TeamPlan const& plan, std::vector<DutyNeed>& needs) const override;
        void AdjustPlan(WorldModel const& world, TeamPlan& plan) override;
        void Propose(TeamBotAI const* bot, WorldModel const& world,
                     TeamPlan const& plan, std::vector<Proposal>& out) const override;
        void OnReset() override;

        // Room `pos` is in, NO_ROOM for the hall / corridors.
        static int32 RoomOf(Position3 const& pos);
        static bool InRoom(Position3 const& pos, uint32 room);
        // Landing point within LANDING_RADIUS of `pos`, NO_ROOM if none.
        static int32 LandingNear(Position3 const& pos);

        // Room a member was teleported to and is still in, NO_ROOM if none.
        int32 TeleportedRoom(ObjectGuid member) const;

    private:
        struct LastPos
        {
            ObjectGuid guid;
            Position3 pos;
        };
        struct Teleported
        {
            ObjectGuid member;
            uint32 room = 0;
            uint32 sinceMs = 0;
        };
        struct Guardian
        {
            ObjectGuid guid;
            int32 room = NO_ROOM;
        };

        int32 GuardianRoom(ObjectGuid guardian) const;
        bool IsGuardian(ObjectGuid guid) const;
        // A guardian of room `room` is alive (the room is not clear).
        bool RoomHasGuardian(int32 room) const;

        ObjectGuid m_gandling;
        bool m_gandlingAlive = false;
        // He was seen in this fight and is dead or gone now: every door is open (the instance
        // script opens them on DONE and FAIL).
        bool m_gandlingGone = false;
        std::vector<LastPos> m_lastPos;         // party positions of the previous refresh
        std::vector<Teleported> m_teleported;
        std::vector<Guardian> m_guardians;      // alive, this refresh
    };
}

#endif
