/*
 * Ambassador Flamelash boss module (header comment: script, eyes, duties, limits).
 */

#include "Commander/Encounters/BlackrockDepthsFlamelash.h"
#include "Commander/Encounters/EncounterHelpers.h"
#include "Commander/Perception/Spatial/PackResolver.h"
#include "Commander/Perception/Values/ValueModel.h"
#include "TeamBotAI.h"
#include "Creature.h"
#include "Map.h"
#include "Player.h"
#include <algorithm>
#include <list>

namespace Commander
{
    bool BlackrockDepthsFlamelash::Matches(WorldModel const& world, uint32 mapId) const
    {
        return mapId == MAP_ID && EncounterHelpers::HasEnemyEntry(world, NPC_FLAMELASH);
    }

    void BlackrockDepthsFlamelash::OnReset()
    {
        *this = BlackrockDepthsFlamelash();
    }

    void BlackrockDepthsFlamelash::Refresh(TeamBotAI* bot, WorldModel const& world)
    {
        EnemyFacts const* boss = EncounterHelpers::FindEnemyByEntry(world, NPC_FLAMELASH);
        m_boss = boss ? boss->guid : ObjectGuid();
        m_spirits.clear();
        if (!boss || !bot || !bot->me->IsInWorld())
            return;
        Creature* flamelash = bot->me->GetMap()->GetCreature(m_boss);
        if (!flamelash)
            return;
        std::list<Creature*> spirits;
        flamelash->GetCreatureListWithEntryInGrid(spirits, NPC_BURNING_SPIRIT, SPIRIT_SEARCH_YD);
        for (Creature* c : spirits)
            if (c->IsAlive())
                m_spirits.push_back(c->GetObjectGuid());

        if (!m_spirits.empty() && !m_spiritsNoted)
        {
            m_spiritsNoted = true;
            Note("Flamelash: Burning Spirits run to him from the runes, each one he takes makes him hit harder. "
                 "Damage dealers kill them on the way, the tank stays on him.");
            Say(EncounterHelpers::Line("voice.boss.flamelash.spirits", VoiceTier::Urgent));
        }
    }

    void BlackrockDepthsFlamelash::ListEnemies(TeamBotAI* bot, WorldModel const& /*world*/, std::vector<Creature*>& out) const
    {
        if (!bot || !bot->me->IsInWorld())
            return;
        Map* map = bot->me->GetMap();
        for (ObjectGuid const& guid : m_spirits)
            if (Creature* c = map->GetCreature(guid))
                out.push_back(c);
    }

    void BlackrockDepthsFlamelash::OfferDuties(WorldModel const& world, TeamPlan const& /*plan*/,
                                               std::vector<DutyNeed>& needs) const
    {
        EnemyFacts const* boss = world.FindEnemy(m_boss);
        if (!boss)
            return;

        // What one more stack costs: his extra damage on whoever he hits, for the rest of the fight.
        float const swingSec = boss->meleeDps > 0.0f ? boss->meleeHit / boss->meleeDps : 2.0f;
        float const fightSec = std::max(MIN_FIGHT_SEC, float(boss->health) / std::max(1.0f, Value::DealtDps(world)));
        float const points = Value::Points(world, STACK_DAMAGE / std::max(0.5f, swingSec) * fightSec);

        // The spirit closest to him first; never the one he hits (the tank stays on him). Only
        // who reaches it from where it stands (header "Duties"): it runs to him, nobody walks
        // to its rune.
        ObjectGuid const holder = boss->victim;
        for (EnemyFacts const& e : world.targeted)
        {
            if (!e.listed || e.entry != NPC_BURNING_SPIRIT || !e.health)
                continue;
            auto const who = [&e, holder](PartyMemberFacts const& m)
            {
                if (m.guid == holder)
                    return false;
                if (m.role == ROLE_MELEE_DPS)
                    return true;    // (AddKillNeed: within MELEE_INTERCEPT_RANGE)
                return EncounterHelpers::QuickRanged(m) && m.attackRangeYd > 0.0f &&
                       PackResolver::Distance(m.pos, e.pos) - e.boundingRadius <= m.attackRangeYd;
            };
            EncounterHelpers::AddKillNeed(world, e, points, "flamelash: burning spirit on its way to him",
                                          boss->pos, who, needs);
        }
    }
}
