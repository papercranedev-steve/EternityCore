/*
 * PartyBot Commander layer 3: where a melee damage dealer stands while the party fights
 * ("meleestance"). Design: movement handoff doc 2026-11-07 step 3 (melee part; tanks later).
 *
 * Before: the original chase (CombatBotBaseAI::BeginChasing, MoveChase behind the victim)
 * walked any path to the victim, also past idle packs; the brain only drew a straight line
 * (RouteRisk::CrossesIdle). A melee bot without a target followed the player.
 *
 * Now the module takes the chase and the follow over (Takeover::Stance, TeamBotAI::
 * IsChaseControlled: BeginChasing stands down, UpdateAI does not follow the leader) while the
 * party fights (WorldModel::InFight), also for a bot not in combat itself.
 *
 * The enemy to stand at: the brain's target for the bot (TeamPlan::targets), else its victim.
 *  - Its walk there passes an idle creature or finds no path (RouteRisk::Blocked: the navmesh
 *    route of Perception/Spatial/MeleeRoutes.h, the straight line before it is checked), or the enemy
 *    stands in a patrol's path away from the pile (PatrolGuardPlan::avoid): no chase; a chase
 *    under way is stopped (StopChase). The brain gives it another target next refresh
 *    (DamageTargets: a current target it cannot walk to counts as none).
 *  - Otherwise chase it (BotActionType::Chase: attack it if it is not the victim yet, MoveChase
 *    at the chosen angle). Angle: the victim hits this bot: 0 (in front, no circling); else
 *    one of ANGLES (behind, the back diagonals, the sides; exact melee spots at the chase
 *    distance, both bounding radii plus the gap, not field cells),
 *    since 2026-11-14 by points (tank fight spot doc step 5; before: the first that passed):
 *      excluded  an idle creature's reach, an idle patrol's walk before the fight should end
 *                (Perception/Spatial/PatrolZone.h), an area dangerous to melee (HazardZones:
 *                an exclusion, stepping out of one is the position module's);
 *      loss      (user 2026-11-29) where the victim's knockbacks throw this bot from the spot,
 *                away from it (Values/KnockbackLoss::Beside over the horizon: its area and
 *                random ones; a wall or a corner behind the spot ~0, open room or a ledge
 *                costs the way back; tank fight spot doc 18);
 *                in front of the victim (its front half: parry and block):
 *                FRONT_LOSS_SHARE x LostAction(horizon); + SpotCost::Walk of the straight walk
 *                there from the spot of the angle it chases at (or from the bot, not chasing yet);
 *      the angle it chases at is kept while it is allowed and loses at most MOVE_MARGIN_SEC of
 *      LostAction more than the best; none allowed: behind (PI).
 *    Proposed only when the bot does not run that chase yet (TeamBotAI::GetChaseAngle) or the
 *    angle changes. Value: out of reach Value::LostAction(HORIZON_SEC), in reach
 *    LostAction(KEEP_SEC) (keeps up with the victim), cost 0; tier Assigned.
 * Chained melee hits (user 2026-11-29): the server's Cleave of a creature does not look at
 * facing, it jumps from its victim to the nearest units within 5 yd of it, edges
 * (EnemyFacts::meleeChainYd). Behind it at MoveChase distance 1 a melee stood ~2 yd from its
 * centre, ~3 yd from the tank, and took the cleaves (11 Rivendare fights: hit up to 5.5 yd
 * from the tank's centre, never from 5.8). So when the enemy has such a hit and hits someone
 * else, the chase distance puts the bot CHAIN_REACH_MARGIN_YD inside its standing melee
 * reach (Unit::GetCombatReachToTarget, no leeway: 5.08 yd centre to centre at Rivendare, ~4 yd
 * from his centre); safe from the cleave when the tank stands ~2 yd or more from the other
 * side (TankStanceBehavior keeps it off the enemy's face). Nearer than that spot by
 * CHAIN_STEP_SLACK_YD while the enemy stands: a backwards step there (Backpedal; a chase
 * does not move a bot that stands nearer than its distance).
 * Gap closer (ClassKit::GapCloser, warrior Intercept; review 2026-11-26, before: the rotation's
 * own): out of reach on an open walk (the checks above), the enemy standing still (a moving one
 * comes to the pile or is brought there, the stun would keep it away from the tank), not in an
 * area dangerous to melee, in sight, CanCastWithStance (range, rage and stance swap, kept
 * controls, the pull's "no charge"). Proposed next to the chase: value the chase's plus
 * LostAction(walk seconds saved), cost LostAction(GCD); the arbiter takes the better one.
 * No enemy it can walk to: wait near the tank (Tanks::Main, else the leader). Farther than
 * WAIT_NEAR_YD: walk to a position field cell WAIT_MIN_YD..WAIT_MAX_YD from it (since
 * 2026-11-10, step C), within WAIT_MAX_DZ_YD of its height (since 2026-11-30: a rogue stood on
 * the floor under the tank's platform, arugal-20261130-165353;
 * FieldSpots::Collect: ground linked to the party, no idle creature, no
 * patrol before the fight ends, a grid walk there), shortest walk first, then this bot's own
 * idle scan and a safe path (SafeRoute::PathIsSafe); value LostAction(walk seconds) as the
 * walk saved later, cost 0. Nothing found, or no field: it stays (trace "stance": why). The
 * chase spots above are exact points at the victim's reach, not field cells.
 * Detour (since 2026-11-29, wyrmthalak-20261129-213019, as MeleeRoutes): the path may be any
 * length; a path the idle scan does not hold is checked again with a scan as wide as it needs
 * (SafeRoute::ScanRadiusFor, up to MAX_WAIT_SCAN_YD). Before, a 1.8x cap: a rogue knocked off
 * a platform had only the ramp walk back and stood still.
 *
 * Stalled chase (since 2026-11-29, wyrmthalak-20261129-231325; user: the hands report what
 * does not work out, the layer above deals with it): the original chase (MoveChase) stood 31 s
 * on a pillar top a knockback threw a rogue onto, 50 Backstabs failed on line of sight, and it
 * walked only once the boss moved; the module saw "already chasing" and proposed nothing. Now
 * the hands report it (PartyMemberFacts::chaseStallMs: the ordered chase on this enemy, no
 * spline, not moved, out of melee reach or its casts on it failing on line of sight). After
 * CHASE_STALL_MS: a MoveTo (pathfinding point walk, as the tank's) to the chase spot of the
 * angle and gap it would chase at, at least STALL_WALK_MIN_YD away (3D), held for the walk;
 * value as an out-of-reach chase; trace "stance". When the hold ends the chase starts again
 * from where it got to.
 *
 * Not while: the retreat runs, rooted, the bot cannot act, out of combat and told to wait by
 * the pull (PullPlan::HoldsWaiting), or a movement hold is on (a MoveTo of the position module
 * or its own walk: then Hold so the rotation does not stop the walk). The map checks run for
 * at most MAX_GEOMETRY_CHECKS points per tick.
 *
 * Known limits: the chase's own path (MoveChase follows a moving victim) is not checked
 * between refreshes; one melee does not avoid another's spot; areas (HazardZones) are left to
 * the position module, which steps melee out once per area.
 */

