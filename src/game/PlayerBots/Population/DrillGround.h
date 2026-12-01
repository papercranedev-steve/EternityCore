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
        // `count` rank spots and the instructor's near the start spot (x, y, z) of `mapId`.
        // False: no flat ground there (the newcomers then wait anywhere around it).
        bool Plan(Map* map, uint32 mapId, float x, float y, float z, uint32 count, FieldSpots& creatures, DrillGround& out);
    }
}

#endif
