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
            go->GetGoState() == GO_STATE_ACTIVE)
            return false;
        GameObjectInfo const* info = go->GetGOInfo();
        return info && info->summoningRitual.spellId && info->summoningRitual.reqParticipants > 1;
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
