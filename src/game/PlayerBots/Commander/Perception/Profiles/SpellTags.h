/*
 * PartyBot Commander layer 1: spell facts derived from DBC data.
 * Pure functions on SpellEntry (static data), no game objects.
 */

#ifndef MANGOS_COMMANDER_SPELL_TAGS_H
#define MANGOS_COMMANDER_SPELL_TAGS_H

#include "Common.h"

class SpellEntry;

namespace Commander
{
    // What an enemy cast does, for interrupt valuation (CastValues::Evaluate). When one spell
    // has effects of several categories the higher value wins (a Frostbolt's slow does not make
    // it a debuff). Values are not stored anywhere.
    enum class CastCategory : uint8
    {
        Other     = 0,
        Debuff    = 1,  // a harmful aura on someone else that is none of the below (curse, armor, slow)
        Damage    = 2,
        Buff      = 3,  // a helpful aura on the caster or its ally: absorb, damage done, attack speed
        ManaDrain = 4,  // mana burn / drain: lost mana is lost healing
        Summon    = 5,  // summons creatures (adds, totems, guardians)
        Control   = 6,  // fear, sleep, polymorph, charm, silence, stun on someone else
        Heal      = 7,
        Resurrect = 8,  // brings a dead ally back
    };

    namespace SpellTags
    {
        CastCategory Categorize(SpellEntry const* spell);
        char const* CategoryName(CastCategory category);

        // Effect `i` puts a control aura (fear, stun, charm, sleep, silence, ...) on the
        // spell's target. Auras on the caster itself do not count (Serpent Form silences
        // its own caster).
        bool IsControlEffect(SpellEntry const* spell, uint32 i);
        // The narrower part of IsControlEffect that takes the target out of the fight: it
        // cannot attack or cast (fear, confuse / polymorph, stun / sleep / sap / shackle /
        // banish, charm). Silence and pacify are left out: the target still fights.
        bool IsDisableEffect(SpellEntry const* spell, uint32 i);
        // Mechanics of the spell's control effects, 1 << Mechanics: the effect's mechanic or
        // the spell's, a fear aura always MECHANIC_FEAR, a charm / possess MECHANIC_CHARM
        // (sleep: MECHANIC_SLEEP from the data). What a mechanic removal or immunity answers
        // (Tremor Totem: charm, fear, sleep; Fear Ward: fear). Boss doc G8.
        uint32 ControlMechanics(SpellEntry const* spell);

        // A cone from the caster (an effect on TARGET_ENUM_UNITS_ENEMY_IN_CONE_24 / _54): its
        // full width in radians as Spell.cpp PUSH_IN_CONE takes it (SpellMgr::GetSpellCone,
        // spell_cone, default 60 degrees), negative = behind the caster (Tail Sweep -120).
        // 0 = not a cone. `radius`: the largest radius of the cone effects. Boss doc G4.
        float ConeArc(SpellEntry const* spell, float* radius = nullptr);
        // `pos` is inside the cone of full width `arc` (ConeArc's sign) and `radius`, from a
        // caster at `from` facing `facing` (2D angle; distance in 3D like IsWithinDist).
        // `angleMarginYd` shrinks the arc's edges by that many yards at the distance.
        bool InCone(float fromX, float fromY, float fromZ, float facing, float arc, float radius,
                    float x, float y, float z, float angleMarginYd = 0.0f);

        // Some effect deals damage (direct, weapon, periodic, a ground area like Blizzard /
        // Consecration): wakes a target under a control that breaks on damage.
        bool DealsDamage(SpellEntry const* spell);

        // Largest effect radius in yards, 0 = none.
        float AreaRadius(SpellEntry const* spell);

        // Damage that jumps from the target to enemies next to it (Cleave, Multi-Shot, Chain
        // Lightning: EffectChainTarget > 1 on a damage effect). They are not area spells
        // (IsAreaOfEffectSpell), so the area checks missed them.
        bool ChainsToNearby(SpellEntry const* spell);
        // A melee chained hit that jumps from the caster's target (a creature's Cleave: melee
        // damage class, a chained damage effect on TARGET_UNIT_ENEMY, not
        // SPELL_ATTR_EX2_CHAIN_FROM_CASTER): how far from the target, edge to edge, the next
        // targets are taken (Spell::SetTargetMap: the effect radius, else the spell's max
        // range, 5 yd for melee range). Facing is not checked. 0 = not such a spell.
        float MeleeChainRadius(SpellEntry const* spell);

