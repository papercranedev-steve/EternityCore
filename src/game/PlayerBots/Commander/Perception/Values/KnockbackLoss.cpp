#include "Commander/Perception/Values/KnockbackLoss.h"
#include "Commander/Perception/Spatial/PositionField.h"
#include "Commander/Perception/Values/JoinRisk.h"
#include "Commander/Perception/Values/SpotCost.h"
#include "Commander/Perception/Values/ValueModel.h"
#include <algorithm>
#include <cmath>

namespace Commander
{
namespace KnockbackLoss
{
    namespace
    {
        // Half a character's height: where the flight's wall line runs (Knockback::Update uses the
        // bot's collision height; the facts have none, a humanoid is about 2 yd tall).
        float const HALF_HEIGHT_YD = 1.0f;

        PackCreature const* FindIdle(WorldModel const& world, ObjectGuid guid)
        {
            for (PackFacts const& pack : world.packs)
                for (PackCreature const& c : pack.members)
                    if (c.guid == guid)
                        return &c;
            return nullptr;
        }

        void BuildBase(Context& c)
        {
            c.baseBuilt = true;
            WorldModel const& world = *c.world;
            if (!FightLoad::FromWorld(world, c.base))
                return;
            for (ObjectGuid g : c.pull)
                if (PackCreature const* p = FindIdle(world, g))
                    c.base.foes.push_back(FightLoad::FoeOf(*p, *c.holder, 0.0f));
            c.baseLoss = FightLoad::Loss(world, FightLoad::Simulate(c.base, "knockback: the fight as it is"),
                                         Value::DeathPenalty(*c.holder));
            c.baseOk = true;
        }

        // Header "idle": the packs of the circles in `mask` joining.
        float IdlePoints(Context& c, uint64 mask)
        {
            if (!mask)
                return 0.0f;
            auto const it = c.idlePoints.find(mask);
            if (it != c.idlePoints.end())
                return it->second;
            if (!c.baseBuilt)
                BuildBase(c);
            float points = 0.0f;
            if (c.baseOk)
            {
                WorldModel const& world = *c.world;
                std::vector<FieldIdle> const& idle = world.field->Idle();
                std::vector<ObjectGuid> joiners;
                for (size_t i = 0; i < idle.size() && i < PositionField::MAX_IDLE; ++i)
                {
                    if (!(mask & (uint64(1) << i)))
                        continue;
                    for (ObjectGuid g : JoinRisk::Joiners(world, idle[i].guid))
                        if (std::find(joiners.begin(), joiners.end(), g) == joiners.end())
                            joiners.push_back(g);
                }
                FightLoad::Input with = c.base;
                for (ObjectGuid g : joiners)
                    if (PackCreature const* p = FindIdle(world, g))
                        with.foes.push_back(FightLoad::FoeOf(*p, *c.holder, JOIN_ARRIVE_SEC));
                if (with.foes.size() > c.base.foes.size())
                    points = std::max(0.0f, FightLoad::Loss(world, FightLoad::Simulate(with, "knockback: landed among them"),
                                                            Value::DeathPenalty(*c.holder)) - c.baseLoss);
            }
            c.idlePoints[mask] = points;
            return points;
        }

        Context Make(WorldModel const& world, PartyMemberFacts const& holder, Knockbacks::Expected const& knocks)
        {
            Context c;
            c.world = &world;
            c.holder = &holder;
            c.knocks = knocks;
            if (c.On())
                c.zones = HazardZones::Get(world);
            return c;
        }
    }

    Context InFight(WorldModel const& world, PartyMemberFacts const& holder, float horizonSec)
    {
        return Make(world, holder, Knockbacks::OnHolder(world, holder, horizonSec));
    }

    Context BeforePull(WorldModel const& world, PartyMemberFacts const& holder,
                       std::vector<ObjectGuid> const& pull, float horizonSec)
    {
        Context c = Make(world, holder, Knockbacks::OfPull(world, pull, horizonSec));
        c.pull = pull;
        return c;
    }

    Context Beside(WorldModel const& world, PartyMemberFacts const& member, EnemyFacts const& enemy, float horizonSec)
    {
        Context c = Make(world, member, Knockbacks::Beside(world, enemy, member, horizonSec));
        c.hazardRole = HAZARD_MELEE;
        return c;
    }

    float AngleFrom(Position3 const& caster, Position3 const& spot)
    {
        return std::atan2(spot.y - caster.y, spot.x - caster.x);
    }

    Result At(Context& c, Position3 const& spot, float angle)
    {
        Result r;
        if (!c.On())
            return r;
        WorldModel const& world = *c.world;
        PositionField const& field = *world.field;
        PartyMemberFacts const& holder = *c.holder;
        SpellTags::Knockback const& k = c.knocks.strongest;
        r.landing = KnockbackLanding::Estimate(field, spot, angle, k.speedXY, k.speedZ, HALF_HEIGHT_YD, c.budget);
        KnockbackLanding::Landing const& l = r.landing;
        if (!l.valid)
            return r;

        float backSec = l.flownYd / RETURN_YARDS_PER_SEC;
        if (l.ledge)
        {
            float const toLanding = field.WalkYd(holder, l.at);
            float const toSpot = field.WalkYd(holder, spot);
            backSec = toLanding < 0.0f || toSpot < 0.0f ? LEDGE_SEC : (toLanding + toSpot) / RETURN_YARDS_PER_SEC;
        }
        float each = Value::LostAction(world, holder, backSec);
        if (!c.zones.empty())
            each += SpotCost::Hazard(world, holder, c.hazardRole, c.zones, l.at, std::max(1.0f, backSec)).points;
        float const fall = KnockbackLanding::FallDamageShare(l.fallYd) * float(holder.maxHealth);
        if (fall > 0.0f)
        {
            each += Value::Points(world, fall);
            if (fall >= float(holder.health))
                each += Value::DeathPenalty(holder);
        }

        uint64 mask = 0;
        std::vector<FieldIdle> const& idle = field.Idle();
        for (size_t i = 0; i < idle.size() && i < PositionField::MAX_IDLE; ++i)
        {
            uint64 const bit = uint64(1) << i;
            if ((l.idle & bit) && !field.ClearOfIdle(bit, l.at, &spot, false))
                mask |= bit;
        }
        float const count = c.knocks.count;
        r.points = count * each + std::min(1.0f, count) * IdlePoints(c, mask);
        return r;
    }
}
}
