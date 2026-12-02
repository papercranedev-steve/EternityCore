#include "Commander/Coordination/Duties/RestAssigner.h"
#include "Commander/Coordination/TeamPlan.h"
#include "Commander/Coordination/Situation/Pull/PullPlanner.h"
#include "Commander/Perception/Spatial/PackResolver.h"
#include "Commander/Perception/Values/HotCover.h"
#include "Commander/Perception/Values/RestValue.h"
#include "Commander/Perception/Values/TopUpPlan.h"
#include "Commander/Perception/WorldModel.h"
#include "Timer.h"
#include <algorithm>

namespace Commander
{
    namespace
    {
        struct Healer
        {
            PartyMemberFacts const* m = nullptr;
            float budget = 0.0f;
        };

        bool Fighting(WorldModel const& world)
        {
            if (world.HasPartyEnemy() || !world.targeted.empty())
                return true;
            for (PartyMemberFacts const& m : world.party)
                if (!m.isPet && m.alive && m.inCombat)
                    return true;
            return false;
        }

        bool CanTopUp(PartyMemberFacts const& m)
        {
            return m.isBot && !m.isPet && m.HealsTeam() && m.CanAct() && !m.inCombat && !m.drinking &&
                   !m.eating && m.UsesMana() && !m.healRates.empty();
        }

        // The mana `h` may spend without one more sitting (header).
        float Budget(WorldModel const& world, TeamPlan const& plan, PartyMemberFacts const& h)
        {
            float const line = float(h.maxMana) *
                RestValue::DrinkBelowShare(world, h, PullPlanner::ReadyManaShare(plan.pull, h));
            float const mana = float(h.mana);
            if (mana >= line)
                return mana - line;
            if (!h.hasDrink || h.drinkMana <= 0.0f)
                return 0.0f;
            return std::max(0.0f, mana - (float(h.maxMana) - h.drinkMana));
        }

        // Its eat line (share), 0 for a player (he eats when he wants).
        float EatLine(WorldModel const& world, TeamPlan const& plan, PartyMemberFacts const& t)
        {
            if (!t.isBot)
                return 0.0f;
            return RestValue::EatBelowShare(world, t, PullPlanner::ReadyHealthShare(plan.pull, t));
        }

        // The top-up of `t` worth assigning at all, and its casts and goal: false = none.
        struct Need
        {
            float missing = 0.0f;       // net of the HoTs on it
            float lift = 0.0f;          // the heal the casts must reach (food replaced), 0 = any
            uint8 maxCasts = 1;
            bool replacesFood = false;
        };

        bool NeedOf(WorldModel const& world, TeamPlan const& plan, PartyMemberFacts const& t, Need& out)
        {
            if (t.isPet || !t.alive || t.inCombat || t.health >= t.maxHealth || !t.maxHealth)
                return false;
            if (t.isBot ? t.eating : t.resting)
                return false;
            float const maxHealth = float(t.maxHealth);
            float const health = float(t.health) + HotCover::Surplus(t.hots, 0.0f);
            out.missing = std::max(0.0f, maxHealth - health);
            if (out.missing <= 0.0f)
                return false;
            if (t.healthRegen > 0.0f && out.missing / t.healthRegen < RestAssigner::WAIT_SEC)
                return false;
            float const line = EatLine(world, plan, t);
            float const top = std::max(RestAssigner::TOUCH_BELOW_SHARE, line);
            if (health >= maxHealth * top)
                return false;
            if (!t.isBot)
            {
                out.maxCasts = uint8(TopUpPlan::MAX_CASTS);
                return true;
            }
            if (health < maxHealth * line)
            {
                out.replacesFood = true;
                out.maxCasts = uint8(TopUpPlan::MAX_CASTS);
                out.lift = maxHealth * line - health;
                return true;
            }
            out.maxCasts = 1;
            return true;
        }

        // The mana `h` tops `t` up with (its own rates, TopUpPlan); < 0 = it cannot.
        float ManaFor(PartyMemberFacts const& h, PartyMemberFacts const& t, Need const& need)
        {
            if (h.guid == t.guid || PackResolver::Distance(h.pos, t.pos) > RestAssigner::RANGE_YD)
                return -1.0f;
            std::vector<TopUpPlan::Cast> options;
            for (HealRate const& r : h.healRates)
            {
                if (r.amount <= 0.0f)
                    continue;
                TopUpPlan::Cast c;
                c.heal = r.amount;
                c.mana = float(r.manaCost);
                c.instant = r.castSec <= 0.0f;
                options.push_back(c);
            }
            TopUpPlan::Request request;
            request.missing = need.missing;
            request.maxCasts = need.maxCasts;
            TopUpPlan::Result const r = TopUpPlan::Choose(options, request);
            if (!r.Any() || r.heal + 0.5f < need.lift)
                return -1.0f;
            return r.mana;
        }

