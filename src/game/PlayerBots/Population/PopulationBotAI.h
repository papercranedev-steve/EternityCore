/*
 * World population bot: a temporary character (never saved) that only adds atmosphere.
 * It refuses trades and duels, and group invites unless it is a roster member invited by a real
 * player (then it is recruited as a companion, Companions/CompanionMgr). Phase 1a behaviour is idle (emotes, sitting,
 * turning); city and field behaviours come in phases 1b / 1c.
 *
 * Threads: UpdateAI and OnPacketReceived run on the map thread. Settings come from
 * PopulationMgr atomics; nothing else of the manager is touched here.
 */

#ifndef MANGOS_POPULATION_BOT_AI_H
#define MANGOS_POPULATION_BOT_AI_H

#include "TeamBotAI.h"
#include "Population/PopulationTypes.h"
#include "Life/Errands/LootRun.h"
#include "Life/Errands/Prowl.h"
#include "Life/Errands/Trip/RoadWalk.h"
#include "Population/TownLife.h"
#include "Life/Pastimes/Drill.h"
#include "Life/Pastimes/EmoteReply.h"
#include "Life/Pastimes/Gesture.h"
#include "Life/Pastimes/Notice.h"
#include "Timer.h"
#include <deque>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace Population
{
    // A TeamBotAI: a field bot is a team of one the Commander fights with (Commander/Team.h,
    // unit SpawnRequest::unitId) and hunts for (HuntAssigner). City bots never fight: no team.
    class PopulationBotAI : public TeamBotAI
    {
    public:
        PopulationBotAI(SpawnRequest const& request, std::string name, std::shared_ptr<BotHandle> handle);
        ~PopulationBotAI() override;

        bool OnSessionLoaded(PlayerBotEntry* entry, WorldSession* sess) override;
        void OnPlayerLogin() override;
        void UpdateAI(uint32 const diff) override;
        void OnPacketReceived(WorldPacket const* packet) override;
        // A real player's /wave, /rude ... at him (Life/Pastimes/EmoteReply.h).
        void ReceiveEmote(Player* from, uint32 textEmote) override;

        // No player leads it.
        Player* GetPartyLeader() const override { return nullptr; }
        // A road traveller fights only what attacks it (no HuntAssigner fights); so does someone
        // walking to or from a quest's creatures.
        bool SeeksFights() const override
        {
            return m_request.kind != BotKind::Traveller &&
                   (m_questStep == QuestStep::None || m_questStep == QuestStep::Hunt);
        }
        // Hunting for a quest: its creature first.
        uint32 PreferredPrey() const override
        {
            return m_questStep == QuestStep::Hunt ? m_request.quest.preyEntry : 0;
        }
        QuestStep GetQuestStep() const { return m_questStep; }
        uint32 GetQuestKills() const { return m_questKills; }

        SpawnRequest const& GetRequest() const { return m_request; }
        std::string const& GetBotName() const { return m_name; }
        bool IsInitialized() const { return m_initialized; }

        // Dev review of actions (.popbot emote, addon window /pbemote): clears the previous action,
        // faces the viewer, shows one action and holds still for REVIEW_HOLD_MS (no idle
        // behaviour) so it can be watched. Text emotes are sent as the bot's own /emote, at the viewer.
        enum class ReviewKind : uint8 { OneShot, State, Stand, Text, Sheath };
        static constexpr uint32 REVIEW_HOLD_MS = 5 * 60 * 1000;
        void PlayForReview(ReviewKind kind, uint32 id, Player* viewer);
        void EndReview();

        // The manager could not recruit it (world thread, maps idle): it declines the invite
        // soon and whispers the one who asked why (companion slots doc; TooHigh: above his
        // level, recruiting doc §1).
        enum class DeclineReason : uint8 { NoSlot, Farewell, TooHigh };
        void DeclineRecruit(DeclineReason reason);

        // Talking with a real player (Population/StrangerTalk, map thread). He stops what he
        // does and faces the player a while (TALK_HOLD_MS, or until a fight).
        static constexpr uint32 TALK_HOLD_MS = 30 * IN_MILLISECONDS;
        void HoldForTalk(Player* player);
        // He agreed to join `player`: the manager recruits him on its next update, as a trial
        // partner, or `bonded` as a companion at once (the first one, FirstCompanion).
        void Join(Player* player, bool bonded);
        // A roster member (or stranger): he can join someone; random test bots cannot.
        // (a start area's instructor stays with his recruits)
        bool CanJoin() const
        {
            return m_request.rosterId != 0 && m_request.kind != BotKind::Test && m_request.role != CityRole::Instructor;
        }
        // His answer to one player asking him to join, rolled once while he is online.
        enum class JoinAnswer : uint8 { Unasked, Yes, No };
        JoinAnswer& AnswerTo(uint32 playerGuid) { return m_joinAnswers[playerGuid]; }
        std::vector<std::string> const& Tags() const { return m_request.tags; }

        // BotKind::Herald (the player's first companion): the player he came for, and his answer
        // on the offer page (StrangerTalk first:yes / first:no).
        bool IsHeraldFor(Player const* player) const;
        void HeraldAnswer(Player* player, bool yes);

        // Field bots: fights before it moves on (logs out out of sight).
        static constexpr uint32 FIELD_FIGHTS_MIN = 5;
        static constexpr uint32 FIELD_FIGHTS_MAX = 15;
        // Nothing to hunt for this long: moves on.
        static constexpr uint32 FIELD_IDLE_LEAVE_MS = 60 * 1000;
        // Nothing to hunt for this long: goes looking (Life/Errands/Prowl.h), around its spawn
        // spot within FIELD_WANDER_YD (a quest's area when acting one out).
        static constexpr uint32 PROWL_AFTER_MS = 4 * IN_MILLISECONDS;
        static constexpr float FIELD_WANDER_YD = 40.0f;
        static constexpr float QUEST_WANDER_MIN_YD = 20.0f;
        // Travellers on foot who run (the others walk).
        static constexpr uint32 TRAVELLER_RUN_PCT = 90;
        // Mount casts failing in a row (indoors, ...) before it goes on foot.
        static constexpr uint32 MOUNT_TRIES = 3;
        // Two travellers together: the follower keeps this close at his side while the leader
        // is within PARTY_KEEP_YD (farther: the follower goes on along the road alone).
        static constexpr float PAIR_FOLLOW_YD = 2.0f;
        static constexpr float PARTY_KEEP_YD = 60.0f;
        // Acting out a quest: hunting this long at most, by the giver this long.
        static constexpr uint32 HUNT_GIVE_UP_MS = 12 * 60 * IN_MILLISECONDS;
        static constexpr uint32 AT_GIVER_MIN_MS = 8 * IN_MILLISECONDS;
        static constexpr uint32 AT_GIVER_MAX_MS = 20 * IN_MILLISECONDS;

    private:
        // Field bot tick: the Commander's body steps (TeamBotAI) around its own life: looting
        // after a fight (Life/Errands/LootRun.h), counting fights, moving on.
        // Travellers too (BotKind::Traveller): instead of hunting, walking the road (UpdateRoad).
        void UpdateField(uint32 diff);
        void InitializeField();
        // Traveller out of combat: on its mount again, along the road; at its end done.
        void UpdateRoad();
        // Field bot acting out a quest (SpawnRequest::quest): the steps, the kills of its
        // creature, the walks between giver and area.
        void BeginQuestStep(QuestStep step, float from);
        void CountQuestKills(bool inCombat);
        void AdvanceQuest();
        void UpdateQuestWalk();
        // The Commander's hunt has found nothing for PROWL_AFTER_MS: it goes looking (true: it
        // walks this tick). HuntIdle: nothing found that long.
        bool HuntIdle() const;
        bool UpdateProwl();
        // From where it stands along the quest's way from `from` (yards from the giver), to the
        // area or back to the giver.
        std::vector<Commander::Roads::RoadPoint> QuestLine(bool towardsArea, float from) const;
        void Initialize();
        void EquipForTier();
        void HideFromNearbyPlayers();
        void UpdateSocial(uint32 diff);
        void UpdateIdle();
        void UpdateCrafter();
        // A start area's drill ground (DrillGround.h). A recruit (CityRole::Newcomer) keeps his
        // place in the ranks facing the instructor: a word or a nod now and then, a look at a
        // player walking by (Life/Pastimes/Notice), sometimes asking him to be taken along
        // (AskToComeAlong, his side only). The instructor (CityRole::Instructor) talks to them
        // (Life/Pastimes/Drill, lines of his race).
        void UpdateRecruit();
        bool AskToComeAlong(Player* him);
        void UpdateInstructor();
        // Standing (up again) at the spot; false in a fight or walking.
        bool KeepToSpot();
        // Facing its face point again after looking at someone (more than FACE_AGAIN_RAD away).
        void FaceSpotAgain();
        // Standers, movers and sitters of a city or town live their day there (TownLife.h).
        bool LivesTownLife() const;
        void SetupProfession();
        void PickRecipe();
        void ClearCraftedItems();
        void MoveTo(float x, float y, float z);
        bool ReachedTarget() const;
        void FacePoint(float x, float y);
        void DeclineInviteNow();
        void Whisper(Player* to, std::string const& line);
        // Walk in from the entrance (logged in out of sight) / out to the leave spot.
        void UpdateEntering();
        void BeginLeaving();
        void UpdateLeaving();
        void ArriveAtSpot();
        void LogOut();

        SpawnRequest m_request;
        std::string m_name;
        std::shared_ptr<BotHandle> m_handle;

        // (m_updateTimer comes from TeamBotAI: the population interval in town, the
        // Commander's bot interval in the field.)
        uint32 m_nextIdleAtMs = 0;      // WorldTimer::getMSTime()
        uint32 m_reviewUntilMs = 0;     // != 0: held still for a review (PlayForReview)

        // Field
        ObjectGuid m_teamGuid;          // joined Commander::Team unit with this guid
        Life::LootRunState m_lootRun;
        Life::ProwlState m_prowl;
        bool m_wasInCombat = false;
        uint32 m_fights = 0;
        uint32 m_fightsToLeave = 0;

        // Traveller
        Life::Trip::RoadWalkState m_road;
        uint32 m_mountSpell = 0;        // rides this (0: on foot)
        uint32 m_mountTries = 0;        // failed mount casts in a row (indoors, ...): on foot after a few
        bool m_roadDone = false;

        // Quest (field bot; walks use m_road)
        QuestStep m_questStep = QuestStep::None;
        uint32 m_questStepSinceMs = 0;
        uint32 m_questKills = 0;
        uint32 m_questDoneAtMs = 0;         // AtGiver: handed in at
        std::vector<ObjectGuid> m_preyFought;

        // Coming in from out of sight, living at the spot, going out of sight to log out.
        enum class Phase : uint8 { Entering, Living, Leaving, Gone };
        Phase m_phase = Phase::Living;
        uint32 m_walkRetries = 0;
        static constexpr uint32 LEAVE_WALK_RETRIES = 4;
        // m_initialized comes from CombatBotBaseAI.

        // Movement target of the current MovePoint (walking in or out).
        float m_targetX = 0.0f, m_targetY = 0.0f, m_targetZ = 0.0f;
        uint32 m_moveDeadlineMs = 0;
        float m_homeX = 0.0f, m_homeY = 0.0f, m_homeZ = 0.0f;   // the spawn spot

        TownLife m_townLife;

        // Drill ground: the recruit's looks at passers-by, the instructor's talk.
        static constexpr uint32 RECRUIT_IDLE_MIN_MS = 20 * IN_MILLISECONDS, RECRUIT_IDLE_MAX_MS = 60 * IN_MILLISECONDS;
        // Of his greetings (Notice: a share of the recruits, one greeting per player at a time):
        // asking to come along, else a wave or a bow.
        static constexpr uint32 RECRUIT_ASK_PCT = 60;
        static constexpr float FACE_AGAIN_RAD = 0.2f;
        Life::Pastimes::NoticeState m_notice;
        bool m_noticeInit = false;
        Life::Pastimes::DrillState m_drill;

        // Crafter: casts a real recipe in batches (reagents are added, products thrown away).
        uint32 m_professionSkill = 0;
        uint32 m_recipeSpell = 0;
        uint32 m_batchLeft = 0;
        uint32 m_craftRestUntilMs = 0;
        uint32 m_craftFailures = 0;

        // Pending refusals (ms countdowns, 0 = none).
        uint32 m_declineInviteInMs = 0;
        // The i18n key of what he says with the decline, always (DeclineRecruit); empty: the usual
        // chance of a "no thanks". Said in the reader's language (DeclineLine).
        std::string m_declineKey;
        std::string DeclineLine(Player* reader, std::string const& key = std::string()) const;
        // Who the decline line goes to when no invite is pending (he asked in the talk window).
        ObjectGuid m_declineTo;
        // A real player invited him: once the invite is declined, he asks why (StrangerTalk).
        ObjectGuid m_invitedBy;
        uint32 m_cancelTradeInMs = 0;

        // Talk (HoldForTalk): WorldTimer ms the hold ends, 0 = none.
        uint32 m_talkHoldUntilMs = 0;
        bool UpdateTalkHold();
        std::unordered_map<uint32, JoinAnswer> m_joinAnswers;

        // Herald: runs to the player, says why, offers to join (recruiting doc §3).
        enum class HeraldStep : uint8 { Approach, Speak, Waiting, Joined, Leaving };
        static constexpr uint32 HERALD_APPROACH_MS = 3 * 60 * 1000;    // gives up reaching him after this
        static constexpr float HERALD_TALK_YD = 4.0f;
        static constexpr uint32 HERALD_LINE_GAP_MS = 4000;
        static constexpr uint32 HERALD_ANSWER_MS = 90 * 1000;
        HeraldStep m_heraldStep = HeraldStep::Approach;
        uint32 m_heraldLine = 0;            // next line to say (Speak)
        uint32 m_heraldNextMs = 0;          // WorldTimer ms of the next line / move / give up
        uint32 m_heraldDeadlineMs = 0;
        void UpdateHerald();
        void HeraldLeave();

        // == Real players around him (Population/PopulationBotPlayers.cpp; user 2026-11-22) ==
        // Answers to emotes at him. True: it dances along (keep still). `canStand`: it may.
        bool UpdateEmoteReply(bool canStand);
        // Field bots and travellers, out of combat. A dead player of its faction within
        // RAISE_SEE_YD: a bot with a resurrection walks over and raises him (one bot per death:
        // a claim shared by all), the others mourn him once. True: walking there or casting.
        bool UpdateRaiseStranger();
        // A passing real player of its faction without its buff (Arcane Intellect, Fortitude,
        // Mark of the Wild, a blessing): it gives it (once per player per BUFFED_AGAIN_MS; the
        // next bot's buff for him waits BUFF_GAP_MS). At a human pace (user 2026-11-28: casting
        // the moment he came in range and walking on the moment it landed looked like a
        // machine): it stops and turns to him, casts after a moment (BUFF_NOTICE_MIN_MS..MAX),
        // stays a while (BUFF_LINGER_MIN_MS..MAX; its line once typed), then walks on.
        // True: it stands for the buff (its walks ended, they start again afterwards).
        bool UpdatePassingBuff();
        bool ContinuePassingBuff(uint32 now);
        void DropPassingBuff();
        // The hunt or the prowl left a creature to a player who was about to fight it: a nod,
        // a bow, or "after you" (once per YIELD_REACT_GAP_MS).
        void UpdateYield();
        // A gesture at a player (after a buff, a yield, sorry) once he looks at it (Life/Pastimes/
        // Gesture). True: it stands for it (its walks ended, they start again afterwards).
        bool UpdateGesture(bool inCombat);
        // In a fight on a creature it hit first, a player hit it too (he gets nothing): it
        // says sorry after the fight.
        void WatchSharedPrey();
        void ApologizeForPrey();
        // A line to him in a moment (LINE_DELAY_MIN_MS..MAX: typed, not the same instant it
        // happened; user 2026-11-28). One at a time (a new one replaces it).
        void SayLater(Player* to, char const* key, uint32 now);
        void UpdatePendingLine();

        static constexpr float RAISE_SEE_YD = 35.0f;
        static constexpr float RAISE_CAST_YD = 25.0f;
        static constexpr float MOURN_YD = 20.0f;
        static constexpr uint32 MOURN_PCT = 50;
        static constexpr uint32 RAISE_GIVE_UP_MS = 30 * IN_MILLISECONDS;
        static constexpr uint32 RAISE_CHECK_MS = 2000;
        static constexpr uint32 RAISE_SAY_PCT = 50;
        // Seeing the body before it goes; at it before the cast (both this long).
        static constexpr uint32 RAISE_BEAT_MIN_MS = 500, RAISE_BEAT_MAX_MS = 1200;
        // By him after the cast (its line then), for his answer.
        static constexpr uint32 RAISE_LINGER_MIN_MS = 2000, RAISE_LINGER_MAX_MS = 3500;
        static constexpr uint32 LINE_DELAY_MIN_MS = 1000, LINE_DELAY_MAX_MS = 2000;
        // A fight over: a moment before the next thing (the quest's way back, the mount, the prowl).
        static constexpr uint32 AFTER_FIGHT_MIN_MS = 1000, AFTER_FIGHT_MAX_MS = 2500;
        static constexpr float BUFF_YD = 25.0f;
        static constexpr uint32 BUFF_CHECK_MS = 3000;
        static constexpr uint32 BUFFED_AGAIN_MS = 20 * MINUTE * IN_MILLISECONDS;
        static constexpr uint32 BUFF_GAP_MS = 45 * IN_MILLISECONDS;
        static constexpr uint32 BUFF_MIN_MANA_PCT = 50;
        static constexpr uint32 BUFF_SAY_PCT = 20;
        // After the buff, a gesture at him (a wave, a blown kiss, a smile, a salute, a bow ...).
        static constexpr uint32 BUFF_EMOTE_PCT = 70;
        // Seeing him, targeting him: then the cast.
        static constexpr uint32 BUFF_NOTICE_MIN_MS = 700, BUFF_NOTICE_MAX_MS = 1800;
        // A noticed buff not cast by then (it sat down, a loot run came first): given up.
        static constexpr uint32 BUFF_NOTICE_STALE_MS = 4000;
        // Standing after the cast, looking at him; the line comes while it stands.
        static constexpr uint32 BUFF_LINGER_MIN_MS = 2000, BUFF_LINGER_MAX_MS = 4000;
        static constexpr uint32 BUFF_SAY_MIN_MS = 900, BUFF_SAY_MAX_MS = 1800;
        static constexpr uint32 YIELD_REACT_GAP_MS = 60 * IN_MILLISECONDS;
        static constexpr uint32 YIELD_SAY_PCT = 35;
        static constexpr float REACT_YD = 40.0f;
        static constexpr uint32 APOLOGY_GAP_MS = 3 * MINUTE * IN_MILLISECONDS;
        static constexpr uint32 APOLOGY_EMOTE_PCT = 60;

        Life::Pastimes::EmoteReplyState m_emoteReply;
        bool m_emoteReplyInit = false;
        ObjectGuid m_raising;               // walking to raise him
        uint32 m_raiseDeadlineMs = 0;
        bool m_raiseArrived = false;        // by him (its moment before the cast began)
        uint32 m_raiseActAtMs = 0;          // the walk (just saw him) / the cast (arrived) then
        ObjectGuid m_raised;                // cast at him: lingering
        uint32 m_raiseLingerUntilMs = 0;
        bool m_raiseSay = false;
        struct PendingLine
        {
            ObjectGuid to;                  // empty: none
            char const* key = nullptr;
            uint32 atMs = 0;
        } m_pendingLine;
        uint32 m_afterFightUntilMs = 0;     // a fight just over: standing until then
        uint32 m_nextRaiseCheckMs = 0;
        std::deque<std::pair<ObjectGuid, uint32>> m_mourned;    // dead players it mourned, when
        uint32 m_nextBuffCheckMs = 0;
        std::deque<std::pair<ObjectGuid, uint32>> m_buffed;     // players it buffed, when
        struct PassingBuffState
        {
            ObjectGuid to;                  // empty: none
            SpellEntry const* spell = nullptr;
            uint32 castAtMs = 0;            // != 0: noticed him, the cast then
            uint32 lingerUntilMs = 0;       // != 0: cast, standing until then
            uint32 sayAtMs = 0;             // != 0: its line then
        } m_passingBuff;
        Life::Pastimes::GestureState m_gesture;  // at a player, once he looks
        uint32 m_huntYieldSeenMs = 0;       // HuntPlan::yieldedAtMs reacted to
        uint32 m_prowlYieldSeenMs = 0;      // ProwlState::yieldedAtMs reacted to
        uint32 m_nextYieldReactMs = 0;
        ObjectGuid m_sharedPreyWith;        // a player who hit the creature it tapped
        uint32 m_nextApologyMs = 0;
    };
}

#endif
