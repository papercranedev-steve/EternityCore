/*
 * PartyBot Commander layer 2 (situation), the pull stance in the open world: is a pack one the
 * player wants pulled? (design .kiro/docs/2026-11-24-pull-stance.md §3). Pure on the facts.
 *
 *   Pull     he has it selected (not an elite), a quest of a member still needs it
 *            (questNeeded; not an elite), or its camp is one he wants (Camps.h; one wanted for a
 *            quest only while the quest still needs it). One that is about to come on its own
 *            (comesAnyway) is not pulled for that: when it really comes, the party fights it
 *            (user 2026-12-01, fight-20261201-225050: he said "leave that camp", walked past a
 *            Kobold Tunneler 20 yd away and the tank charged it).
 *   Ask      elites a quest needs or he selected (also while he travels); while he wanders
 *            (LeaderActivityFacts::wanders): packs that give experience and start fights.
 *   Exclude  bosses, other players' (tapped, claimed), more than MAX_LEVEL_ABOVE over him, a camp
 *            he answered "leave", gray or neutral ones (unless a quest's), anything else while he
 *            travels; while a bot fetches a quest object, all but what he selected (asked
 *            about again after it).
 */

#ifndef MANGOS_COMMANDER_PACK_JUDGE_H
#define MANGOS_COMMANDER_PACK_JUDGE_H

#include "Common.h"
#include "Commander/Coordination/TeamPlan.h"
#include <vector>

namespace Commander
{
    namespace PackJudge
    {
        uint32 const MAX_LEVEL_ABOVE = 3;

        enum class Verdict : uint8 { Pull, Ask, Exclude };

        struct Input
        {
            std::vector<CampMemory> const& camps;
            uint32 leaderLevel;
            uint32 grayLevel;       // his gray level (no experience at or below)
            ObjectGuid selection;   // what he has selected
            bool wanders;
            // A bot fetches a quest object (WorldModel::fetchingQuestObject): only what he
            // selected is pulled, the rest waits until it is done (user 2026-12-01:
            // the quest objects first).
            bool fetching;
        };

        // `camp`: the index in Input::camps of the camp that decided, -1 = none did.
        Verdict Judge(PackFacts const& pack, Input const& in, int32& camp);
    }
}

#endif
