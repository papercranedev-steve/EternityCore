#include "Commander/Perception/Profiles/SpellTags.h"
#include "SpellEntry.h"
#include "DBCStores.h"
#include "ObjectDefines.h"
#include "SpellMgr.h"
#include <algorithm>
#include <cmath>

namespace Commander
{
namespace SpellTags
{
    namespace
    {
        bool IsAuraEffect(uint32 effect)
        {
            return effect == SPELL_EFFECT_APPLY_AURA || effect == SPELL_EFFECT_PERSISTENT_AREA_AURA ||
                   effect == SPELL_EFFECT_APPLY_AREA_AURA_PARTY;
        }

        bool IsControlAura(uint32 aura)
        {
            switch (aura)
            {
                case SPELL_AURA_MOD_FEAR:
                case SPELL_AURA_MOD_CONFUSE:
                case SPELL_AURA_MOD_CHARM:
                case SPELL_AURA_MOD_POSSESS:
                case SPELL_AURA_MOD_STUN:
                case SPELL_AURA_MOD_SILENCE:
                case SPELL_AURA_MOD_PACIFY_SILENCE:
                    return true;
                default:
                    return false;
            }
        }

        // Helpful auras whose worth is estimated (SpellAmounts::absorb / outputPct): a shield,
        // more damage done, faster swings.
        bool IsBuffAura(uint32 aura)
        {
            switch (aura)
            {
                case SPELL_AURA_SCHOOL_ABSORB:
                case SPELL_AURA_MOD_DAMAGE_PERCENT_DONE:
                case SPELL_AURA_MOD_ATTACKSPEED:
                case SPELL_AURA_MOD_MELEE_HASTE:
                    return true;
                default:
                    return false;
            }
        }
    }

    bool IsControlEffect(SpellEntry const* spell, uint32 i)
    {
        return IsAuraEffect(spell->Effect[i]) && IsControlAura(spell->EffectApplyAuraName[i]) &&
               spell->EffectImplicitTargetA[i] != TARGET_UNIT_CASTER;
    }

    bool IsDisableEffect(SpellEntry const* spell, uint32 i)
    {
        if (!IsControlEffect(spell, i))
            return false;
        switch (spell->EffectApplyAuraName[i])
        {
            case SPELL_AURA_MOD_FEAR:
            case SPELL_AURA_MOD_CONFUSE:
            case SPELL_AURA_MOD_CHARM:
            case SPELL_AURA_MOD_POSSESS:
            case SPELL_AURA_MOD_STUN:
                return true;
            default:
                return false;
        }
    }

    uint32 ControlMechanics(SpellEntry const* spell)
    {
        uint32 mask = 0;
        for (uint32 i = 0; i < MAX_SPELL_EFFECTS; ++i)
        {
            if (!IsControlEffect(spell, i))
                continue;
            switch (spell->EffectApplyAuraName[i])
            {
                case SPELL_AURA_MOD_FEAR:
                    mask |= 1u << MECHANIC_FEAR;
                    break;
                case SPELL_AURA_MOD_CHARM:
                case SPELL_AURA_MOD_POSSESS:
                    mask |= 1u << MECHANIC_CHARM;
                    break;
                default:
                    if (uint32 const mechanic = spell->GetEffectMechanic(SpellEffectIndex(i)))
                        mask |= 1u << mechanic;
                    break;
            }
        }
        return mask;
    }

    float ConeArc(SpellEntry const* spell, float* radius)
    {
        bool cone = false;
        float r = 0.0f;
        for (uint32 i = 0; i < MAX_SPELL_EFFECTS; ++i)
        {
            if (!spell->Effect[i])
                continue;
            uint32 const a = spell->EffectImplicitTargetA[i];
            if (a != TARGET_ENUM_UNITS_ENEMY_IN_CONE_24 && a != TARGET_ENUM_UNITS_ENEMY_IN_CONE_54)
                continue;
            cone = true;
            if (SpellRadiusEntry const* e = sSpellRadiusStore.LookupEntry(spell->EffectRadiusIndex[i]))
                r = std::max(r, e->Radius);
        }
        if (radius)
            *radius = r;
        return cone ? sSpellMgr.GetSpellCone(spell->Id) : 0.0f;
    }