        bool Contains(std::vector<ObjectGuid> const& list, ObjectGuid guid)
        {
            return std::find(list.begin(), list.end(), guid) != list.end();
        }
    }

    void RestAssigner::Assign(WorldModel const& world, TeamPlan& plan) const
    {
        uint32 const now = world.refreshedAtMs;
        RestTopUpPlan const prev = plan.restTopUps;
        RestTopUpPlan out;
        out.active = true;

        std::vector<Healer> healers;
        for (PartyMemberFacts const& m : world.party)
            if (CanTopUp(m))
                healers.push_back({ &m, Budget(world, plan, m) });
        out.healers = !healers.empty();

        if (Fighting(world))
        {
            plan.restTopUps = out;
            return;
        }
        out.calmSinceMs = prev.calmSinceMs ? prev.calmSinceMs : now;
        out.settled = prev.settled;

        auto healerOf = [&healers](ObjectGuid guid) -> Healer*
        {
            for (Healer& h : healers)
                if (h.m->guid == guid)
                    return &h;
            return nullptr;
        };

        // The duties on: kept while they make progress, settled when done or timed out.
        for (RestTopUpDuty d : prev.duties)
        {
            PartyMemberFacts const* t = world.FindMember(d.target);
            Healer* h = healerOf(d.healer);
            Need need;
            bool const still = t && h && NeedOf(world, plan, *t, need);
            if (t && h && (t->health > d.lastHealth || h->m->casting))
                d.progressMs = now;
            if (t)
                d.lastHealth = t->health;
            if (!still || WorldTimer::getMSTimeDiff(d.progressMs, now) > TIMEOUT_MS)
            {
                if (!Contains(out.settled, d.target))
                    out.settled.push_back(d.target);
                continue;
            }
            h->budget = std::max(0.0f, h->budget - d.mana);
            out.duties.push_back(d);
        }

        // New ones: food replaced first (least mana first), then the players', then touches.
        struct Candidate
        {
            PartyMemberFacts const* t = nullptr;
            Need need;
            int order = 0;
        };
        std::vector<Candidate> candidates;
        for (PartyMemberFacts const& t : world.party)
        {
            if (out.ForTarget(t.guid) || Contains(out.settled, t.guid))
                continue;
            Candidate c;
            c.t = &t;
            if (!NeedOf(world, plan, t, c.need))
                continue;
            c.order = c.need.replacesFood ? 0 : (!t.isBot ? 1 : 2);
            candidates.push_back(c);
        }
        if (healers.empty() || candidates.empty())
        {
            plan.restTopUps = out;
            return;
        }

        // Each candidate's healers, cheapest first; the candidates by kind, then by their
        // cheapest top-up.
        struct Offer
        {
            Healer* h = nullptr;
            float mana = 0.0f;
        };
        struct Pick
        {
            Candidate const* c = nullptr;
            std::vector<Offer> offers;
        };
        std::vector<Pick> picks;
        for (Candidate const& c : candidates)
        {
            Pick p;
            p.c = &c;
            for (Healer& h : healers)
            {
                float const mana = ManaFor(*h.m, *c.t, c.need);
                if (mana >= 0.0f)
                    p.offers.push_back({ &h, mana });
            }
            if (p.offers.empty())
                continue;
            std::stable_sort(p.offers.begin(), p.offers.end(),
                [](Offer const& a, Offer const& b) { return a.mana < b.mana; });
            picks.push_back(std::move(p));
        }
        std::stable_sort(picks.begin(), picks.end(), [](Pick const& a, Pick const& b)
        {
            return a.c->order != b.c->order ? a.c->order < b.c->order : a.offers.front().mana < b.offers.front().mana;
        });
        for (Pick const& pick : picks)
        {
            Offer const* chosen = nullptr;
            for (Offer const& o : pick.offers)
                if (o.mana <= o.h->budget)
                {
                    chosen = &o;
                    break;
                }
            if (!chosen)
                continue;
            struct { Candidate const* c; Healer* h; float mana; } const p{ pick.c, chosen->h, chosen->mana };
            p.h->budget -= p.mana;
            RestTopUpDuty d;
            d.healer = p.h->m->guid;
            d.target = p.c->t->guid;
            d.maxCasts = p.c->need.maxCasts;
            d.replacesFood = p.c->need.replacesFood;
            d.mana = p.mana;
            d.sinceMs = now;
            d.progressMs = now;
            d.lastHealth = p.c->t->health;
            out.duties.push_back(d);
        }
        plan.restTopUps = out;
    }

    void RestAssigner::Clear(TeamPlan& plan) const
    {
        plan.restTopUps = RestTopUpPlan();
    }
}
