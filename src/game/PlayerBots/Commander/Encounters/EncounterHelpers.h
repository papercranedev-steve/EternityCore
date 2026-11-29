/*
 * PartyBot Commander: small helpers shared by boss modules (pure functions on facts / plan).
 */

#ifndef MANGOS_COMMANDER_ENCOUNTER_HELPERS_H
#define MANGOS_COMMANDER_ENCOUNTER_HELPERS_H

#include "Common.h"
#include "Commander/CommanderTypes.h"
#include "Commander/Coordination/DutyAllocator.h"
#include <functional>
#include <vector>

namespace Commander
{
    struct WorldModel;
    struct TeamPlan;
    struct EnemyFacts;
    struct PartyMemberFacts;
    struct Position3;
    struct VoiceEvent;
    enum class VoiceTier : uint8;

    namespace EncounterHelpers
    {
        // A line for the players (TeamPlan::voice, Commands/Voice/PartyVoice.h): `key` a
        // PlayerBots/i18n "voice.boss.*" key, `speaker` empty: the main tank bot.
        VoiceEvent Line(char const* key, VoiceTier tier, ObjectGuid speaker = ObjectGuid());
        // First enemy with this entry (alive enemies only are in the snapshot).
        EnemyFacts const* FindEnemyByEntry(WorldModel const& world, uint32 entry);
        bool HasEnemyEntry(WorldModel const& world, uint32 entry);

        // The main tank (bot or player, Perception/Tanks.h), or null.
        PartyMemberFacts const* FindTank(WorldModel const& world);
        // Who holds `enemy`: its victim if that is a party member (not a pet), else the main tank.
        PartyMemberFacts const* FindHolder(WorldModel const& world, EnemyFacts const* enemy);
        // Healer-role bot that can act with the least mana; null if none.
        PartyMemberFacts const* FindLowestManaHealer(WorldModel const& world);

        // Overrides plan.focus (TargetAssigner's choice) with `enemy`; keeps sinceMs when the
        // focus does not change. Score fields come from FocusAssigner::Evaluate. Both hand the
        // bots their targets again from the new focus (RedistributeTargets).
        void SetFocus(WorldModel const& world, TeamPlan& plan, EnemyFacts const& enemy, char const* reason);
        void ClearFocus(WorldModel const& world, TeamPlan& plan);
        // TargetAssigner::Distribute after a boss module changed the plan (module "target" on).
        void RedistributeTargets(WorldModel const& world, TeamPlan& plan);

        // Cost of not healing `target` for two bot ticks (same as ThreatBehavior's heal veto):
        // the damage it takes meanwhile, plus its death penalty if it would not last.
        float HealDelayCost(WorldModel const& world, PartyMemberFacts const& target);

        Proposal MakeReplace(char const* source, ProposalTier tier, BotActionType type,
                             ObjectGuid target = ObjectGuid(), SpellEntry const* spell = nullptr);
        Proposal MakeHealVeto(char const* source, ObjectGuid target);

        // One intercept need (OfferDuties) to kill `e` now, worth `points`: bots that deal
        // damage, ranged within FocusAssigner::INTERCEPT_RANGE first, melee within
        // MELEE_INTERCEPT_RANGE, the closest first; never `skip` (the tank on the boss). On equal
        // points the one closest to `tieTo` first. Its EnemyHandled key keeps FocusAssigner's own
        // intercept of the same enemy from sending a second bot. No candidate: no need.
        void AddKillNeed(WorldModel const& world, EnemyFacts const& e, float points, char const* reason,
                         Position3 const& tieTo, ObjectGuid skip, std::vector<DutyNeed>& needs);
        // The same, only bots `who` accepts. A bot whose main attack has a dead zone
        // (PartyMemberFacts::minAttackRangeYd, the hunter) and stands inside it of `e` answers
        // for KILL_NEED_DEAD_ZONE_SHARE of the points (it melees it): one it can shoot first.
        void AddKillNeed(WorldModel const& world, EnemyFacts const& e, float points, char const* reason,
                         Position3 const& tieTo, std::function<bool(PartyMemberFacts const&)> const& who,
                         std::vector<DutyNeed>& needs);
        static constexpr float KILL_NEED_RANGED_FIRST = 1000.0f;
        static constexpr float KILL_NEED_DEAD_ZONE_SHARE = 0.5f;
        // A ranged bot whose main attack is quick (no filler slower than a global cooldown: a
        // hunter, not a mage's Frostbolt): it kills fodder one by one (DamageTargets' rule).
        bool QuickRanged(PartyMemberFacts const& m);

        // An event in waves (boss doc G5): when anyone last fought (an enemy of ours or of an
        // ally, an ally in combat, a member in combat). The modules' "no sitting down between
        // waves" lets the party drink again after a long quiet (a wipe leaves the event on).
        struct WaveWatch
        {
            uint32 lastFightMs = 0;
            // Once per refresh; true while anyone fights.
            bool Update(WorldModel const& world);
            uint32 QuietMs(uint32 nowMs) const;
        };

        // Waves on a script's fixed clock (boss doc 2.3: Belnistrasz, the Disciple of Naralex):
        // `spawnSec[i]` = seconds from the schedule's zero to wave i spawning, `travelSec` until
        // it reaches the party. The module reads the live event in Refresh and calls Start each
        // refresh while it is on; Clear when it is over.
        struct WaveClock
        {
            uint32 zeroMs = 0;      // WorldTimer ms of the schedule's zero; 0 = not set

            // Sets the zero once. A wave creature already in sight (the module turned on late:
            // Matches only sees enemies): its first sighting (EnemyFacts::firstSeenMs) minus its
            // wave's spawn and travel, the earliest of them; `waveOf` gives a creature's wave
            // index, -1 for none. None in sight: now (the ritual seen before any wave).
            void Start(WorldModel const& world, uint32 nowMs, float const* spawnSec, uint32 count,
                       float travelSec, int (*waveOf)(EnemyFacts const&));
            // Waves spawned so far and still to come; seconds until the next reaches the party
            // (-1 = none coming). Nothing before Start.
            void State(uint32 nowMs, float const* spawnSec, uint32 count, float travelSec,
                       uint32& arrived, uint32& left, float& nextSec) const;
            void Clear() { zeroMs = 0; }
        };
    }
}

#endif
