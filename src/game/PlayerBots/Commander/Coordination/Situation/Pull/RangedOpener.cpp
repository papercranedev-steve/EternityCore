#include "Commander/Coordination/Situation/Pull/RangedOpener.h"
#include "SharedDefines.h"

namespace Commander
{
namespace RangedOpener
{
    bool Fits(WorldModel const& world, std::vector<ObjectGuid> const& expected, uint32 elites)
    {
        return world.mapKind == MapKind::World && !expected.empty() && expected.size() <= MAX_ENEMIES && elites == 0;
    }

    PartyMemberFacts const* Choose(WorldModel const& world, ObjectGuid tank)
    {
        PartyMemberFacts const* best = nullptr;
        for (PartyMemberFacts const& m : world.party)
        {
            if (!m.isBot || m.isPet || !m.CanAct() || m.guid == tank || m.role != ROLE_RANGE_DPS)
                continue;
            if (m.attackRangeYd < MIN_RANGE_YD || m.soloDps <= 0.0f)
                continue;
            if (m.maxMana > 0 && m.manaPct < MIN_MANA_PCT)
                continue;
            if (!best || m.soloDps > best->soloDps)
                best = &m;
        }
        return best;
    }
}
}
