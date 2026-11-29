#include "Commander/Perception/Forecast/Knockbacks.h"
#include "Commander/Perception/Profiles/CreatureProfile.h"
#include "Commander/Perception/Profiles/ProfileStore.h"
#include "Commander/Perception/Profiles/Tags.h"
#include "ScriptMgr.h"          // ScriptCommands.h: TARGET_T_x (creature_spells)
#include "SpellEntry.h"
#include "SpellMgr.h"
#include "Timer.h"
#include <algorithm>

namespace Commander
{
namespace Knockbacks
{
    namespace
    {
        // Header "who takes it": the holder's share of the casts.
        // `victim`: the member is its victim (else in its melee beside the victim: Beside).
        float HolderShare(CreatureSpellRef const& ref, SpellTags::Knockback const& k, uint32 alive, bool victim)
        {
            if (k.area)
                return 1.0f;
            switch (ref.castTarget)
            {
                case 0xFF:
                case TARGET_T_PROVIDED_TARGET:
                case TARGET_T_HOSTILE:
                    return victim ? 1.0f : 0.0f;
                case TARGET_T_HOSTILE_RANDOM:
                case TARGET_T_HOSTILE_NEAREST:
                    return 1.0f / float(std::max(1u, alive));
                default:
                    return 0.0f;
            }
        }

        // Header "how many": casts in `horizonSec`; `sinceFirstSec` from the fight's start,
        // `sinceLastSec` < 0 = not cast yet.
        float Casts(CreatureSpellRef const& ref, float horizonSec, float sinceFirstSec, float sinceLastSec)
        {
            float const repeat = 0.5f * float(ref.repeatMinMs + ref.repeatMaxMs) / 1000.0f;
            float next;
            if (sinceLastSec < 0.0f)
                next = std::max(0.0f, 0.5f * float(ref.initialMinMs + ref.initialMaxMs) / 1000.0f - sinceFirstSec);
            else if (repeat > 0.0f)
                next = std::max(0.0f, repeat - sinceLastSec);
            else
                return 0.0f;    // once a fight, cast already
            if (next > horizonSec)
                return 0.0f;
            return repeat > 0.0f ? 1.0f + (horizonSec - next) / repeat : 1.0f;
        }

        uint32 AliveMembers(WorldModel const& world)
        {
            uint32 n = 0;
            for (PartyMemberFacts const& m : world.party)
                if (m.alive && !m.isPet)
                    ++n;
            return n;
        }

        // One creature's knockbacks on the holder; `e` null before the pull.
        float Add(uint32 entry, EnemyFacts const* e, float horizonSec, uint32 nowMs, uint32 alive, Expected& out,
                  bool victim = true)
        {
            if (!(Tags::RolesOf(entry) & TAG_KNOCKBACK))
                return 0.0f;
            std::shared_ptr<CreatureProfile const> p = sProfileStore.GetCreature(entry);
            if (!p)
                return 0.0f;
            float total = 0.0f;
            for (CreatureSpellRef const& ref : p->spells)
            {
                if (ref.source == SpellSource::OnHit)
                    continue;
                SpellTags::Knockback k;
                if (!SpellTags::KnockbackOf(sSpellMgr.GetSpellEntry(ref.spellId), k))
                    continue;
                float const share = HolderShare(ref, k, alive, victim);
                if (share <= 0.0f)
                    continue;
                float sinceFirst = 0.0f, sinceLast = -1.0f;
                if (e)
                {
                    if (e->firstSeenMs)
                        sinceFirst = WorldTimer::getMSTimeDiff(e->firstSeenMs, nowMs) / 1000.0f;
                    if (uint32 const last = e->LastCastStartMs(ref.spellId))
                        sinceLast = WorldTimer::getMSTimeDiff(last, nowMs) / 1000.0f;
                }
                float const n = share * Casts(ref, horizonSec, sinceFirst, sinceLast);
                if (n <= 0.0f)
                    continue;
                total += n;
                if (k.speedXY > out.strongest.speedXY ||
                    (k.speedXY == out.strongest.speedXY && k.speedZ > out.strongest.speedZ))
                {
                    out.strongest = k;
                    out.spellId = ref.spellId;
                }
            }
            out.count += total;
            return total;
        }
    }

    Expected OnHolder(WorldModel const& world, PartyMemberFacts const& holder, float horizonSec)
    {
        Expected out;
        uint32 const alive = AliveMembers(world);
        float most = 0.0f;
        for (EnemyFacts const& e : world.enemies)
        {
            if (e.victim != holder.guid || !e.acting || e.crowdControlled || !e.health)
                continue;
            float const n = Add(e.entry, &e, horizonSec, world.refreshedAtMs, alive, out);
            if (n > most)
            {
                most = n;
                out.from = e.pos;
            }
        }
        return out;
    }

    Expected Beside(WorldModel const& world, EnemyFacts const& enemy, PartyMemberFacts const& member, float horizonSec)
    {
        Expected out;
        if (!enemy.acting || enemy.crowdControlled || !enemy.health)
            return out;
        Add(enemy.entry, &enemy, horizonSec, world.refreshedAtMs, AliveMembers(world), out, enemy.victim == member.guid);
        out.from = enemy.pos;
        return out;
    }

    Expected OfPull(WorldModel const& world, std::vector<ObjectGuid> const& creatures, float horizonSec)
    {
        Expected out;
        uint32 const alive = AliveMembers(world);
        Position3 sum;
        uint32 casters = 0;
        for (ObjectGuid g : creatures)
            for (PackFacts const& pack : world.packs)
                for (PackCreature const& c : pack.members)
                {
                    if (c.guid != g || Add(c.entry, nullptr, horizonSec, world.refreshedAtMs, alive, out) <= 0.0f)
                        continue;
                    sum.x += c.pos.x;
                    sum.y += c.pos.y;
                    sum.z += c.pos.z;
                    ++casters;
                }
        if (casters)
        {
            out.from.x = sum.x / casters;
            out.from.y = sum.y / casters;
            out.from.z = sum.z / casters;
        }
        return out;
    }
}
}