    bool InCone(float fromX, float fromY, float fromZ, float facing, float arc, float radius,
                float x, float y, float z, float angleMarginYd)
    {
        float const dx = x - fromX;
        float const dy = y - fromY;
        float const dz = z - fromZ;
        float const d2 = std::sqrt(dx * dx + dy * dy);
        if (arc == 0.0f || std::sqrt(d2 * d2 + dz * dz) > radius)
            return false;
        if (d2 < 0.01f)
            return false;          // the caster's own spot (an enemy's position asked)
        float const pi = float(M_PI);
        // A back cone is the front cone of the opposite facing (Spell.cpp: !HasInArc(2 pi + arc)).
        float const half = std::fabs(arc) * 0.5f - std::atan2(angleMarginYd, d2);
        if (half <= 0.0f)
            return false;
        float const dir = arc > 0.0f ? facing : facing + pi;
        float const diff = std::fabs(std::remainder(std::atan2(dy, dx) - dir, 2.0f * pi));
        return diff <= half;
    }

    bool DealsDamage(SpellEntry const* spell)
    {
        for (uint32 i = 0; i < MAX_SPELL_EFFECTS; ++i)
            if (spell->Effect[i] == SPELL_EFFECT_SCHOOL_DAMAGE || spell->Effect[i] == SPELL_EFFECT_WEAPON_DAMAGE ||
                spell->Effect[i] == SPELL_EFFECT_WEAPON_DAMAGE_NOSCHOOL || spell->Effect[i] == SPELL_EFFECT_NORMALIZED_WEAPON_DMG ||
                spell->Effect[i] == SPELL_EFFECT_WEAPON_PERCENT_DAMAGE ||
                (spell->Effect[i] == SPELL_EFFECT_APPLY_AURA && spell->EffectApplyAuraName[i] == SPELL_AURA_PERIODIC_DAMAGE) ||
                spell->Effect[i] == SPELL_EFFECT_PERSISTENT_AREA_AURA)
                return true;
        return false;
    }

    float AreaRadius(SpellEntry const* spell)
    {
        float radius = 0.0f;
        for (uint32 i = 0; i < MAX_SPELL_EFFECTS; ++i)
            if (SpellRadiusEntry const* r = sSpellRadiusStore.LookupEntry(spell->EffectRadiusIndex[i]))
                radius = std::max(radius, r->Radius);
        return radius;
    }

    bool WipesTargetThreat(SpellEntry const* spell)
    {
        if (!spell)
            return false;
        for (uint32 id : SCRIPTED_THREAT_WIPES)
            if (spell->Id == id)
                return true;
        for (uint32 i = 0; i < MAX_SPELL_EFFECTS; ++i)
            if (spell->Effect[i] == SPELL_EFFECT_MODIFY_THREAT_PERCENT &&
                spell->CalculateSimpleValue(SpellEffectIndex(i)) <= -100 &&
                spell->EffectImplicitTargetA[i] != TARGET_UNIT_CASTER)
                return true;
        return false;
    }

    bool KnockbackOf(SpellEntry const* spell, Knockback& out)
    {
        out = Knockback();
        if (!spell)
            return false;
        for (uint32 i = 0; i < MAX_SPELL_EFFECTS; ++i)
        {
            if (spell->Effect[i] != SPELL_EFFECT_KNOCK_BACK)
                continue;
            float const xy = float(spell->EffectMiscValue[i]) / 10.0f;
            float const z = float(spell->CalculateSimpleValue(SpellEffectIndex(i)) / 10);
            if (xy <= 0.0f && z <= 0.0f)
                continue;
            if (xy < out.speedXY)
                continue;
            out.speedXY = xy;
            out.speedZ = std::max(0.0f, z);
            SpellRadiusEntry const* r = sSpellRadiusStore.LookupEntry(spell->EffectRadiusIndex[i]);
            out.area = r && r->Radius > 0.0f;
        }
        return out.speedXY > 0.0f || out.speedZ > 0.0f;
    }

    bool ChainsToNearby(SpellEntry const* spell)
    {
        for (uint32 i = 0; i < MAX_SPELL_EFFECTS; ++i)
        {
            if (spell->EffectChainTarget[i] <= 1)
                continue;
            switch (spell->Effect[i])
            {
                case SPELL_EFFECT_SCHOOL_DAMAGE:
                case SPELL_EFFECT_WEAPON_DAMAGE:
                case SPELL_EFFECT_WEAPON_DAMAGE_NOSCHOOL:
                case SPELL_EFFECT_NORMALIZED_WEAPON_DMG:
                case SPELL_EFFECT_WEAPON_PERCENT_DAMAGE:
                    return true;
                default:
                    break;
            }
        }
        return false;
    }

