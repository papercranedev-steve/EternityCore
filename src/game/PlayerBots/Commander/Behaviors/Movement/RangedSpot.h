/*
 * PartyBot Commander layer 3: where a ranged bot can stand to attack a unit, from the position
 * field (moved out of RangedStanceBehavior 2026-11-15, so the kite module takes its spot the
 * same way; user: patrols, idle packs and the rest of the field facts for every ranged spot).
 *
 * Find (one search, the order of RangedStanceBehavior.h "Where"):
 *  - cells: FieldSpots::Collect in the band Query::minYd..maxYd (2D from `at`), outside areas
 *    dangerous to ranged (HazardZones), except the victim's own control range when it reaches
 *    past the band (Query::atGuid, HazardKind::Range: a random-target control as far as its
 *    spell range, Arugal's Curse 30 yd; no cell in reach is out of it, so it is borne; a shorter
 *    one is still kept out of; arugal-20261129-203214 / -232700: no cell left, the mage stood
 *    out of sight the whole fight). Interrupts aimed at a random caster (Tortheldrin's
 *    Counterspell) are no zone: Query::lockout prices them per cell (StandLoss::LockoutLoss);
 *    the field drops cells off the ground or cut off from the
 *    party, under an idle creature, on a patrol's way before `staySec`, and cells the bot cannot
 *    walk to. In the fight a circle covering `at` counts only closer than it (FieldSpots.h).
 *    Query::keep: the caller's own rule per cell (the kite module: far enough from the chaser
 *    when the bot gets there).
 *  - loss per cell: SpotCost::Walk + Exposure::LossAt (Query::turnable) + SightMargin::LossAt
 *    (Query::points) + the walk to the healer under a lasting aura (Query::guard,
 *    StandLoss::GUARD_YD) + the walk to the boss module's place (Query::anchor) + the reach of
 *    enemies' interrupts (Query::lockout, StandLoss::LockoutLoss) + the caster of its own
 *    planned interrupt out of reach (Query::interrupt, StandLoss::InterruptReachLoss); cells estimated in sight of `at` first (PositionField::SeesEstimate),
 *    each part by loss, equally good cells shared out (FieldSpots::PreferFree).
 *  - one pass in that order: this bot's own idle scan, paths that failed a moment ago skipped
 *    (SightCache::PathFailed), cells the bot stood on and did not see `at` from
 *    (SightCache::StandFailed), the real line of sight from the sight cache (at most `budget`
 *    new checks), then the spell's line now from the ground of the cell
 *    (SightCache::LiveFromCell) and SafeRoute::PathIsSafe on at
 *    most MAX_GEOMETRY_CHECKS cells; the first that passes is the answer.
 *  - Query::hereValid: the current spot is still good, a cell must save more than
 *    Query::margin on Query::lossHere (the search ends at the first cell that does not, cells
 *    estimated out of sight aside).
 *  - Query::mayTighten: nothing on the preferred line, the hard line next
 *    (SafeRoute::TIGHT_MARGIN, FieldCell::idleTight).
 * Result::why says why no cell was taken (SpotRejects.h); its first idle blocker feeds the join
 * gamble (JoinGamble.h).
 *
 * Map thread of the bot (pathfinding, line of sight). world.field must be set, with its sight
 * cache.
 */

#ifndef MANGOS_COMMANDER_RANGED_SPOT_H
#define MANGOS_COMMANDER_RANGED_SPOT_H

#include "Commander/Behaviors/Movement/SpotRejects.h"
#include "Commander/Perception/Spatial/SafeRoute.h"
#include "Commander/Perception/WorldModel.h"
#include "Commander/Perception/Values/StandLoss.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

class Player;

namespace Commander
{
    namespace RangedSpot
    {
        static constexpr float PATH_FACTOR = StandLoss::RANGED_PATH_FACTOR;
        static constexpr uint32 MAX_GEOMETRY_CHECKS = 6;    // pathfinding, cells that passed the sight check
        static constexpr float MAX_PATH_DETOUR = 1.8f;

