/*
 * PartyBot Commander layer 1: fight-wide rates (value-scoring doc section 3).
 *  - incoming melee damage per second, after armor
 *  - damage the party deals per second, measured from enemy health over a few seconds
 *  - the same over the whole fight so far, per damage dealer (RateFacts::fightDpsPerDealer)
 *  - each damage dealer's own rate while it hits (PartyMemberFacts::expectedDps), fight or not
 * Pure data, one instance per PartyCommander. Runs after ThreatHistory::Annotate.
 * Enemies fighting only an ally (EnemyFacts::onAllyOnly) are left out: their stored rows are
 * dropped while they are, and measured again from scratch once they fight the party.
 */

#ifndef MANGOS_COMMANDER_COMBAT_RATES_H
#define MANGOS_COMMANDER_COMBAT_RATES_H

#include "Commander/Perception/WorldModel.h"
#include "Commander/Perception/Forecast/DamageDealt.h"
#include <deque>
#include <unordered_map>

namespace Commander
{
    class CombatRates
    {
    public:
        static uint32 const MIN_WINDOW_MS = 2000;
        static uint32 const MAX_WINDOW_MS = 6000;

        // RateFacts::fightDpsPerDealer once something could be hit this long.
        static uint32 const MIN_MEASURED_FIGHT_MS = 8000;

        // PartyMemberFacts::expectedDps: seconds of hitting after which the measurement counts,
        // the time over which older hitting fades (weight e^-sec/MEMBER_MEMORY_SEC), and the
        // bounds of measured / estimated (a bad estimate is corrected, a stretch of misses or
        // a pet's burst does not run away with it).
        static constexpr float MIN_MEMBER_SEC = 10.0f;
        static constexpr float MEMBER_MEMORY_SEC = 120.0f;
        static constexpr float MIN_MEMBER_FACTOR = 0.25f;
        // (6: a caster player's estimate is his melee weapon, a dagger's 7/s against 40/s of spells)
        static constexpr float MAX_MEMBER_FACTOR = 6.0f;

        // Fills world.rates and every member's expectedDps from the freshly built model and
        // stores a sample.
        void Annotate(WorldModel& world, uint32 nowMs);

    private:
        // PartyMemberFacts::expectedDps (WorldModel.h): fading sums of a member's measured
        // damage, its seconds of hitting and its estimate x those seconds.
        struct MemberDps
        {
            DamageDealt::Activity seen;     // ActivityOf when last read
            float damage = 0.0f;
            float sec = 0.0f;
            float estimated = 0.0f;
        };
        void AnnotateMembers(WorldModel& world);
        std::unordered_map<uint64, MemberDps> m_members;

        // Whole fight: enemy health lost from sample to sample since the first one.
        uint32 m_fightStartMs = 0;
        uint32 m_fightLastMs = 0;
        float m_fightLost = 0.0f;
        // RateFacts::fightDpsPerDealer: time something could be hit, and that time x the
        // damage dealers that could act, since the first sample.
        uint32 m_hittableMs = 0;
        float m_dealerSec = 0.0f;       // x RateFacts::fightingDealers

        struct Row
        {
            ObjectGuid enemy;
            float health;
        };
        struct Sample
        {
            uint32 timeMs;
            std::vector<Row> rows;
        };
        std::deque<Sample> m_samples;
    };
}

#endif
