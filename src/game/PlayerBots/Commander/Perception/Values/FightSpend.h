/*
 * PartyBot Commander layer 1 (eyes): what a bot's recent fights cost it, and how long it stood
 * between them. A fact the bot keeps about itself (TeamBotAI::m_fightSpend, updated every bot
 * tick in UpdateBody); RestValue turns it into the shares it drinks and eats below.
 *  - user 2026-11-24: casters drank after every single open-world creature and used up their
 *    drinks: drink when the mana left will not cover the next fight (FightManaSpend until
 *    2026-12-02).
 *  - user 2026-12-02: the same for food (bots ate below 95% after every fight, companions
 *    paid for it), counting the damage taken without heals (the one hits land on: will it live
 *    through the next fight if nobody heals it?), and the regeneration standing until the next
 *    fight (the gap between fights).
 *
 * One fight = in combat to out of combat, alive at the end. Its record:
 *   mana   mana when it started minus mana when it ended, a share of the pool (net:
 *          regeneration and potions during the fight count, as they do for what is left);
 *          0 without a mana pool
 *   taken  all damage taken during it (Forecast/DamageIntake::TotalTaken, heals not counted),
 *          a share of its maximum health
 *   gap    seconds from the end of the fight recorded before it to its start, at most
 *          GAP_MAX_SEC (travel, a break); unknown (< 0) for the first one in a place, after a
 *          death, or after the other kind of place
 * Fights costing less than MIN_SPEND_SHARE of both are not counted (a brush with combat: a
 * creature hit by someone else, a critter) and do not end the gap.
 * Dungeons (and raids) and the open world keep their own fights: the fights differ.
 */

#ifndef MANGOS_COMMANDER_FIGHT_SPEND_H
#define MANGOS_COMMANDER_FIGHT_SPEND_H

#include <array>
#include <cstdint>

class Player;

namespace Commander
{
    struct FightSpendState
    {
        static constexpr uint32_t KEPT = 5;     // the last fights kept per place

        struct Fight
        {
            float mana = 0.0f;      // shares
            float taken = 0.0f;
            float gapSec = -1.0f;   // < 0 unknown
        };
        struct Fights
        {
            std::array<Fight, KEPT> kept{};     // a ring
            uint32_t count = 0;                 // fights recorded (may exceed KEPT)
        };

        bool inFight = false;
        bool fightInDungeon = false;
        float startMana = 0.0f;
        uint64_t startTaken = 0;
        uint32_t startMs = 0;
        // The end of the last fight recorded (0 = none: start, death).
        uint32_t lastEndMs = 0;
        bool lastEndInDungeon = false;
        Fights openWorld;
        Fights dungeon;
    };

    namespace FightSpend
    {
        static constexpr float MIN_SPEND_SHARE = 0.02f;
        static constexpr float GAP_MAX_SEC = 120.0f;

        // Every bot tick: starts and ends the fight record.
        void Update(Player const* me, FightSpendState& state);

        struct Averages
        {
            bool known = false;     // at least `minFights` recorded in this kind of place
            float mana = 0.0f;
            float taken = 0.0f;
            float gapSec = -1.0f;   // over the fights with a known gap; < 0 none
        };
        // The last fights in this kind of place.
        Averages Average(FightSpendState const& state, bool dungeon, uint32_t minFights);

        // Seconds since the last fight recorded in this kind of place ended; < 0 unknown (none,
        // a death, the other kind of place) or in a fight.
        float SinceFightSec(FightSpendState const& state, bool dungeon, uint32_t nowMs);
    }
}

#endif
