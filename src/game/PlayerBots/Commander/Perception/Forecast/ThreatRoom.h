/*
 * PartyBot Commander layer 1 (eyes): how much threat room a damage dealer (or pet) needs on an
 * enemy someone else holds. Facts and thresholds only; who stops or switches is decided by
 * ThreatBehavior (stop hitting) and TargetAssigner (which enemy to hit).
 * Design: .kiro/docs/2026-11-01-threat-behavior.md section 2, target assignment
 * .kiro/docs/2026-11-07/2026-11-07-target-assignment.md 2.1.
 *
 * Stop rule (keep hitting the current target while room >= Stop):
 *   max(STOP_SHARE x holder's threat, max(own threat rate x cover, cast lump)) + pending hit
 *   cover = one bot tick, or NEW_ENEMY_LEAD_SEC (at least one tick) on an enemy first seen less
 *   than NEW_ENEMY_SETTLE_SEC ago: a fresh add the tank has 0 (or 20) threat on is pulled by
 *   the first hit (combat scenario 6, VanCleef's guards).
 *   cast lump = PartyMemberFacts::fillerCritThreat: a bot with a cast time filler (Frostbolt,
 *   Shadow Bolt) adds a whole crit at the end of the cast, not a tick of its rate.
 *   pending hit = its own PartyMemberFacts::pendingHit on that enemy (the cast running, the
 *   bolt in the air): it lands whatever the bot does now (gordok-20261129-182718: the mage
 *   started a Frostbolt with a bolt still in the air and 528 room, then a crit for 1392 with
 *   811 room; the rule asked for 80 and 216).
 * Enter rule (switch onto another enemy only while room >= Enter): the same with more margin,
 *   so a bot near the stop line does not switch on, get stopped, switch off and back again:
 *   max(ENTER_SHARE x holder's threat, max(own rate x max(ENTER_TICKS ticks, cover + one
 *   tick), cast lump x ENTER_LUMP_FACTOR)) + pending hit.
 * Own threat rate: measured on that enemy, else the best measured on any enemy (just switched),
 * else Value::FALLBACK_DPS_PER_LEVEL x level (fight just started).
 * Holder growth (2026-12-02, doc .kiro/docs/2026-12-02-leveling-ranged.md A): the next hit lands
 * after its cast and flight, and the holder's threat grows meanwhile. Both rules take
 *   credit = aggro factor (ThreatView, the bot's own entry: 110% / 130%) x holder rate x land sec
 * off the "own rate / cast lump" term (never below 0; the share term stays the margin):
 *   land sec = FinishForecast::FillerLandMs for a bot with a cast-time filler, else one tick.
 *   holder rate = the holder's measured threat per second on that enemy (ThreatEntry::
 *   threatPerSec), else for a tank holder ThreatGap::FillRate x HOLDER_ESTIMATE_TRUST (the
 *   fight just started), else 0.
 * Before, the room was the holder's threat now: at the start of a pull the mage waited until the
 * tank alone covered a whole Frostbolt crit x 1.5, started its cast then and the others had
 * killed the enemy before it landed (open world leveling, user 2026-12-02).
 */

#ifndef MANGOS_COMMANDER_THREAT_ROOM_H
#define MANGOS_COMMANDER_THREAT_ROOM_H

#include "Commander/Perception/WorldModel.h"

namespace Commander
{
    namespace ThreatRoom
    {
        static constexpr float STOP_SHARE = 0.10f;
        static constexpr float ENTER_SHARE = 0.15f;
        static constexpr float ENTER_TICKS = 2.0f;
        static constexpr float NEW_ENEMY_SETTLE_SEC = 3.0f;
        static constexpr float NEW_ENEMY_LEAD_SEC = 2.0f;
        static constexpr float ENTER_LUMP_FACTOR = 1.5f;
        // A tank's estimated rate before it was measured on the enemy counts this much (header).
        static constexpr float HOLDER_ESTIMATE_TRUST = 0.5f;
        static_assert(ENTER_SHARE > STOP_SHARE, "entering needs more room than the stop rule");

        // Threat `who` adds per second to `enemy` (see file comment).
        float OwnRate(WorldModel const& world, ObjectGuid who, EnemyFacts const& enemy);
        // Threat per second the holder of `enemy` adds to it (header "Holder growth").
        float HolderRate(WorldModel const& world, EnemyFacts const& enemy);
        // Room the holder's growth gives `who` by the time its next hit lands (header).
        float Growth(WorldModel const& world, ObjectGuid who, EnemyFacts const& enemy, float tickSec);
        // First seen less than NEW_ENEMY_SETTLE_SEC ago.
        bool Settling(WorldModel const& world, EnemyFacts const& enemy);
        // Room `who` must keep to go on hitting `enemy`; `tickSec` = bot update interval.
        float Stop(WorldModel const& world, ObjectGuid who, EnemyFacts const& enemy, float tickSec);
        // Room `who` needs to start hitting `enemy`.
        float Enter(WorldModel const& world, ObjectGuid who, EnemyFacts const& enemy, float tickSec);
    }
}

#endif