#ifndef MANGOS_COMMANDER_MELEE_STANCE_BEHAVIOR_H
#define MANGOS_COMMANDER_MELEE_STANCE_BEHAVIOR_H

#include "Commander/Behaviors/IBehavior.h"

namespace Commander
{
    class MeleeStanceBehavior : public IBehavior
    {
    public:
        static constexpr float MELEE_REACH = 5.0f;          // DamageTargets::MELEE_REACH
        static constexpr float SPOT_GAP = 1.0f;             // MoveChase distance
        static constexpr float WAIT_NEAR_YD = 15.0f;
        // Band of position field cells around the tank while waiting (the rings before: 6 and 10).
        static constexpr float WAIT_MIN_YD = 5.0f;
        static constexpr float WAIT_MAX_YD = 11.0f;
        // The cells also lie within this height of the tank (the band is 2D: a floor under the
        // tank's platform is not "near" it).
        static constexpr float WAIT_MAX_DZ_YD = 6.0f;
        static constexpr uint32 MAX_GEOMETRY_CHECKS = 4;    // pathfinding each
        static constexpr float MAX_WAIT_SCAN_YD = 130.0f;   // = MeleeRoutes::MAX_SCAN_YD
        static constexpr float HORIZON_SEC = 8.0f;
        static constexpr float KEEP_SEC = 1.0f;
        // Share of a melee bot's output lost in front of its victim (parry and block; behind it
        // neither). Untested guess: mob parry ~5-14%, plus block for shield bearers.
        static constexpr float FRONT_LOSS_SHARE = 0.1f;
        // The angle it chases at changes only for a spot better by this much of its LostAction.
        static constexpr float MOVE_MARGIN_SEC = 1.0f;
        static constexpr float PATH_FACTOR = 1.2f;
        static constexpr uint32 HOLD_EXTRA_MS = 500;
        // Chained melee hits (header): the spot is this much inside the reach (centre to
        // centre), so a small step of the victim does not take the bot out of it.
        static constexpr float CHAIN_REACH_MARGIN_YD = 1.0f;
        // Steps back when this much nearer than that spot.
        static constexpr float CHAIN_STEP_SLACK_YD = 1.0f;
        // Stalled chase (header): reported this long, a walk to the spot at least this far
        // (nearer, the walk would end where it stands), held at least this long.
        static constexpr uint32 CHASE_STALL_MS = 1000;
        static constexpr float STALL_WALK_MIN_YD = 1.5f;
        static constexpr uint32 STALL_WALK_MIN_HOLD_MS = 1500;

        char const* GetId() const override { return "meleestance"; }
        bool AppliesTo(TeamBotAI const* bot) const override;
        bool TakesOver(Takeover what, TeamBotAI const* bot, WorldModel const& world, TeamPlan const& plan) const override;
        void Propose(TeamBotAI const* bot, WorldModel const& world,
                     TeamPlan const& plan, std::vector<Proposal>& out) const override;
    };
}

#endif