        // Takes all its target's threat away on the caster's list (SPELL_EFFECT_MODIFY_THREAT_PERCENT
        // -100 on the target), or the script effects that do it (SCRIPTED_THREAT_WIPES): cast on
        // the tank, the next on the list gets the enemy (Patchwork Horror's Knock Away,
        // strat-20261126-224508). Threat wipes in C++ boss scripts are not in the spell data
        // (their encounter module's).
        bool WipesTargetThreat(SpellEntry const* spell);
        static constexpr uint32 SCRIPTED_THREAT_WIPES[] = { 10101 };     // Knock Away (Spell::EffectScriptEffect)

        // A knockback (SPELL_EFFECT_KNOCK_BACK: Knock Away, Arcane Blast, Wing Buffet) as
        // Spell::EffectKnockBack gives it to Unit::KnockBackFrom (away from the caster):
        // horizontal speed EffectMiscValue / 10, up the effect's value / 10 (integer division
        // there too). `area`: the effect has a radius (every enemy around the caster, the
        // melee always among them). Tank knockback, doc .kiro/docs/2026-11-14-tank-fight-spot.md 18.
        struct Knockback
        {
            float speedXY = 0.0f;
            float speedZ = 0.0f;
            bool area = false;
        };
        // False: none (or one that does not move: both speeds 0).
        bool KnockbackOf(SpellEntry const* spell, Knockback& out);
        // How far a chained hit jumps from its target (guess: melee cleaves reach about this
        // far, ranged chains further but rarely matter next to a sleeping enemy).
        static constexpr float CHAIN_JUMP_YD = 8.0f;

        // An aura that makes the caster's melee hits also hit an enemy next to its victim:
        // that distance from the victim (UnitAuraProcHandler: Blade Flurry 5 yd, Sweeping
        // Strikes ATTACK_DISTANCE), 0 = none. Its cast deals no damage itself.
        float MeleeSplashRadius(SpellEntry const* spell);
        // The spells MeleeSplashRadius knows (the auras to look for on a bot).
        static constexpr uint32 MELEE_SPLASH_SPELLS[] = { 13877, 12292 };     // Blade Flurry, Sweeping Strikes

        // Effect `i` summons creatures (EffectMiscValue = creature entry). Object and
        // critter summons are left out.
        bool IsCreatureSummonEffect(uint32 effect);

        // Same condition Spell::EffectInterruptCast uses (SpellEffects.cpp ~3560):
        // silence-type prevention, and the cast is a non-instant generic cast with the
        // pushback interrupt flag, or a channel that action-cancels.
        bool IsInterruptible(SpellEntry const* spell, bool channeled, int32 castTimeMs);

        // Interrupts, silences and stuns a bot can use to stop a cast.
        bool StopsCasts(SpellEntry const* spell);

        // School lockout of an interrupt-cast effect (SPELL_EFFECT_INTERRUPT_CAST locks the
        // interrupted spell's school for the spell's duration), 0 without one: stuns and
        // silences lock nothing. Bots' interrupts and enemies' (Counterspell on a healer) alike.
        uint32 LockoutMs(SpellEntry const* spell);

        // Mechanics that stop the cast (1 << (MECHANIC_x - 1)): spell and effect mechanics.
        // Same bits as WorldModelBuilder fills into InterruptAbility::mechanicMask.
        uint32 StopMechanicMask(SpellEntry const* spell);

        // A target with these creature_template immunities is not stopped by `spell`:
        // every stopping mechanic is immune (stun on a stun-immune boss), or the spell's
        // school is immune. Same bit rules as Creature::IsImmuneToSpell / IsImmuneToSpellEffect.
        bool IsStopImmune(SpellEntry const* spell, uint32 mechanicImmuneMask, uint32 schoolImmuneMask);

        // The spell whose hits land on the target: the triggered spell of a periodic trigger
        // aura (Arcane Missiles 10212 -> its missile 10274), else `spell` itself. Immunity is
        // judged on it: the Arcane Missiles channel has SPELL_ATTR_NO_IMMUNITIES, its missiles
        // do not (Avatar of Flame, thaurissan-20261130-143449).
        SpellEntry const* HitSpell(SpellEntry const* spell);
    }
}

#endif
