/*
 * Shared bot hands (PlayerBots/Shared): a bot talking to players. Party chat as a player types
 * /p, /say, whispers, text emotes (/wave), and system lines to one player (the PB...; lines the
 * PartyBot addon reads).
 * Any thread that may send to a session (map threads, world thread).
 */

#ifndef MANGOS_BOTSHARED_BOT_CHAT_H
#define MANGOS_BOTSHARED_BOT_CHAT_H

#include "Common.h"
#include "Shared/I18n.h"
#include <functional>
#include <string>

class Player;
class Unit;

namespace BotShared
{
    namespace BotChat
    {
        // `speaker` says `text` in party chat (raid: its subgroup). False when it has no group.
        bool SayToParty(Player* speaker, std::string const& text);

        // `speaker` says `text` aloud (white /say: everyone in say range). False on empty text.
        bool Say(Player* speaker, std::string const& text);

        // How a line said aloud shows in the chat frame: white as a player's /say, or yellow
        // "<name> says:" as an NPC's (a bot standing in for an NPC, e.g. the drill instructor).
        enum class Voice : uint8 { Player, Npc };

        // `speaker` says a line aloud to everyone in say range, each human in his own language:
        // `textFor` gives the line per language (called once per language heard; empty: not
        // sent). True when somebody heard it.
        bool SayToEach(Player* speaker, std::function<std::string(I18n::Lang)> const& textFor,
                       Voice voice = Voice::Player);

        // A system message to `to` only.
        void SystemTo(Player* to, std::string const& text);

        // `from` whispers `text` to `to` (as /w; only `to` sees it). False without a session.
        bool WhisperTo(Player* from, Player* to, std::string const& text);

        // `from` does a text emote (TEXTEMOTE_*, as a player types /wave), at `target` if given:
        // its animation plays and every client in range prints the line in its own language.
        void TextEmote(Player* from, uint32 textEmote, Unit const* target = nullptr);
    }
}

#endif
