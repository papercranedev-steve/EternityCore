/*
 * PartyBot Commander boss module: Magmus, the Iron Hall, Blackrock Depths (boss doc 2.2).
 *
 * Script (boss_magmus.cpp): Fiery Burst (13900) every 6 s around his victim (AT_DEST_LOC,
 * 10 yd); below 51% War Stomp (24375, an area stun) every 8 s. Both are in his ability sheet
 * (BossSheets.cpp). His aggro shuts the hall's entrance doors, Golem Room North and South
 * (170573, 170574, middle of the doorway (1380.2, -555.9)); his death or an evade opens them
 * (instance_blackrock_depths.cpp TYPE_IRON_HALL).
 *
 * The hall's six Ironhand Guardian statues (8982: x 1353.4 and 1407.3, y -587.3, -632.6 and
 * -677.5) breathe Gout of Flame (15529 -> 15538: everyone within 30 yd, ~200 fire a second for
 * 10 s, recast back to back for ~20 s in magmus-20261130-150113). Out of combat EventAI casts it
 * (25% every 11-18 s); a hit puts a statue in combat and its spell list keeps casting. The
 * statues are neutral and unselectable: the generic bystander areas (WorldModel::bystanderAreas)
 * see them while they breathe, but the hall is 54 yd wide, so its middle is within 27 yd of
 * both rows and dodging one statue walks into the next (-150113: three statues breathed, the
 * healer and the rogue stood in it 15-20 s).
 *
 * The classic play: take him to the entrance doors. Just inside them everything is more than
 * 30 yd from every statue: a pocket from the doors to about y -566 in the middle, x 1369-1392
 * along the doors. Layout (before the pull and in the fight): tankAt = TANK_AT (the boss stands
 * a few yards south of it, still in the pocket), rangedAt = RANGED_AT at the pocket's west end,
 * 12 yd from the tank (out of Fiery Burst's 10 yd around him). Both checked on the navmesh
 * 2026-11-30, not against the door models.
 *
 * Known limits: no seal (BossPrep::seal): the doors are 100 yd from him, walking in does not
 * start him, and the generic sealed pull assumes it does; a member left outside the doors when
 * he is pulled stays out. The melee behind him (south) can reach the north statues' edge.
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

        // Header: the pocket inside the entrance doors.
        static constexpr float TANK_AT_X = 1382.0f;
        static constexpr float TANK_AT_Y = -558.5f;
        static constexpr float RANGED_AT_X = 1370.0f;
        static constexpr float RANGED_AT_Y = -558.5f;
        static constexpr float FLOOR_Z = -92.05f;

        // What fighting in the hall costs (BossLayout::points): a statue's burst on every member,
        // Gout of Flame 15538 (160-240 a tick, 1 a second, 10 s).
        static constexpr float GOUT_TICK = 200.0f;
        static constexpr float GOUT_TICKS = 10.0f;

        char const* GetId() const override { return "brd-magmus"; }
        bool Matches(WorldModel const& world, uint32 mapId) const override;
        void BeforePull(WorldModel const& world, std::vector<BossPrep>& out) const override;
        void Layout(WorldModel const& world, BossLayout& out) const override;
        void OnReset() override {}

    private:
        static BossLayout Places(WorldModel const& world, ObjectGuid boss);
    };
}

#endif