    float MeleeChainRadius(SpellEntry const* spell)
    {
        if (!spell || spell->DmgClass != SPELL_DAMAGE_CLASS_MELEE || !ChainsToNearby(spell) ||
            spell->HasAttribute(SPELL_ATTR_EX2_CHAIN_FROM_CASTER))
            return 0.0f;
        for (uint32 i = 0; i < MAX_SPELL_EFFECTS; ++i)
        {
            if (spell->EffectChainTarget[i] <= 1 || spell->EffectImplicitTargetA[i] != TARGET_UNIT_ENEMY)
                continue;
            if (spell->EffectRadiusIndex[i])
                return Spells::GetSpellRadius(sSpellRadiusStore.LookupEntry(spell->EffectRadiusIndex[i]));
            return Spells::GetSpellMaxRange(sSpellRangeStore.LookupEntry(spell->rangeIndex));
        }
        return 0.0f;
    }

    float MeleeSplashRadius(SpellEntry const* spell)
    {
        switch (spell->Id)
        {
            case 13877: return 5.0f;                // Blade Flurry
            case 12292: return ATTACK_DISTANCE;     // Sweeping Strikes
            default:    return 0.0f;
        }
    }

    bool IsCreatureSummonEffect(uint32 effect)
    {
        switch (effect)
        {
            case SPELL_EFFECT_SUMMON:
            case SPELL_EFFECT_SUMMON_WILD:
            case SPELL_EFFECT_SUMMON_GUARDIAN:
            case SPELL_EFFECT_SUMMON_PET:
            case SPELL_EFFECT_SUMMON_POSSESSED:
            case SPELL_EFFECT_SUMMON_TOTEM:
            case SPELL_EFFECT_SUMMON_TOTEM_SLOT1:
            case SPELL_EFFECT_SUMMON_TOTEM_SLOT2:
            case SPELL_EFFECT_SUMMON_TOTEM_SLOT3:
            case SPELL_EFFECT_SUMMON_TOTEM_SLOT4:
            case SPELL_EFFECT_SUMMON_DEMON:
                return true;
            default:
                return false;
        }
    }

    CastCategory Categorize(SpellEntry const* spell)
    {
        if (!spell)
            return CastCategory::Other;

        CastCategory best = CastCategory::Other;
        auto raise = [&best](CastCategory c) { if (uint8(c) > uint8(best)) best = c; };

        for (uint32 i = 0; i < MAX_SPELL_EFFECTS; ++i)
        {
            uint32 const effect = spell->Effect[i];
            // Every creature summon effect (wild, guardian, totem, ...), not only SUMMON:
            // summon spells like the Remote Control Golem were "other" and never interrupted.
            if (IsCreatureSummonEffect(effect))
                raise(CastCategory::Summon);

            switch (effect)
            {
                case SPELL_EFFECT_RESURRECT:
                case SPELL_EFFECT_RESURRECT_NEW:
                    raise(CastCategory::Resurrect);
                    break;
                case SPELL_EFFECT_HEAL:
                case SPELL_EFFECT_HEAL_MAX_HEALTH:
                    raise(CastCategory::Heal);
                    break;
                case SPELL_EFFECT_SCHOOL_DAMAGE:
                case SPELL_EFFECT_HEALTH_LEECH:
                case SPELL_EFFECT_WEAPON_DAMAGE:
                case SPELL_EFFECT_WEAPON_DAMAGE_NOSCHOOL:
                case SPELL_EFFECT_NORMALIZED_WEAPON_DMG:
                case SPELL_EFFECT_WEAPON_PERCENT_DAMAGE:
                    raise(CastCategory::Damage);
                    break;
                // Mana burn / drain: valued by the healing the lost mana would have done.
                case SPELL_EFFECT_POWER_BURN:
                case SPELL_EFFECT_POWER_DRAIN:
                    if (spell->EffectMiscValue[i] == POWER_MANA)
                        raise(CastCategory::ManaDrain);
                    break;
                default:
                    break;
            }

            if (IsControlEffect(spell, i))
            {
                raise(CastCategory::Control);
                continue;
            }
            if (!IsAuraEffect(effect))
                continue;

            switch (spell->EffectApplyAuraName[i])
            {
                case SPELL_AURA_PERIODIC_HEAL:
                    raise(CastCategory::Heal);
                    break;
                case SPELL_AURA_PERIODIC_DAMAGE:
                case SPELL_AURA_PERIODIC_LEECH:
                    raise(CastCategory::Damage);
                    break;
                case SPELL_AURA_PERIODIC_MANA_LEECH:
                    raise(CastCategory::ManaDrain);
                    break;
                default:
                    if (IsBuffAura(spell->EffectApplyAuraName[i]) && spell->IsPositiveEffect(SpellEffectIndex(i)))
                        raise(CastCategory::Buff);
                    else if (!spell->IsPositiveEffect(SpellEffectIndex(i)) &&
                             spell->EffectImplicitTargetA[i] != TARGET_UNIT_CASTER)
                        raise(CastCategory::Debuff);
                    break;
            }
        }
        return best;
    }

