/*
 * PartyBot Commander boss module: Magmus, the Iron Hall, Blackrock Depths (boss doc 2.2).
 *
 * Script (boss_magmus.cpp): Fiery Burst (13900) every 6 s around his victim (AT_DEST_LOC,
 * 10 yd); below 51% War Stomp (24375, an area stun) every 8 s. Both are in his ability sheet
 * (BossSheets.cpp). His aggro shuts the hall's entrance doors, Golem Room North and South
 * (170573, 170574, (1380.2, -555.9)); his death or an evade opens them, his death also the
 * Throne Room Doors (170575, (1380.1, -710.5)) behind him (instance_blackrock_depths.cpp
 * TYPE_IRON_HALL).
 *
 * The hall's six Ironhand Guardian statues (8982: x 1353.4 and 1407.3, y -587.3, -632.6 and
 * -677.5) breathe Gout of Flame (15529 -> 15538: everyone within 30 yd of the statue, measured
 * in magmus-20261130-152517: hit up to 29.3 yd, missed from 30.2; ~200 fire a second for 10 s,
 * recast back to back for ~20 s in -150113). Out of combat EventAI casts it (25% every
 * 11-18 s); a hit puts a statue in combat and its spell list keeps casting. The statues are
 * neutral and unselectable: the generic bystander areas (WorldModel::bystanderAreas) see them
 * only while they breathe. The hall is 54 yd wide, its middle within 27 yd of both rows:
 * dodging one statue walks into the next (-150113).
 *
 * The play (the user's, 2026-11-30): fight him at the throne room doors, south of the last
 * pair of statues. Along those doors everything is more than 31 yd from every statue: a pocket
 * reaching from the doors (y -708) to about y -694 in the middle, x 1358-1403 at the doors.
 * (The pocket inside the entrance doors is shallower, the north statues are 31 yd from them:
 * magmus-20261130-152517 had the rogue behind him and the mage and priest at its west end
 * 27-29 yd from a statue.)
 *  - Layout (before the pull and in the fight): tankAt = TANK_AT, back to the doors (the boss
 *    stands about 6 yd north of him, his back ~10 yd north, 33 yd from the statues);
 *    rangedAt = RANGED_AT at the doors' west end, 13.6 yd from the tank (out of Fiery Burst).
 *    Checked on the navmesh 2026-11-30.
 *  - Facts (AddFacts): every statue's circle is a zone for every role for the whole fight
 *    (ScriptedHazard, roles all, the tick's interval): the stances never pick a place in reach
 *    of a statue that is not breathing yet (-152517: the healer chose a spot 4.6 yd off
 *    rangedAt, 28.8 yd from a statue, and found leaving it not worth the walk once it breathed).
 *
 * Known limits: no seal (BossPrep::seal): the entrance doors are 100 yd from him, walking in
 * does not start him, and the generic sealed pull assumes it does; a member left outside them
 * when he is pulled stays out. While the tank walks him through the hall the melee wait (he is
 * in the zones).
 */

#ifndef MANGOS_COMMANDER_ENCOUNTER_BLACKROCK_DEPTHS_MAGMUS_H
#define MANGOS_COMMANDER_ENCOUNTER_BLACKROCK_DEPTHS_MAGMUS_H

#include "Commander/Encounters/IEncounter.h"
#include "Commander/Coordination/TeamPlan.h"
#include "ObjectGuid.h"

namespace Commander
{
    class BlackrockDepthsMagmus : public IEncounter
    {
    public:
        static constexpr uint32 MAP_ID = 230;
        static constexpr uint32 NPC_MAGMUS = 9938;

        // Header: the pocket at the throne room doors.
        static constexpr float TANK_AT_X = 1380.0f;
        static constexpr float TANK_AT_Y = -708.5f;
        static constexpr float TANK_AT_Z = -92.07f;
        static constexpr float RANGED_AT_X = 1366.5f;
        static constexpr float RANGED_AT_Y = -706.5f;
        static constexpr float RANGED_AT_Z = -92.09f;

        // The statues (creature 8982 spawns) and their flame (header).
        static constexpr uint32 SPELL_GOUT_TICK = 15538;
        static constexpr uint32 STATUE_LEVEL = 56;
        static constexpr uint32 STATUE_COUNT = 6;
        static constexpr float STATUE_X[STATUE_COUNT] = { 1353.4f, 1407.3f, 1353.9f, 1406.9f, 1353.2f, 1407.7f };
        static constexpr float STATUE_Y[STATUE_COUNT] = { -587.3f, -587.3f, -632.8f, -632.4f, -677.4f, -677.7f };
        static constexpr float STATUE_Z = -92.0f;
        // One tick a second while it breathes.
        static constexpr float GOUT_INTERVAL_SEC = 1.0f;

        // What fighting in the hall costs (BossLayout::points): a statue's burst on every member,
        // Gout of Flame 15538 (160-240 a tick, 1 a second, 10 s).
        static constexpr float GOUT_TICK = 200.0f;
        static constexpr float GOUT_TICKS = 10.0f;

        char const* GetId() const override { return "brd-magmus"; }
        bool Matches(WorldModel const& world, uint32 mapId) const override;
        void AddFacts(WorldModel& world) override;
        void BeforePull(WorldModel const& world, std::vector<BossPrep>& out) const override;
        void Layout(WorldModel const& world, BossLayout& out) const override;
        void OnReset() override {}

    private:
        static BossLayout Places(WorldModel const& world, ObjectGuid boss);
    };
}

#endif
