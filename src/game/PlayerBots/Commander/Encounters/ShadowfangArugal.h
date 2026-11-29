/*
 * PartyBot Commander boss module: Archmage Arugal, Shadowfang Keep (boss doc 2.x).
 *
 * Script: EventAI (creature_ai_events 4275xx) plus his spell list 42750:
 *  - Shadow Port 7136 / 7586 / 7587 (spell_target_position): he teleports to one of three fixed
 *    points and roots himself 10 s (the spell's aura 26); when the root ends he ports again
 *    (event 427508), and timed events port him every 40 s. So after the first port he is always
 *    rooted at one of them:
 *      HOME   (-85.8, 2150.2, 155.6) his platform, walkable from the room;
 *      LEDGE_A (-105.9, 2154.9, 156.4) and LEDGE_B (-102.9, 2124.3, 155.6), 11 yd above the
 *      floor (B only with a jump).
 *  - Melee off beyond 10 yd (Void Bolt 7588 instead, ~255 shadow), Thundershock 7803 at his
 *    victim when it is near, Arugal's Curse 7621 (a curse: 10 s charm and worgen form on a
 *    random member; the charm makes the ally hostile, so no friendly dispel works: the generic
 *    AllyCharm controls him).
 *
 * The classic play (warcraft.wiki.gg Archmage_Arugal_(tactics), wowhead): the ranged stand
 * where they see all his points and keep casting; nobody chases him up a ledge, the melee hit
 * him when he is back on his platform.
 *
 * Layout (in the fight): rangedAt = RANGED_AT, on the ramp below his platform. Measured
 * 2026-11-29 in the instance (lines as the spell checks them, caster +2 yd to target +1 yd):
 * the only walkable patch that sees all three points within 30 yd of each (29.2 to the
 * farthest); the floor sees one or two of them, the platform is 31-35 yd from LEDGE_B. The
 * ranged and healer stances pay the walk away from it (BossLayout). tankAt = his spawn point
 * (the first seconds, before he ports; afterwards he is rooted and the fight is not moved).
 *
 * Doctrine (ShapeDoctrine): while he stands at a ledge point he is stamped STAMP_NO_MELEE
 * (TeamPlan::MeleeBlock): the melee and the tank wait (MeleeStanceBehavior: near the tank)
 * instead of walking up for the few seconds before he ports on.
 *
 * Known limits: the tank does not hold his threat while he is on a ledge (no melee), the
 * ranged take his Void Bolts then; nobody burns his mana (no Mana Burn / Drain Mana in the
 * kits' choices for it).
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

        // Shadow Port points (spell_target_position 7586, 7587; 7136 is HOME).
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

        char const* GetId() const override { return "sfk-arugal"; }
        bool Matches(WorldModel const& world, uint32 mapId) const override;
        void ShapeDoctrine(WorldModel const& world, TeamPlan& plan) override;
        void Layout(WorldModel const& world, BossLayout& out) const override;
        void OnReset() override;

    private:
        static bool OnLedge(EnemyFacts const& e);

        bool m_ledgeNoted = false;
    };
}

#endif
