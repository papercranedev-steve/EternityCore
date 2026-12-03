/*
 * PartyBot Commander layer 1 (eyes): what standing near enemies that fight someone else costs
 * a member (doc .kiro/docs/2026-11-10-position-field.md 16 step 4). Shared by the healer and
 * ranged stance modules, so both price "too close" the same way.
 *
 * Who may turn (Turnable, user 2026-12-03): an enemy turns only to someone on its threat list.
 * So the enemies that act, fight us (not only an ally), do not hit the member yet and either
 *  - have the member on their threat list, or are its victim / its bolt's target (its threat
 *    lands with the next hit), or
 *  - hit a member it heals (a healer, PartyMemberFacts::HealsTeam: a heal's threat goes on every
 *    enemy fighting the one healed).
 * Each enemy once, whichever rule takes it. A mage on one enemy does not price the others the
 * tank holds: they have never seen it.
 *
 * Those enemies turn to the member (a heal's threat, an overpull); each reaches it after
 * arrival = gap / ENEMY_RUN_SPEED seconds (gap = to the enemy's edge):
 *   Loss = TURN_CHANCE x (DeathPenalty(member) x DeathChance + sum of Value::LostAction(member, exposed))
 *  - exposed = max(0, MAX_GAIN_SEC - arrival), per enemy: the usual case, the tank takes it back
 *    within MAX_GAIN_SEC; the member's casts are pushed back or stopped meanwhile.
 *  - DeathChance = clamp(1 - death / reclaim, 0, 1) (user 2026-12-03: "a few hits kill me: stand
 *    farthest; five or six: stand and cast"), for all of them turning together (one heal turns
 *    a whole pack): death = when (health + absorbs) runs out under what hits the member now plus
 *    each enemy from its arrival on (nearest first); reclaim = min(RECLAIM_WORST_SEC, the longest
 *    time to die of them): the time until someone takes them back, the member gets away or they
 *    die, taken as anything up to that (other duties may fail). The farther the spot, the later
 *    they arrive: the less sturdy the member, the more each yard back is worth. One enemy:
 *    death = arrival + (health + absorbs) / (what hits it now + the enemy).
 * The health the hits take is not counted (until 2026-12-03 Value::HitLoss over `exposed`):
 * a hit it survives is healed or drunk back, and in a small party it outweighed the member's
 * whole action (open world: a mage walked to 21 yd from one mob fighting the player before its
 * first cast).
 * Moved here from HealerStanceBehavior (its SpotLoss "enemies" term, step E).
 */

#ifndef MANGOS_COMMANDER_EXPOSURE_H
#define MANGOS_COMMANDER_EXPOSURE_H

#include "Commander/Perception/WorldModel.h"
#include <vector>

namespace Commander
{
namespace Exposure
{
    float const TURN_CHANCE = 0.5f;         // the enemies turn to the member within the horizon
    float const ENEMY_RUN_SPEED = 7.0f;
    float const MAX_GAIN_SEC = 3.0f;
    // Longest enemies that turned stay on the member (header DeathChance): about six melee
    // hits (user 2026-12-03 estimate, not measured).
    float const RECLAIM_WORST_SEC = 12.0f;

    // Gap from `p` to the edge of `e`, 2D.
    float Gap(EnemyFacts const& e, Position3 const& p);

    // Every enemy of `enemies` turns to `member` standing at `p`: the chance it dies before
    // they are taken back (header).
    float DeathChance(WorldModel const& world, PartyMemberFacts const& member,
                      std::vector<EnemyFacts const*> const& enemies, Position3 const& p);

    // Every enemy of `enemies` around `p` (header Loss).
    float LossAt(WorldModel const& world, PartyMemberFacts const& member,
                 std::vector<EnemyFacts const*> const& enemies, Position3 const& p);

    // A channel caster (cannot step away, 2026-11-12, doc .kiro/docs/2026-11-11-aoe-threat.md 8):
    // an enemy at `gapYd` that turns to it as the channel starts comes at `speed` (the spell's
    // slow included) and pushes it back from gap / speed on until the tank has it back
    // (MAX_GAIN_SEC later) or the channel of `channelSec` ends, whichever is first:
    //   exposed = max(0, min(channelSec, arrival + MAX_GAIN_SEC) - arrival)
    //   Loss = TURN_CHANCE x LostAction(member, exposed)
    // Only for cast spots before the fight, with no enemy to value (AreaSpot); once enemies are
    // there AreaValue's worst case prices the spot (doc .kiro/docs/2026-11-12-mage-hold.md 3.1).
    float ChannelLoss(WorldModel const& world, PartyMemberFacts const& member, float gapYd, float speed, float channelSec);

    // The enemies that may turn to `member` (header "Who may turn"). (Those hitting it already
    // are the escape module's.)
    std::vector<EnemyFacts const*> Turnable(WorldModel const& world, ObjectGuid member);

    // Every enemy that acts, fights us (not only an ally) and does not hit `member`, whether it
    // may turn to it or not: whose melee (cleaves, area spells) it should not stand in.
    std::vector<EnemyFacts const*> Fighting(WorldModel const& world, ObjectGuid member);
}
}

#endif
