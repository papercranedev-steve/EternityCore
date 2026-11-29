#include "Commander/Perception/Forecast/ChainHealForecast.h"
#include "Commander/Perception/Spatial/PackResolver.h"
#include "Commander/Perception/Values/ValueModel.h"
#include "TeamBotAI.h"
#include "HealSpells.h"
#include "Player.h"
#include "Map.h"
#include "SpellEntry.h"
#include <algorithm>

namespace Commander
{
namespace ChainHealForecast
{
    Jumps Of(TeamBotAI const* bot, WorldModel const& world, PartyMemberFacts const& first,
             SpellEntry const* spell, float castSec)
    {
        Jumps out;
        Player* me = bot->me;
        if (!spell || !me)
            return out;

        // The chained heal effect, its targets and its falloff.
        int effect = -1;
        for (uint32 i = 0; i < MAX_SPELL_EFFECTS; ++i)
            if (spell->Effect[i] == SPELL_EFFECT_HEAL && spell->EffectImplicitTargetA[i] == TARGET_UNIT_FRIEND_CHAIN_HEAL)
                effect = int(i);
        if (effect < 0)
            return out;
        uint32 targets = spell->EffectChainTarget[effect];
        float multiplier = spell->DmgMultiplier[effect];
        if (Player* modOwner = me->GetSpellModOwner())
        {
            modOwner->ApplySpellMod(spell->Id, SPELLMOD_JUMP_TARGETS, targets, nullptr, false);
            modOwner->ApplySpellMod(spell->Id, SPELLMOD_EFFECT_PAST_FIRST, multiplier, nullptr, false);
        }
        if (targets <= 1 || multiplier <= 0.0f)
            return out;

        // Who it may jump to: hurt members, players by most missing first, then pets. Health
        // now, not the WorldModel's (refreshed once per brain refresh): a heal that landed since
        // is in it (as PartyHealForecast).
        struct Jumpable
        {
            PartyMemberFacts const* m;
            Unit const* unit;
            float missing;
            float maxHealth;
        };
        std::vector<Jumpable> pool;
        for (PartyMemberFacts const& m : world.party)
        {
            if (!m.alive || m.charmed || m.guid == first.guid)
                continue;
            Unit const* unit = me->GetMap()->GetUnit(m.guid);
            if (!unit || unit->GetHealth() >= unit->GetMaxHealth())
                continue;
            pool.push_back({ &m, unit, float(unit->GetMaxHealth() - unit->GetHealth()), float(unit->GetMaxHealth()) });
        }
        std::stable_sort(pool.begin(), pool.end(), [](Jumpable const& a, Jumpable const& b)
        {
            if (a.m->isPet != b.m->isPet)
                return !a.m->isPet;
            return a.missing > b.missing;
        });

        Position3 prev = first.pos;
        float factor = 1.0f;
        for (uint32 jump = 1; jump < targets; ++jump)
        {
            auto next = std::find_if(pool.begin(), pool.end(), [&prev](Jumpable const& j)
                { return PackResolver::Distance(prev, j.m->pos) <= CHAIN_SPELL_JUMP_RADIUS; });
            if (next == pool.end())
                break;
            Jumpable const j = *next;
            pool.erase(next);
            factor *= multiplier;
            prev = j.m->pos;

            float const heal = HealSpells::Estimate(me, j.unit, spell).direct * factor;
            float const missing = j.missing + Value::TakenDps(world, j.m->guid) * castSec;
            out.heal += heal;
            out.effective += std::max(0.0f, std::min(heal, std::min(j.maxHealth, missing)));
            ++out.count;
        }
        return out;
    }
}
}
