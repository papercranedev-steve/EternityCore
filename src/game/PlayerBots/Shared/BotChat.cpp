#include "Shared/BotChat.h"
#include "Chat.h"
#include "Group.h"
#include "Map.h"
#include "Player.h"
#include "World.h"
#include "WorldPacket.h"
#include "WorldSession.h"
#include "Packets/Misc.h"
#include <algorithm>
#include <memory>

namespace BotShared
{
namespace BotChat
{
    bool SayToParty(Player* speaker, std::string const& text)
    {
        Group* group = speaker ? speaker->GetGroup() : nullptr;
        if (!group || text.empty())
            return false;
        WorldPacket data;
        ChatHandler::BuildChatPacket(data, CHAT_MSG_PARTY, text.c_str(), LANG_UNIVERSAL, CHAT_TAG_NONE,
            speaker->GetObjectGuid(), speaker->GetName());
        group->BroadcastPacket(&data, false, group->GetMemberGroup(speaker->GetObjectGuid()));
        return true;
    }

    bool Say(Player* speaker, std::string const& text)
    {
        if (!speaker || text.empty())
            return false;
        speaker->Say(text.c_str(), LANG_UNIVERSAL);
        return true;
    }

    bool SayToEach(Player* speaker, std::function<std::string(I18n::Lang)> const& textFor, Voice voice)
    {
        ChatMsg const type = voice == Voice::Npc ? CHAT_MSG_MONSTER_SAY : CHAT_MSG_SAY;
        if (!speaker || !speaker->IsInWorld())
            return false;
        // (the range of Player::Say)
        float const range = std::min(sWorld.getConfig(CONFIG_FLOAT_LISTEN_RANGE_SAY), speaker->GetYellRange());
        std::string lines[I18n::COUNT];
        bool picked[I18n::COUNT] = {};
        bool heard = false;
        for (auto const& ref : speaker->GetMap()->GetPlayers())
        {
            Player* p = ref.getSource();
            if (!p || p->IsBot() || !p->GetSession() || !p->IsInWorld() || !speaker->IsWithinDist(p, range))
                continue;
            I18n::Lang const lang = I18n::Of(p);
            uint8 const i = uint8(lang);
            if (!picked[i])
            {
                lines[i] = textFor(lang);
                picked[i] = true;
            }
            if (lines[i].empty())
                continue;
            WorldPacket data;
            ChatHandler::BuildChatPacket(data, type, lines[i].c_str(), LANG_UNIVERSAL, CHAT_TAG_NONE,
                speaker->GetObjectGuid(), speaker->GetName());
            p->GetSession()->SendPacket(&data);
            heard = true;
        }
        return heard;
    }

    bool WhisperTo(Player* from, Player* to, std::string const& text)
    {
        if (!from || !to || !to->GetSession() || text.empty())
            return false;
        WorldPacket data;
        ChatHandler::BuildChatPacket(data, CHAT_MSG_WHISPER, text.c_str(), LANG_UNIVERSAL, CHAT_TAG_NONE,
            from->GetObjectGuid(), from->GetName());
        to->GetSession()->SendPacket(&data);
        return true;
    }

    void TextEmote(Player* from, uint32 textEmote, Unit const* target)
    {
        if (!from || !from->GetSession())
            return;
        // Through the bot's own session, as the client sends it (HandleTextEmoteOpcode).
        auto packet = std::make_unique<WorldPackets::Misc::TextEmote>();
        packet->textEmote = textEmote;
        packet->emoteNum = 0;
        if (target && target != from)
            packet->guid = target->GetObjectGuid();
        from->GetSession()->QueuePacket(std::move(packet));
    }

    void SystemTo(Player* to, std::string const& text)
    {
        if (!to || !to->GetSession())
            return;
        ChatHandler(to).SendSysMessage(text.c_str());
    }
}
}
