#include "Shared/XpCatchUp.h"
#include "Player.h"
#include "Group.h"
#include "Config/Config.h"
#include <algorithm>
#include <atomic>

namespace BotShared
{
    namespace XpCatchUp
    {
        namespace
        {
            std::atomic<bool> g_enabled{ true };
            std::atomic<float> g_targetGap{ 1.0f };
            std::atomic<float> g_slope{ 0.6f };
            std::atomic<float> g_maxRate{ 3.0f };
            std::atomic<float> g_maxShareOfLevel{ 0.03f };

            // Level with the XP bar as a fraction.
            float LevelWithBar(Player const* player)
            {
                uint32 const next = player->GetUInt32Value(PLAYER_NEXT_LEVEL_XP);
                float const bar = next ? float(player->GetUInt32Value(PLAYER_XP)) / float(next) : 0.0f;
                return float(player->GetLevel()) + std::min(bar, 0.999f);
            }

            // The highest-level real player of `bot`'s group on its map; null: none.
            Player const* RealPlayerAhead(Player* bot)
            {
                Group* group = bot->GetGroup();
                if (!group)
                    return nullptr;
                Player const* best = nullptr;
                for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
                {
                    Player const* member = itr->getSource();
                    if (!member || member == bot || !member->IsInWorld() || member->IsBot() ||
                        !member->IsInMap(bot))
                        continue;
                    if (!best || LevelWithBar(member) > LevelWithBar(best))
                        best = member;
                }
                return best;
            }
        }

        void LoadConfig()
        {
            g_enabled.store(sConfig.GetBoolDefault("PartyBot.XpCatchUp.Enable", true));
            g_targetGap.store(std::max(0.0f, sConfig.GetFloatDefault("PartyBot.XpCatchUp.TargetGap", 1.0f)));
            g_slope.store(std::max(0.0f, sConfig.GetFloatDefault("PartyBot.XpCatchUp.Slope", 0.6f)));
            g_maxRate.store(std::max(1.0f, sConfig.GetFloatDefault("PartyBot.XpCatchUp.MaxRate", 3.0f)));
            g_maxShareOfLevel.store(std::max(0.0f, sConfig.GetFloatDefault("PartyBot.XpCatchUp.MaxShareOfLevel", 0.03f)));
        }

        float Rate(float d)
        {
            float const over = std::max(0.0f, d - g_targetGap.load());
            return std::min(g_maxRate.load(), 1.0f + g_slope.load() * over);
        }

        uint32 Adjust(Player* player, uint32 xp)
        {
            if (!g_enabled.load() || !xp || !player || !player->IsBot())
                return xp;
            Player const* ahead = RealPlayerAhead(player);
            if (!ahead)
                return xp;

            float const rate = Rate(LevelWithBar(ahead) - LevelWithBar(player));
            if (rate <= 1.0f)
                return xp;

            float bonus = float(xp) * (rate - 1.0f);
            float const cap = float(player->GetUInt32Value(PLAYER_NEXT_LEVEL_XP)) * g_maxShareOfLevel.load();
            bonus = std::min(bonus, cap);
            return xp + uint32(bonus);
        }
    }
}
