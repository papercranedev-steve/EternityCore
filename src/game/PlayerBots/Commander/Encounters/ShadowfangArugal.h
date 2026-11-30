/*
 * PartyBot Commander boss module: Archmage Arugal, Shadowfang Keep (boss doc 2.x).
 *
 * Script: EventAI (creature_ai_events 4275xx) plus his spell list 42750:
 *  - Shadow Port 7136 / 7586 / 7587 (spell_target_position): he teleports to one of three fixed
 *    points and roots himself 10 s (the spell's aura 26). Nothing in it looks at the players: the
 *    ports are timers and "the root ran out". Both recordings (arugal-20261129-232700, 20261130-
 *    165353) show the same loop, a port about every 10.5 s from the 22nd second on:
 *        LEDGE_A (22 s) -> LEDGE_B -> LEDGE_A -> HOME -> LEDGE_A -> LEDGE_B -> LEDGE_A -> HOME ...
 *    so he stands at A half the time, at B and at HOME a quarter each (about 43 s a round).
 *      HOME   (-85.8, 2150.2, 155.6) his platform, walkable from the room (his spawn is 9 yd
 *             from it);
 *      LEDGE_A (-105.9, 2154.9, 156.4) the balcony at the top of the stairs from the room's
 *             floor, walkable (the bots walked it);
 *      LEDGE_B (-102.9, 2124.3, 155.6) no way up: u:path from A ends on the floor under it.
 *    Below 20% mana (event 427509) he stops porting; nobody drains him (see the limits).
 *  - Melee off beyond 10 yd (Void Bolt 7588 instead, ~255 shadow), Thundershock 7803 at his
 *    victim when it is near, Arugal's Curse 7621 (a curse: 10 s charm and worgen form on a
 *    random member; the charm makes the ally hostile, so no friendly dispel works: the generic
 *    AllyCharm controls him).
 *
 * The play (user 2026-11-30, measured in the instance the same day with the TEST character):
 *  - Ranged and healers stand on the ramp (RANGED_AT): of the places measured, it sees all of his
 *    points within 30 yd (HOME 9, SPAWN 11, A 27, B 29, lines as the spell checks them). The
 *    balcony sees all of them too but is 30-31 yd from B except one cell on its edge (26 yd).
 *  - Tank and melee open the fight on his platform (he stands at his spawn for the first ~22 s),
 *    walk to the balcony (CAMP, 68 yd of path, 10 s) from LEAVE_SEC on, and wait there: he is
 *    at A half the time and they hit him then. Chasing him to HOME (68 yd from the balcony, a
 *    stop is 10.5 s) loses more than it wins, B cannot be reached.
 *
 * Doctrine (ShapeDoctrine): while he is not at A (and not at the opening, nor "stuck" at
 * HOME for STAY_RELEASE_MS: no port any more) he is stamped STAMP_NO_MELEE
 * (TeamPlan::MeleeBlock): nobody chases him; the hands drop a chase already running
 * (TeamBotAI::StopHandsOffVictims), the tank does not walk to him (TankStanceBehavior::
 * Unreached). While it is on, Propose walks the tank and the melee to the camp.
 *
 * Layout: rangedAt = RANGED_AT; tankAt = his spawn in the opening, the camp afterwards (where
 * he stands when nobody waits: the fight is then not moved). Before the pull (BeforePull) the
 * same places: the ranged stance takes a cell near RANGED_AT instead of the nearest cell out of
 * his aggro range that sees him (that was the balcony).
 *
 * Known limits: the tank does not hold his threat while he is not at A (no melee), the ranged
 * take his Void Bolts then; nobody burns his mana (Mana Burn and Drain Mana are level 24 and the
 * bots have the first; 2200 mana to take, the healer's pool is 1300: not worth it, and a
 * stop at B or HOME would stay).
 */

#ifndef MANGOS_COMMANDER_ENCOUNTER_SHADOWFANG_ARUGAL_H
#define MANGOS_COMMANDER_ENCOUNTER_SHADOWFANG_ARUGAL_H

