/*
 * PartyBot Commander: value of stopping an enemy cast (value-scoring doc 5.1), in points.
 * Shared by InterruptAssigner (send someone or not) and InterruptBehavior (kick now or not).
 * Pure functions on WorldModel facts plus static spell / creature profiles.
 */

#ifndef MANGOS_COMMANDER_CAST_VALUE_H
#define MANGOS_COMMANDER_CAST_VALUE_H

#include "Common.h"
#include "ObjectGuid.h"
#include <vector>

namespace Commander
{
    struct WorldModel;
    struct EnemyFacts;
    struct PartyMemberFacts;
    struct InterruptAbility;

    struct CastValue
    {
        uint32 spellId = 0;
        float points = 0.0f;        // what the party loses if the cast completes
        bool lethal = false;        // the cast would kill its target
        // Mana burn / drain on a known party member: the mana it takes (a live channel: the
        // part still to come, InterruptBenefit), and whether that is mana a healer bot needs
        // for this fight (ManaWorth::Critical). Urgent like `lethal`.
        float manaDrained = 0.0f;
        bool manaCritical = false;
    };

    namespace CastValues
    {
        // Fixed values where the effect has no health amount (tunable).
        static constexpr float SUMMON_POINTS = 5.0f;        // summon whose creature has no profile
        static constexpr float OTHER_POINTS = 1.0f;
        // Time between two casts of the same spell when the creature profile has no repeat delay.
        static constexpr float CAST_INTERVAL_SEC = 8.0f;
        // Run speed used for the cost of walking into range.
        static constexpr float RUN_YARDS_PER_SEC = 7.0f;
        // Mana burn / drain: one point of mana is worth this much healing.
        static constexpr float HEAL_PER_MANA = 2.0f;
        static constexpr float MANA_DRAIN_HEALER_MULT = 1.5f;
        // Summons without a spell duration are counted for this long; long ones are capped.
        static constexpr float SUMMON_DEFAULT_SEC = 30.0f;
        static constexpr float SUMMON_MAX_SEC = 60.0f;
        // EventAI health events: the spell counts for planning once the creature's health is
        // within this many percent above the event's threshold.
        static constexpr float HP_EVENT_WINDOW_PCT = 15.0f;
        // Control that breaks on damage, on a target that is being hit: lasts until the next hit.
        static constexpr float WAKE_ON_DAMAGE_SEC = 2.0f;

        // False if `enemy` is immune to every mechanic `ability` stops casts with (stun on a
        // stun-immune boss), or to its school. Unknown creature: true.
        bool CanStop(InterruptAbility const& ability, EnemyFacts const& enemy);

        // Points lost if `enemy` completes `spellId` on `target`. Empty target = not known yet
        // (planning, or no unit target): the enemy's victim, or the party average for control
        // and mana drain. A unit target outside the party (friendly NPC, an enemy) takes no
        // harmful value. Hand-written interrupt multipliers (spell and creature) included.
        //
        // Empty-target results are cached per (world model, world.version, enemy, spell) in a
        // thread_local table (CastValue.cpp, "Planning cache"): the interrupt assigner alone
        // asks for the same values hundreds of times per refresh. A hit returns exactly what
        // the uncached computation would. Calls with a target are never cached.
        CastValue Evaluate(WorldModel const& world, EnemyFacts const& enemy, uint32 spellId, ObjectGuid target);

        // Points lost to `count` creatures of `entry` at `level` joining the fight: their melee
        // while they exist (lifeMs, 0 = SUMMON_DEFAULT_SEC, capped at SUMMON_MAX_SEC) plus the
        // fight lasting as long as it takes us to kill them. < 0 when the creature is unknown.
        float SummonCreaturePoints(WorldModel const& world, uint32 level, uint32 entry, float count, uint32 lifeMs);

        // Points per second the party loses while the hostile totem `totem` stands: the spell it
        // keeps hitting with (creature_template.totem_spell_id, a periodic trigger aura; its hit
        // spell is valued like any cast, Evaluate with no target) per pulse, times the members
        // inside the spell's radius when it is an area spell, over the pulse period (the aura's
        // amplitude, else CAST_INTERVAL_SEC). 0: no totem spell, or nobody of us in its area.
        float TotemHarmRate(WorldModel const& world, EnemyFacts const& totem);

        // Drops every thread's planning cache at its next use. Call after the profile store
        // changes without a world refresh (`.partybot ai reload overrides`).
        void InvalidateCache();

        // Most valuable interruptible spell the enemy can cast next: its creature profile
        // (EventAI health events only near their threshold) and its last cast this fight.
        CastValue PlannedCast(WorldModel const& world, EnemyFacts const& enemy);

        // Seconds from the start of `spellId` (spell profile) to its end: the cast time, a
        // channel's duration. 0 when unknown or instant.
        float CastSecOf(uint32 spellId);

