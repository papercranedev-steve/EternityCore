/*
 * World population bots: a start area's drill ground (user 2026-12-01: the newcomers waiting
 * there should look like recruits; players see who can be taken along).
 *
 * An instructor (CityRole::Instructor) stands a little away from the start spot and talks to
 * the newcomers (CityRole::Newcomer) lined up in front of him in two ranks, all facing him the
 * same way. The ranks are between him and the start spot: a new character sees his face over
 * their backs. Every spot is on flat ground in his sight, away from the start spot and, as
 * far as the tries find, from the creatures the new players hunt.
 * Planned once per start area (TownDirector), the same spots for every newcomer of a slot.
 * World thread.
 */

#ifndef MANGOS_POPULATION_DRILL_GROUND_H
#define MANGOS_POPULATION_DRILL_GROUND_H

#include "Common.h"
#include "Population/PopulationTypes.h"
#include <vector>

class Map;

namespace Population
{
    class FieldSpots;

    struct DrillGround
    {
        bool ready = false;
        Waypoint instructor;            // faces the middle of the ranks
        std::vector<Waypoint> ranks;    // one per newcomer slot (shuffled: the classes mixed)
    };

    namespace DrillGrounds
    {
        // Nobody of the drill ground stands within `yd` (2d) of this: the camp's NPCs (the quest
        // givers new players crowd at), its fires and other objects (user 2026-12-01: two orcs
        // stood in the Valley of Trials' fire, the ranks right by the first quest giver).
        struct KeepAway
        {
            float x = 0.0f, y = 0.0f, yd = 0.0f;
        };

        // Planned around a start spot this far out at most (the camp's things to keep away from).
        constexpr float REACH_YD = 55.0f;
        // How far from: a quest giver (new players crowd there), another creature, a fire, another object.
        constexpr float QUEST_GIVER_YD = 12.0f, CREATURE_YD = 4.0f, FIRE_YD = 5.0f, OBJECT_YD = 3.0f;

        // `count` rank spots and the instructor's near the start spot (x, y, z) of `mapId`.
        // False: no flat ground there (the newcomers then wait anywhere around it).
        bool Plan(Map* map, uint32 mapId, float x, float y, float z, uint32 count, FieldSpots& creatures,
                  std::vector<KeepAway> const& keepAway, DrillGround& out);
    }
}

#endif
