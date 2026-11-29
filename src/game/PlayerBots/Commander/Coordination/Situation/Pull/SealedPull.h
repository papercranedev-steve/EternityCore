/*
 * PartyBot Commander layer 2 (situation): the player walks into a sealed boss room (BossPrep::
 * seal, Perception/Spatial/SealedRoom.h) and he is not the tank: he wants that boss (user
 * 2026-11-29, Rivendare script doc 3.4). The tank pulls him at once, nothing is asked, active or
 * passive pull stance alike, no ready wait (`.partybot ai pull` on the boss, PullPlanner::Plan
 * with skipReady). Before: nothing waited for him inside (rivendare-20261129-164407: the clear's
 * gather gate wants everyone outside the door, and a passive stance plans nothing).
 *
 * Only when he is in for sure (SealedRoom::Entered) and every living member is inside or at
 * the door (SealedRoom::GATHER_YD): the gate shuts as the boss starts, whoever is farther stays
 * out. Once per boss until he walks out again (TeamPlan::sealedPullFor). A tank player pulls
 * himself (nothing here).
 *
 * Runs on the map thread from PartyCommander::Update, before ClearPlanner::Step.
 */

#ifndef MANGOS_COMMANDER_SEALED_PULL_H
#define MANGOS_COMMANDER_SEALED_PULL_H

#include "Common.h"

class TeamBotAI;

namespace Commander
{
    class PartyCommander;

    namespace SealedPull
    {
        void Step(TeamBotAI* bot, PartyCommander& commander);
    }
}

#endif
