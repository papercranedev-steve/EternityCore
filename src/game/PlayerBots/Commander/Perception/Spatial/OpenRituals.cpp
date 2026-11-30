#include "Commander/Perception/Spatial/OpenRituals.h"
#include "Commander/Team.h"
#include "TeamBotAI.h"
#include "GameObject.h"
#include "Map.h"
#include "Player.h"
#include "Spell.h"
#include <algorithm>

namespace Commander
{
namespace OpenRituals
{
    bool IsOpen(GameObject* go)
    {
        if (!go || !go->IsInWorld() || go->GetGoType() != GAMEOBJECT_TYPE_SUMMONING_RITUAL || !go->GetOwnerGuid().IsEmpty() ||
            go->GetGoState() == GO_STATE_ACTIVE || go->IsRitualFinished())
            return false;
        GameObjectInfo const* info = go->GetGOInfo();
        return info && info->summoningRitual.spellId && info->summoningRitual.reqParticipants > 1;
    }

    namespace
    {
        // A player of `member`'s team (on its map) channels on `go`.
        bool PlayerChannelsOn(GameObject* go, Player const* member)
        {
            for (Player* other : Team::Members(member))
            {
                if (!other || !other->IsInWorld() || other->GetMap() != go->GetMap() ||
                    (other->AI() && dynamic_cast<TeamBotAI*>(other->AI())))
                    continue;
                Spell const* channel = other->GetCurrentSpell(CURRENT_CHANNELED_SPELL);
                if (channel && channel->m_targets.getGOTargetGuid() == go->GetObjectGuid())
                    return true;
            }
            return false;
        }
    }

    bool ShouldLeave(GameObject* go, Player const* member)
    {
        // (a warlock's portal has an owner: its object is deleted when the ritual ends, which ends the helpers' channel)
        if (!go || !go->IsInWorld() || go->GetGoType() != GAMEOBJECT_TYPE_SUMMONING_RITUAL || !go->GetOwnerGuid().IsEmpty())
            return false;
        // Gone off (a persistent altar keeps the channels), or the player who started it stopped.
        return go->IsRitualFinished() || !PlayerChannelsOn(go, member);
    }

    std::vector<OpenRitual> Of(Player* anchor)
    {
        std::vector<OpenRitual> out;
        if (!anchor || !anchor->IsInWorld())
            return out;
        Map* map = anchor->GetMap();
        for (Player* member : Team::Members(anchor))
        {
            // A player started it (his consent: a bot never starts one).
            if (!member || !member->IsInWorld() || member->GetMap() != map || !member->IsAlive() ||
                (member->AI() && dynamic_cast<TeamBotAI*>(member->AI())))
                continue;
            Spell const* channel = member->GetCurrentSpell(CURRENT_CHANNELED_SPELL);
            if (!channel)
                continue;
            ObjectGuid const goGuid = channel->m_targets.getGOTargetGuid();
            if (goGuid.IsEmpty())
                continue;
            GameObject* go = map->GetGameObject(goGuid);
            if (!IsOpen(go) || !go->HasUniqueUser(member))
                continue;
            if (std::any_of(out.begin(), out.end(), [&](OpenRitual const& r) { return r.object == goGuid; }))
                continue;
            OpenRitual r;
            r.object = goGuid;
            r.entry = go->GetEntry();
            r.starter = member->GetObjectGuid();
            r.need = go->GetGOInfo()->summoningRitual.reqParticipants;
            r.have = go->GetUniqueUseCount();
            r.x = go->GetPositionX();
            r.y = go->GetPositionY();
            r.z = go->GetPositionZ();
            if (r.have < r.need)
                out.push_back(r);
        }
        return out;
    }
}
}