    char const* CategoryName(CastCategory category)
    {
        switch (category)
        {
            case CastCategory::Resurrect: return "resurrect";
            case CastCategory::Heal:      return "heal";
            case CastCategory::Control:   return "control";
            case CastCategory::Buff:      return "buff";
            case CastCategory::Debuff:    return "debuff";
            case CastCategory::Summon:    return "summon";
            case CastCategory::ManaDrain: return "mana drain";
            case CastCategory::Damage:    return "damage";
            case CastCategory::Other:     return "other";
        }
        return "?";
    }

    bool IsInterruptible(SpellEntry const* spell, bool channeled, int32 castTimeMs)
    {
        if (!spell || spell->PreventionType != SPELL_PREVENTION_TYPE_SILENCE)
            return false;
        if (channeled)
            return spell->HasChannelInterruptFlag(AURA_INTERRUPT_ACTION_CANCELS);
        return castTimeMs > 0 && spell->HasSpellInterruptFlag(SPELL_INTERRUPT_FLAG_DAMAGE_PUSHBACK);
    }

    bool StopsCasts(SpellEntry const* spell)
    {
        if (!spell)
            return false;
        for (uint32 i = 0; i < MAX_SPELL_EFFECTS; ++i)
        {
            if (spell->Effect[i] == SPELL_EFFECT_INTERRUPT_CAST)
                return true;
            if (IsAuraEffect(spell->Effect[i]) &&
               (spell->EffectApplyAuraName[i] == SPELL_AURA_MOD_STUN || spell->EffectApplyAuraName[i] == SPELL_AURA_MOD_SILENCE))
                return true;
        }
        return false;
    }

    uint32 LockoutMs(SpellEntry const* spell)
    {
        if (!spell)
            return 0;
        for (uint32 i = 0; i < MAX_SPELL_EFFECTS; ++i)
            if (spell->Effect[i] == SPELL_EFFECT_INTERRUPT_CAST)
                return uint32(std::max(0, spell->GetDuration()));
        return 0;
    }

    uint32 StopMechanicMask(SpellEntry const* spell)
    {
        if (!spell)
            return 0;
        uint32 mask = spell->Mechanic ? (1u << (spell->Mechanic - 1)) : 0;
        for (uint32 i = 0; i < MAX_SPELL_EFFECTS; ++i)
            if (spell->EffectMechanic[i])
                mask |= 1u << (spell->EffectMechanic[i] - 1);
        return mask;
    }

    bool IsStopImmune(SpellEntry const* spell, uint32 mechanicImmuneMask, uint32 schoolImmuneMask)
    {
        if (!spell || spell->HasAttribute(SPELL_ATTR_NO_IMMUNITIES) || spell->IsIgnoringCasterAndTargetRestrictions())
            return false;
        // Creature::IsImmuneToSpell: an immune school blocks the whole harmful spell.
        if ((schoolImmuneMask & (1u << spell->School)) && !spell->IsPositiveSpell())
            return true;
        // Bit convention of Creature::IsImmuneToSpell(Effect): 1 << (mechanic - 1).
        uint32 const mask = StopMechanicMask(spell);
        return mask && (mask & ~mechanicImmuneMask) == 0;
    }

    SpellEntry const* HitSpell(SpellEntry const* spell)
    {
        if (!spell)
            return nullptr;
        for (uint32 i = 0; i < MAX_SPELL_EFFECTS; ++i)
            if (spell->Effect[i] == SPELL_EFFECT_APPLY_AURA &&
                spell->EffectApplyAuraName[i] == SPELL_AURA_PERIODIC_TRIGGER_SPELL && spell->EffectTriggerSpell[i])
                if (SpellEntry const* triggered = sSpellMgr.GetSpellEntry(spell->EffectTriggerSpell[i]))
                    return triggered;
        return spell;
    }
}
}
