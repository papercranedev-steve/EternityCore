#include "Shared/CastTimes.h"
#include "Player.h"
#include "SpellEntry.h"
#include "Unit.h"
#include <algorithm>

namespace BotShared
{
namespace CastTimes
{
    uint32 Ms(Unit const* caster, SpellEntry const* spell)
    {
        if (!spell)
            return 0;
        int32 castMs = int32(spell->GetCastTime(caster));
        if (!caster || castMs <= 0)
            return uint32(std::max(0, castMs));
        // The rest of SpellEntry::GetCastTime with a Spell object (its ranged slot 500 ms is in
        // already and comes after the mods): the caster's spell mods, then its cast speed.
        int32 const rangedSlotMs = (spell->Attributes & SPELL_ATTR_USES_RANGED_SLOT) ? 500 : 0;
        castMs -= rangedSlotMs;
        if (castMs > 0)
            if (Player* modOwner = caster->GetSpellModOwner())
                modOwner->ApplySpellMod(spell->Id, SPELLMOD_CASTING_TIME, castMs, nullptr, false);
        if (!(spell->Attributes & (SPELL_ATTR_IS_ABILITY | SPELL_ATTR_IS_TRADESKILL)))
        {
#if SUPPORTED_CLIENT_BUILD > CLIENT_BUILD_1_11_2
            castMs = int32(castMs * caster->GetFloatValue(UNIT_MOD_CAST_SPEED));
#else
            castMs = int32(castMs * (1.0f + caster->GetInt32Value(UNIT_MOD_CAST_SPEED) / 100.0f));
#endif
        }
        else if (spell->IsRangedSpell())
            castMs = int32(castMs * caster->m_modAttackSpeedPct[RANGED_ATTACK]);
        castMs += rangedSlotMs;
        return uint32(std::max(0, castMs));
    }

    float Sec(Unit const* caster, SpellEntry const* spell)
    {
        return float(Ms(caster, spell)) / 1000.0f;
    }
}
}
