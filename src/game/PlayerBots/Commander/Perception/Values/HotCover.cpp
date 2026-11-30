#include "Commander/Perception/Values/HotCover.h"
#include "Unit.h"
#include "SpellAuras.h"
#include <algorithm>

namespace Commander
{
namespace HotCover
{
    std::vector<PartyHot> On(Unit const* unit)
    {
        std::vector<PartyHot> hots;
        if (!unit)
            return hots;
        for (Aura const* aura : unit->GetAurasByType(SPELL_AURA_PERIODIC_HEAL))
        {
            if (aura->GetModifier()->periodictime <= 0 || aura->GetAuraDuration() <= 0)
                continue;
            PartyHot h;
            h.caster = aura->GetCasterGuid();
            h.spellId = aura->GetId();
            h.perTick = std::max(0.0f, float(aura->GetModifier()->m_amount));
            h.periodMs = uint32(aura->GetModifier()->periodictime);
            h.nextTickMs = uint32(std::max(0, aura->GetAuraPeriodicTimer()));
            h.remainingMs = uint32(aura->GetAuraDuration());
            hots.push_back(h);
        }
        return hots;
    }

    float Surplus(std::vector<PartyHot> const& hots, float takenDps)
    {
        float left = 0.0f;
        uint32 longestMs = 0;
        for (PartyHot const& h : hots)
        {
            left += h.perTick * float(h.TicksLeft());
            longestMs = std::max(longestMs, h.remainingMs);
        }
        if (left <= 0.0f)
            return 0.0f;
        return std::max(0.0f, left - takenDps * float(longestMs) / 1000.0f);
    }
}
}
