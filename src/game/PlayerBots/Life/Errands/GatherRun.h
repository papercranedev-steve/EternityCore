/*
 * Bot daily life (PlayerBots/Life), errand: gather with its gathering professions, the real
 * practice of them (user 2026-11-21; design .kiro/docs/2026-11-21-companion-professions.md
 * stage 4). Skin the corpses around once their loot is gone, open the herb and ore nodes its
 * skill can (Shared/Gathering): the spell's own cast, its skill-up and the loot it gives, taken
 * like a corpse's (Shared/LootFacts::TakeOpenLoot). Only with its tool (Skinning Knife, Mining
 * Pick: bought as supplies), and with a free bag slot.
 *
 * The leader first (user 2026-11-21): a node or corpse the leader can gather himself is left
 * to him.
 *
 * Same rules as LootRun: out of combat, nobody of the group fighting, not mounted, standing,
 * within SEARCH_YD of the bot and ANCHOR_YD of the anchor, a safe walk. A target it gathered is
 * not tried again. One it gave up on (no safe walk, not reached in GIVE_UP_MS, the cast refused)
 * is tried again after UNREACHABLE_FORGET_MS, or after a fight of the group (the fight may have
 * killed what stood on the walk): user 2026-12-04, a vein given up on once was never mined
 * while the bot stood next to it. A rich ore vein holds several
 * ores and re-arms after each open (LootHandler minSuccessOpens/maxSuccessOpens): the bot mines
 * it again where it stands until it is empty (MAX_OPENS / GIVE_UP_MS cap the run).
 *
 * Map thread of the bot.
 */

#ifndef MANGOS_LIFE_GATHER_RUN_H
#define MANGOS_LIFE_GATHER_RUN_H

#include "Common.h"
#include "ObjectGuid.h"
#include "Life/Errands/ErrandCommon.h"

class Player;

namespace Life
{
    // Why the bot last gave up on a target (dev console u:gather()).
    enum class GatherGiveUp : uint8
    {
        None,
        Unsafe,         // no safe walk to it
        Timeout,        // not reached or not done in GIVE_UP_MS
        CastFailed,     // the gathering cast was refused
    };

    // Per bot (a member of its AI). Plain data.
    struct GatherRunState
    {
        ObjectGuid target;          // a corpse to skin or a node
        uint32 startedMs = 0;
        uint32 nextMoveMs = 0;
        uint32 nextSearchMs = 0;
        uint32 opens = 0;           // times the current node was opened (a rich vein gives several)
        bool casting = false;       // the gathering cast was started
        bool atTarget = false;      // arrived (its moment before the cast began)
        Errands::Beat beat;         // at the target before the cast, after the gathering
        Errands::DoneList done;         // gathered: not tried again
        Errands::DoneList unreachable;  // given up on: UNREACHABLE_FORGET_MS, or until a fight
        GatherGiveUp lastGiveUp = GatherGiveUp::None;
        ObjectGuid lastGiveUpTarget;
        uint32 lastGiveUpMs = 0;
    };

    namespace GatherRun
    {
        constexpr float SEARCH_YD = 30.0f;
        constexpr float ANCHOR_YD = 35.0f;
        constexpr float MAX_PATH_DETOUR = 2.5f;
        constexpr float SKIN_REACH_YD = 3.5f;
        constexpr float APPROACH_YD = 2.0f;     // in front of a node (it may sit in a wall)
        constexpr uint32 SEARCH_MS = 2000;
        constexpr uint32 REPATH_MS = 2000;
        constexpr uint32 GIVE_UP_MS = 20000;
        constexpr size_t DONE_KEEP = 16;
        // One it gave up on is tried again after this (a mob walked off, from elsewhere it may work).
        constexpr uint32 UNREACHABLE_FORGET_MS = 60000;
        // A rich ore vein re-arms and is mined again; a safety cap so a vein that keeps re-arming
        // without emptying (or a mis-set gameobject) cannot hold the bot forever (GIVE_UP_MS also
        // bounds the whole run). The richest classic veins sit well under this.
        constexpr uint32 MAX_OPENS = 12;
        // Arrived: faces it, a moment, the cast; gathered: a moment, then on (Errands::Beat).
        constexpr uint32 ARRIVE_MIN_MS = 400, ARRIVE_MAX_MS = 1000;
        constexpr uint32 AFTER_MIN_MS = 800, AFTER_MAX_MS = 2000;

        // `anchor`: targets near it only (the party leader); null = near the bot.
        // True: the bot walks to a target or gathers this tick.
        bool Update(Player* me, GatherRunState& state, Player const* anchor);
        // Stopped while the group fights: the given-up marks are forgotten (Pick checks the
        // walk again after the fight).
        void Stop(Player* me, GatherRunState& state);
    }
}

#endif