        struct Spot
        {
            Position3 pos;
            float walkSec = 0.0f;
            float exposure = 0.0f;  // points: Exposure::LossAt there
            float sight = 0.0f;     // points: SightMargin::LossAt there
            float guard = 0.0f;     // points: the walk to the healer (Query::guard, StandLoss::GUARD_YD)
            float anchor = 0.0f;    // points: the walk to the anchor (Query::anchor)
            float lockout = 0.0f;   // points: StandLoss::LockoutLoss there (Query::lockout)
            float interrupt = 0.0f; // points: StandLoss::InterruptReachLoss there (Query::interrupt)
            float loss = 0.0f;      // points: SpotCost::Walk + exposure + sight + guard + anchor + lockout + interrupt, lower first
            bool viewed = false;    // PositionField::SeesEstimate from `at`
            bool taken = false;     // FieldSpots::Spot::taken
            bool reached = true;    // FieldSpots::Spot::reached
        };

        struct Query
        {
            Position3 at;               // what the bot must see: its victim, the planned fight spot, a chaser
            // The victim at `at`, if any: its own control range (HazardKind::Range) reaching
            // past maxYd does not block cells (header).
            ObjectGuid atGuid;
            float minYd = 0.0f;         // band of cells, 2D from `at`
            float maxYd = 0.0f;
            bool prepare = false;       // before the fight (no fight at `at`: idle circles count fully)
            float staySec = 0.0f;       // no patrol before then (RouteGuard::StaySec)
            std::vector<EnemyFacts const*> const* turnable = nullptr;   // exposure; null = none
            std::vector<Position3> const* points = nullptr;             // sight margin; null = none
            PartyMemberFacts const* guard = nullptr;    // the healer to stand with (StandLoss::GuardedHealer); null = none
            // A place to stand near (the boss module's BossLayout::rangedAt): the walk beyond
            // anchorFreeYd of it is a loss. null = none.
            Position3 const* anchor = nullptr;
            float anchorFreeYd = 0.0f;
            // Price the reach of enemies' interrupts aimed at a random caster (StandLoss::LockoutLoss).
            bool lockout = false;
            // The caster of the bot's planned interrupt duty (StandLoss::InterruptReachLoss); null = none.
            StandLoss::InterruptReach const* interrupt = nullptr;
            bool unsafe = false;        // the bot stands in an idle creature's reach: the walk starts inside it
            bool mayTighten = false;    // the hard line when nothing on the preferred one
            bool hereValid = false;     // header: a cell must save more than `margin` on `lossHere`
            float lossHere = 0.0f;
            float margin = 0.0f;
            std::function<bool(Spot const&)> keep;     // the caller's own rule per cell; empty = all
        };

        struct Result
        {
            Spot spot;
            bool tight = false;         // taken on the hard line
            size_t cells = 0;           // cells in the band
            uint32 checked = 0;         // cells sight checked
            SpotRejects why;
        };

        // Yards from `p` to within q.anchorFreeYd of q.anchor (0 without one).
        inline float AnchorWalkYd(Query const& q, Position3 const& p)
        {
            if (!q.anchor)
                return 0.0f;
            float const dx = p.x - q.anchor->x;
            float const dy = p.y - q.anchor->y;
            return std::max(0.0f, std::sqrt(dx * dx + dy * dy) - q.anchorFreeYd);
        }

        // `idle`: this bot's own idle scan (SafeRoute::IdleCreatures(me)); `budget`: sight checks
        // left this tick (used up here). False = no cell (out.why says why).
        bool Find(Player* me, WorldModel const& world, PartyMemberFacts const& self,
                  SafeRoute::IdleCreatures const& idle, Query const& q, uint32& budget, Result& out);
    }
}

#endif
