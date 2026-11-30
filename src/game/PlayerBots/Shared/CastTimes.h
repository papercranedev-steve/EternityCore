/*
 * PlayerBots shared fact: how long a spell's cast takes this caster now, as the cast itself will
 * take it (Spell::prepare -> SpellEntry::GetCastTime with the Spell object).
 *
 * SpellEntry::GetCastTime(caster) without a Spell only reads the cast time table: no talent
 * spell mods (SPELLMOD_CASTING_TIME: priest Divine Fury, Improved Frostbolt, Improved Shadow
 * Bolt, Improved Healing Wave, ...) and no cast speed (UNIT_MOD_CAST_SPEED: curses, Mind-numbing
 * Poison). Planning with it put the priest's Greater Heal at 3.0 s while it lands in 2.5 s, so
 * every heal counted half a second more incoming damage than came before it lands and overhealed
 * (angerforge-20261130-160625). Here the mods are applied without using up their charges (Nature's
 * Swiftness, Presence of Mind count: the next cast is instant).
 */

#ifndef MANGOS_BOTSHARED_CAST_TIMES_H
#define MANGOS_BOTSHARED_CAST_TIMES_H

#include "Common.h"

class SpellEntry;
class Unit;

namespace BotShared
{
namespace CastTimes
{
    // Cast time of `spell` for `caster` in ms (0 = instant).
    uint32 Ms(Unit const* caster, SpellEntry const* spell);
    float Sec(Unit const* caster, SpellEntry const* spell);
}
}

#endif