        // What the enemy's current cast (or, when it is not casting, PlannedCast for planning)
        // is worth when it completes, times the chance it lives long enough to complete it.
        // A live channel is worth the part still to come (castRemainingMs / castTotalMs). The
        // gross value: what killing it before the cast ends saves (FocusAssigner's intercept).
        CastValue InterruptBenefit(WorldModel const& world, EnemyFacts const& enemy);

        // Points per second `enemy` deals instead of a stopped cast while `lockedSchool` is
        // locked (user 2026-12-05: a stopped Fireball becomes a Frostbolt): the best of its
        // swings at its victim (Value::HitDps; a caster standing back as if it swung at once)
        // and each available profile spell of another school, Evaluate (no target) over its
        // interval (repeat delay, cast time, at least one spell list check).
        float ReplacementRate(WorldModel const& world, EnemyFacts const& enemy, uint8 lockedSchool);

        // What interrupting the current cast (or planning for its best cast) is worth: the
        // InterruptBenefit of the cast less ReplacementRate(its school) x the casting time it
        // still had (the full cast time when planned). A damage cast the enemy can replace with
        // another (a second school, a filler of about the same rate) is worth little; a heal,
        // summon, control or mana drain is not replaced in kind and keeps most of its value.
        // A cast that kills (lethal) or takes mana a healer needs (manaCritical) keeps its whole
        // value. `worthlessSpellId` counts as worth nothing (the brain's: the main ranged spell
        // of a caster lured out of its victim's sight, which fails anyway); planning then takes
        // the enemy's next best cast. Used by the interrupt duties and their reserves.
        CastValue StopBenefit(WorldModel const& world, EnemyFacts const& enemy, uint32 worthlessSpellId = 0);

        // Points `mana` drained from `member` is worth (the mana part of a mana burn / drain;
        // DispelValue for mana leech debuffs): HEAL_PER_MANA per mana, times
        // MANA_DRAIN_HEALER_MULT on a healer bot. 0 when mana is not its active power (a druid
        // in bear / cat form is immune).
        float DrainedManaPoints(WorldModel const& world, PartyMemberFacts const& member, float mana);

        // Extra benefit of `ability` locking the school of `interruptedSpellId`: other casts of
        // that school the enemy would make during the lockout, plus the enemy walking into melee
        // when its main ranged spell is locked (that spell counts once: the larger of its blocked
        // casts and the walk-in term), each less what the enemy does in its time instead
        // (ReplacementRate, as StopBenefit). `worthlessSpellId` (StopBenefit) adds nothing.
        // 0 for stuns and silences (no lockout). Repeat delays count from the latest cast start
        // seen (EnemyFacts::castStarts, at refresh time).
        float LockoutBenefit(WorldModel const& world, EnemyFacts const& enemy,
                             InterruptAbility const& ability, uint32 interruptedSpellId, uint32 worthlessSpellId = 0);

        // Cost of `who` using `ability` on `enemy` to stop `cast`: its global cooldown, walking
        // into range, and the ability being on cooldown when this or another enemy casts
        // something worse than `cast` (repeat delays from the creature profiles, counted from
        // each spell's latest cast start seen; a cast running now is not delayed).
        // That cost for one bot alone (it counts no other interrupter): what the behavior uses
        // when the plan did not judge this cast (InterruptDuty::castingNow false). The team's
        // assignment uses InterruptActionCost plus the team reserves (ExpectedCasts) instead.
        float InterruptCost(WorldModel const& world, PartyMemberFacts const& who,
                            InterruptAbility const& ability, EnemyFacts const& enemy, CastValue const& cast);

        // The action part of InterruptCost: the global cooldown and walking into range.
        float InterruptActionCost(WorldModel const& world, PartyMemberFacts const& who,
                                  InterruptAbility const& ability, EnemyFacts const& enemy);

        // An interruptible cast an enemy is expected to make later (team cooldown budget,
        // 2026-11-17), not the one running now: from its creature profile and last cast seen.
        struct ExpectedCast
        {
            ObjectGuid enemy;
            uint32 spellId = 0;
            uint8 school = 0;
            float waitSec = 0.0f;       // not before: its repeat delay left
            float intervalSec = 0.0f;   // then about once per this (repeat delay, else CAST_INTERVAL_SEC)
            float points = 0.0f;        // Evaluate, empty target, less its replacement (StopBenefit); > 0 only
        };
        std::vector<ExpectedCast> ExpectedCasts(WorldModel const& world);

        // Chance `next` comes while `ability` is on its cooldown if used now:
        // min(1, (cooldown - wait) / interval). `usedOnIt`: used on `enemy`'s (= next.enemy)
        // running cast; its school lockout blocks `next` for that long anyway (same school).
        float ShareInCooldown(EnemyFacts const& enemy, ExpectedCast const& next, InterruptAbility const& ability, bool usedOnIt);
    }
}

#endif