#include "Commander/Encounters/IEncounter.h"
#include "Commander/Coordination/TeamPlan.h"
#include "ObjectGuid.h"

namespace Commander
{
    class ShadowfangArugal : public IEncounter
    {
    public:
        static constexpr uint32 MAP_ID = 33;
        static constexpr uint32 NPC_ARUGAL = 4275;

        // Shadow Port points (spell_target_position 7586, 7587, 7136).
        static constexpr float LEDGE_A_X = -105.88f;
        static constexpr float LEDGE_A_Y = 2154.87f;
        static constexpr float LEDGE_B_X = -102.933f;
        static constexpr float LEDGE_B_Y = 2124.29f;
        // He counts as at a point this near it (2D).
        static constexpr float AT_POINT_YD = 4.0f;

        // His spawn (creature 4275).
        static constexpr float SPAWN_X = -76.75f;
        static constexpr float SPAWN_Y = 2152.41f;
        static constexpr float SPAWN_Z = 155.79f;
        // The ranged's place (header: measured).
        static constexpr float RANGED_AT_X = -82.0f;
        static constexpr float RANGED_AT_Y = 2144.0f;
        static constexpr float RANGED_AT_Z = 150.3f;

        // The camp: 3.5 yd from his point on the balcony (a measured walkable cell).
        static constexpr float CAMP_X = -108.5f;
        static constexpr float CAMP_Y = 2156.0f;
        static constexpr float CAMP_Z = 155.6f;
        // At the camp: this near it (2D) and this near its height.
        static constexpr float CAMP_ARRIVE_YD = 4.0f;
        static constexpr float CAMP_ARRIVE_DZ_YD = 4.0f;
        // Tank and melee leave his platform this long after the fight began (his first port is
        // at 22 s, the walk is 10 s).
        static constexpr float LEAVE_SEC = 11.0f;
        // No port by then: the fight stays where it is (a different boss script, no camp).
        static constexpr float GIVE_UP_SEC = 36.0f;
        // Not moved for this long at HOME: no more ports, the melee go to him.
        static constexpr uint32 STAY_RELEASE_MS = 20000;
        // He counts as moved when this far from where he was.
        static constexpr float MOVED_YD = 3.0f;
        // Farther than this from his spawn (2D): he has ported.
        static constexpr float PORTED_FROM_SPAWN_YD = 12.0f;
        // The walk to the camp: path length over straight line, the hold's slack.
        static constexpr float PATH_FACTOR = 1.3f;
        static constexpr uint32 HOLD_EXTRA_MS = 1000;
        // What the walk is worth to the arbiter (above the idle waits and the stance moves).
        static constexpr float CAMP_POINTS = 30.0f;

        char const* GetId() const override { return "sfk-arugal"; }
        bool Matches(WorldModel const& world, uint32 mapId) const override;
        void AddFacts(WorldModel& world) override;
        void ShapeDoctrine(WorldModel const& world, TeamPlan& plan) override;
        void Propose(TeamBotAI const* bot, WorldModel const& world, TeamPlan const& plan,
                     std::vector<Proposal>& out) const override;
        void BeforePull(WorldModel const& world, std::vector<BossPrep>& out) const override;
        void Layout(WorldModel const& world, BossLayout& out) const override;
        void OnReset() override;

    private:
        static bool Near2d(Position3 const& p, float x, float y, float yd);
        static BossLayout Places(ObjectGuid boss, Position3 const& tankAt);

        // From AddFacts (once per refresh), read by the other hooks.
        uint32 m_startMs = 0;           // the module's first refresh with him in the fight
        bool m_ported = false;          // he has left his spawn
        bool m_noMelee = false;         // he is stamped: not at A, past the opening, still porting
        bool m_atA = false;
        Position3 m_bossPos;
        Position3 m_lastPos;            // where he stood when he last moved
        uint32 m_lastMovedMs = 0;
        bool m_campNoted = false;
    };
}

#endif
