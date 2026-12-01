#ifndef _PLAYERBOTMGR_H
#define _PLAYERBOTMGR_H

#include "Common.h"
#include "Policies/Singleton.h"
#include "Database/DatabaseEnv.h"
#include "PlayerBotAI.h"
#include "SharedDefines.h"

#include <vector>
#include <memory>
#include <string>

class PlayerBotAI;
class WorldSession;
class Player;
class Quest;
class WorldObject;

enum PlayerBotAutoEquip
{
    PLAYER_BOT_AUTO_EQUIP_STARTING_GEAR = 0,
    PLAYER_BOT_AUTO_EQUIP_RANDOM_GEAR = 1,
    PLAYER_BOT_AUTO_EQUIP_PREMADE_GEAR = 2,
};

enum PlayerBotState
{
    PB_STATE_OFFLINE,
    PB_STATE_LOADING,
    PB_STATE_ONLINE
};

struct PlayerBotEntry
{
    uint64 playerGUID;
    std::string name;
    uint32 accountId;

    uint32 chance;
    uint8 state; //Online, in queue or offline
    bool isChatBot; // bot des joueurs en discussion via le site.
    bool customBot; // Enabled even if PlayerBot system disabled (AutoTesting system for example)
    bool requestRemoval;
    std::unique_ptr<PlayerBotAI> ai;

    PlayerBotEntry(uint64 guid, uint32 account, uint32 chance_): playerGUID(guid), accountId(account), chance(chance_), state(PB_STATE_OFFLINE), isChatBot(false), customBot(false), requestRemoval(false), ai(nullptr)
    {}
    PlayerBotEntry(): playerGUID(0), accountId(0), chance(100.0f), state(PB_STATE_OFFLINE), isChatBot(false), customBot(false), requestRemoval(false), ai(nullptr)
    {}
};

struct PlayerBotStats
{
    /* Stats */
    uint32 onlineCount;
    uint32 loadingCount;
    uint32 totalBots;
    uint32 onlineChat;

    /* Config */
    uint32 confMaxOnline;
    uint32 confMinOnline;
    uint32 confRandomBotsRefresh;
    uint32 confUpdateDiff;

    PlayerBotStats() 
    : onlineCount(0), loadingCount(0), totalBots(0), onlineChat(0),
    confMaxOnline(0), confMinOnline(0), confRandomBotsRefresh(0), confUpdateDiff(0) {}
};


class PlayerBotMgr
{
    public:
        PlayerBotMgr();
        ~PlayerBotMgr();

        void LoadConfig();
        void Load();

        void Update(uint32 diff);
        bool AddOrRemoveBot();

        // Temporary character (never saved). reuseGuid: log in under this guid again (a population
        // roster member keeps one guid per server run); 0 = new guid. Takes ownership of ai, also on failure.
        bool AddBot(PlayerBotAI* ai, uint32 reuseGuid = 0);
        // fakeAccount: log in through a generated account id, so several characters of one account can be bots at once
        bool AddBot(uint32 playerGuid, bool chatBot = false, PlayerBotAI* pAI = nullptr, bool fakeAccount = false);
        bool DeleteBot(std::map<uint64, std::shared_ptr<PlayerBotEntry>>::iterator iter);
        bool DeleteBot(uint32 playerGuid);

        bool AddRandomBot();
        bool DeleteRandomBot();

        void DeleteAll();
        void AddAllBots();

        void OnBotLogout(PlayerBotEntry *e);
        void OnBotLogin(PlayerBotEntry *e);
        void OnPlayerInWorld(Player* pPlayer);
        void AddTempBot(uint32 account, uint32 time);
        void RefreshTempBot(uint32 account);

        bool ForceAccountConnection(WorldSession* sess);
        bool IsPermanentBot(uint32 playerGuid);
        bool IsChatBot(uint32 playerGuid);
        // PlayerBot.AllowSaving, or a recruited companion (always saved, PlayerBots/Companions).
        bool IsSavingAllowed(uint32 playerGuid) const;
        // The guid has a bot entry (online, loading or waiting for removal).
        bool HasBot(uint32 playerGuid) const { return m_bots.find(playerGuid) != m_bots.end(); }

        // A client of `accountId` logs into one of its characters that is in the world as a bot
        // (a companion who joined the account, or the player's own character: companion account
        // doc §3). The bot is logged out first; once it is gone the session's login goes on
        // (WorldSession::StartPlayerLogin), or fails after DEFERRED_LOGIN_TIMEOUT_MS. False: no
        // such bot (the login goes on now). World thread.
        bool DeferLoginWhileBot(uint32 accountId, ObjectGuid guid);

        // Quests for persistent party bots (saved characters). Bots only take quests and make progress,
        // turning in is done by logging in the bot's own account.
        // A real player accepted a quest: nearby bots of the group take it too.
        void OnPlayerAcceptedQuest(Player* pPlayer, Quest const* pQuest);
        // A real player handed a quest in at `pGiver`: nearby bots of the group that finished it
        // hand theirs in at once (before his accept of the next one, which they then follow).
        void OnPlayerRewardedQuest(Player* pPlayer, Quest const* pQuest, WorldObject* pGiver);
        // A real player shared a quest with a bot: accept it like a client would.
        void OnQuestSharedWithBot(Player* pSharer, Player* pBot, Quest const* pQuest);
        // A real player looted a quest drop: nearby bots that still need it get their own copy.
        void OnPlayerLootedQuestItem(Player* pPlayer, uint32 itemId, uint32 count, int32 randomPropertyId, WorldObject const* pSource);

        uint32 GenBotAccountId() { return ++m_maxAccountId; }
        PlayerBotStats& GetStats(){ return m_stats; }
        void Start() { m_confEnableRandomBots = true; }
    protected:
        // How long since last update?
        uint32 m_elapsedTime;
        uint32 m_lastBotsRefresh;
        uint32 m_lastUpdate;
        uint32 m_totalChance;
        uint32 m_maxAccountId;

        std::map<uint64 /*pl guid*/, std::shared_ptr<PlayerBotEntry>> m_bots;
        std::map<uint32 /*account*/, uint32> m_tempBots;
        PlayerBotStats m_stats;

        // DeferLoginWhileBot: logins waiting for their character's bot to leave.
        struct DeferredLogin
        {
            uint32 accountId = 0;
            ObjectGuid guid;
            uint32 waitedMs = 0;
        };
        static constexpr uint32 DEFERRED_LOGIN_TIMEOUT_MS = 30 * 1000;
        std::vector<DeferredLogin> m_deferredLogins;
        void UpdateDeferredLogins(uint32 diff);

        uint32 m_confMinRandomBots;
        uint32 m_confMaxRandomBots;
        uint32 m_confRandomBotsRefresh;
        uint32 m_confUpdateDiff;
        bool m_confAllowSaving;
        bool m_confDebug;
        bool m_confEnableRandomBots;
};

#define sPlayerBotMgr MaNGOS::Singleton<PlayerBotMgr>::Instance()

// Role keywords of the chat commands (.partybot load / setrole / callover): auto, tank, healer,
// dps, meleedps, rangedps; "auto" = ROLE_INVALID (picked from class and talents). False:
// unknown, or not one of the class.
bool ParsePartyBotRole(std::string const& str, uint8 classId, CombatBotRoles& role);
#endif
