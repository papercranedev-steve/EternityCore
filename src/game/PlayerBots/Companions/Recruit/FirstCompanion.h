/*
 * Companion recruiting: the player's first companion is a gift (design
 * .kiro/docs/2026-11-21-companion-recruiting.md §3, workspace root). When a new player (level up
 * to GIFT_MAX_LEVEL, never had a companion, never offered one) takes a quest, someone of his race who
 * can do what he cannot (heals for a fighter, a warrior for a healer) runs up to him, says why
 * and asks to join (Population BotKind::Herald, StrangerTalk). Yes: a companion at once, no
 * trial. Offered once per character, whatever he answers. He may also pick one of the start
 * area's newcomers himself (MayChoose). Either way the first companion takes the quests the
 * player already has (OnJoins).
 */

#ifndef MANGOS_COMPANIONS_RECRUIT_FIRST_COMPANION_H
#define MANGOS_COMPANIONS_RECRUIT_FIRST_COMPANION_H

#include "Common.h"

class Player;
class Object;
class Quest;

namespace Companions
{
namespace FirstCompanion
{
    uint32 constexpr GIFT_MAX_LEVEL = 5;

    // QuestEvents (the player's map thread): remembered for Update.
    void OnQuestAccepted(Player* player, Quest const* quest, Object* giver);
    // CompanionMgr::Update (world thread): the herald of each new player who took a quest.
    void Update();
    // The class he comes as for `player` (0: none fits his race).
    uint8 ClassFor(Player const* player);

    // A start area newcomer `player` asks along (Population CityRole::Newcomer, user 2026-11-30)
    // is his first companion at once, like the herald: a real player up to GIFT_MAX_LEVEL who
    // has no companion yet. Also after turning the herald down. Any thread.
    bool MayChoose(Player const* player);
    // CompanionMgr::Recruit (world thread, before the bot is saved): `bot` is the first companion
    // of `player`. He takes the quests the player took before he came (the start area NPC's,
    // user 2026-11-30: no walking him back to the giver), and no herald comes any more.
    void OnJoins(Player* bot, Player* player);
}
}

#endif
