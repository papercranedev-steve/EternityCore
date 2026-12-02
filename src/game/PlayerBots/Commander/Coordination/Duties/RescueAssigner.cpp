#include "Commander/Coordination/Duties/RescueAssigner.h"
#include "Commander/Coordination/TeamPlan.h"
#include "Commander/Coordination/Doctrine/OffTank.h"
#include "Commander/Perception/Forecast/SoloFight.h"
#include "Commander/Perception/Forecast/TauntWindow.h"
#include "Commander/Perception/Values/LooseEnemy.h"
#include "Commander/Perception/Spatial/PackResolver.h"
#include "Commander/Perception/Values/RescueValue.h"
#include "Commander/Perception/Spatial/RouteRisk.h"
#include "Commander/Perception/Values/SurvivalValue.h"
#include "Commander/Perception/Tanks.h"
#include "Commander/Perception/WorldModel.h"
#include "Commander/Trace/Trace.h"
#include <algorithm>
#include <limits>
#include <string>

namespace Commander
{
    namespace
    {
        // Given to `bot` with `spellId` for `enemy` last refresh.
        bool WasGiven(TeamPlan const& plan, ObjectGuid bot, ObjectGuid enemy, uint32 spellId)
        {
            return std::any_of(plan.rescues.begin(), plan.rescues.end(), [&](RescueDuty const& d)
            {
                return d.bot == bot && d.enemy == enemy && d.spellId == spellId;
            });
        }
    }

    float RescueAssigner::TauntWaitSec(WorldModel const& world, TeamPlan const& plan, EnemyFacts const& e,
                                       PartyMemberFacts const& tank, uint32 spellId, bool urgent, float* gain)
    {
        if (gain)
            *gain = 0.0f;
        if (urgent || !spellId || !e.meleeEnabled || e.crowdControlled)
            return 0.0f;
        // Ranged damage dealers only (user 2026-11-15): on a melee or a healer every second is hits.
        PartyMemberFacts const* victim = RescueValue::LooseVictim(world, e);
        if (!victim || victim->isPet || victim->role != ROLE_RANGE_DPS || plan.area.CastBy(victim->guid))
            return 0.0f;
        auto const taunt = std::find_if(tank.taunts.begin(), tank.taunts.end(),
                                        [spellId](TauntAbility const& t) { return t.spellId == spellId; });
        if (taunt == tank.taunts.end() || !taunt->ready || taunt->holdSec > 0.0f || !e.InSightOf(tank.guid))
            return 0.0f;
        TauntWindow::Window const w = TauntWindow::Of(e, *victim, tank, *taunt);
        if (w.reachLeftSec <= 0.0f)
            return 0.0f;
        float const sec = std::min({ w.arriveSec, w.reachLeftSec, WAIT_MAX_SEC }) - WAIT_LEAD_SEC;
        if (sec < WAIT_MIN_SEC)
            return 0.0f;
        float const added = TauntWindow::ThreatGain(w, sec);
        if (added <= 0.0f || added < WAIT_MIN_GAIN_SHARE * w.threatNow)
            return 0.0f;
        if (gain)
            *gain = added;
        return sec;
    }

    void RescueAssigner::Offer(WorldModel const& world, TeamPlan const& plan, std::vector<DutyNeed>& out) const
    {
        if (!world.HasPartyEnemy())
            return;

        std::vector<PartyMemberFacts const*> tanks;
        for (PartyMemberFacts const& m : world.party)
            if (m.isBot && !m.isPet && m.CanAct() && Tanks::IsTank(m))
                tanks.push_back(&m);
        for (EnemyFacts const& e : world.enemies)
        {
            // On a member, or on an ally the party protects (boss doc G3: taunt or threat only).
            PartyMemberFacts const* member = RescueValue::LooseVictim(world, e);
            AllyFacts const* ally = member ? nullptr : RescueValue::LooseAlly(world, e);
            if ((!member && !ally) || !plan.MayEngage(ObjectGuid(), e.guid))
                continue;
            LooseEnemy::Victim const victim = member ? LooseEnemy::Victim(*member) : LooseEnemy::Victim(*ally);
            ObjectGuid const victimGuid = victim.Guid();
            // Doctrine (OffTank.h): on the off-tank holding it, it is held.
            if (plan.doctrine.OffTankHolds(victimGuid, e.guid))
                continue;
            // Doctrine (RoleStamps.h): a self-destruct dies anyway, nobody takes it; NoTaunt (a
            // trap swarm, taunt immune, a totem): no single target taunt (winning it back with
            // threat, area threat: still).
            if (plan.doctrine.Has(e.guid, STAMP_SELF_DESTRUCT))
                continue;
            // Doctrine NoHold (fodder, a trap swarm: TacticalDoctrine.h): the tank need not hold
            // it, area spells and quick hitters kill it where it is (rivendare-20261129-151545:
            // the tank walked off with Baron to win back a skeleton on the healer and pulled the
            // boss's Unholy Aura onto the healer).
            if (plan.doctrine.Has(e.guid, STAMP_NO_HOLD))
                continue;
            // A bot that wins the fight with it alone (Perception/Forecast/SoloFight.h, user
            // 2026-12-02: "then the tank need not take it"). A player is still rescued: he may
            // not play it out.
            if (member && member->isBot && !member->isPet && SoloFight::Wins(world, *member, e, SoloFight::KEEP_MARGIN))
            {
                if (Trace::On())
                    Trace::Emit("rescue", Trace::Format("loose %s on %s: it wins alone, no rescue", Trace::Guid(e.guid).c_str(),
                        Trace::Guid(member->guid).c_str()), "{}");
                continue;
            }
            // Doctrine (Stragglers.h): standing back and not hurting its victim enough for the
            // tank's going: the damage dealers' (user 2026-11-13).
            if (plan.doctrine.Has(e.guid, STAMP_DPS_ONLY))
                continue;
            bool const noTaunt = plan.doctrine.Has(e.guid, STAMP_NO_TAUNT);
            float const enemyDps = RescueValue::NextTauntDps(world, e.guid);

            DutyNeed need;
            need.kind = DutyKind::Rescue;
            need.target = e.guid;
            need.now = true;
            need.blockedBy = { { DutyKeyKind::EnemyHandled, e.guid }, { DutyKeyKind::Saved, victimGuid } };
            need.marks = { { DutyKeyKind::EnemyHandled, e.guid }, { DutyKeyKind::LooseTaken, victimGuid } };
            need.reason = ally ? "enemy on a protected ally" : "loose enemy";
            // Doctrine HoldPile (Area tactic, TankJob): the tank protects the area caster (the
            // area phase of this refresh's situation step). Which way (taunt, threat, its own
            // threat drop) is still the points'; that it is done first is the doctrine's: Urgent.
            bool const protects = plan.doctrine.tankJob == TankJob::HoldPile &&
                                  plan.area.CastBy(victimGuid);
            if (protects)
            {
                need.detail |= DETAIL_URGENT;
                need.reason = "loose enemy on the area caster (doctrine: protect it)";
            }
            // The area phase counts on the tanks' taunts for the enemies it turns (AreaPhase,
            // this refresh's situation step): a taunt spent outside its area pays that.
            float const areaReserve = plan.area.TauntReserveOutside(e.guid);
            // Calculation trace: every way tried and its points, the ones that do not pay too
            // (rivendare-20261129-011514: a Sentry on the rogue for 12 s, the tank's Taunt
            // ready, and no rescue need at all; nothing told why).
            std::string tried;
            auto const note = [&tried](ObjectGuid bot, uint32 spellId, char const* why, float benefit, float cost)
            {
                if (!Trace::On())
                    return;
                tried += Trace::Format("%s{\"bot\":\"%s\",\"spell\":%u,\"why\":\"%s\",\"b\":%.2f,\"c\":%.2f}",
                    tried.empty() ? "" : ",", Trace::Guid(bot).c_str(), spellId, why, benefit, cost);
            };
            auto const add = [&](ObjectGuid bot, uint32 spellId, RescueValue::Option o)
            {
                if (spellId && bot != victimGuid)
                    o.cost += areaReserve;
                note(bot, spellId, o.Net() > 0.0f ? "pays" : "does not pay", o.benefit, o.cost);
                if (o.Net() <= 0.0f)
                    return;
                DutyCandidate c;
                c.bot = bot;
                c.spellId = spellId;
                c.rank = o.Net() + (WasGiven(plan, bot, e.guid, spellId) ? STICKY_POINTS : 0.0f);
                c.value = c.rank;
                c.valued = true;
                need.candidates.push_back(c);
                need.points = std::max(need.points, o.Net());
                if (o.urgent)
                    need.detail |= DETAIL_URGENT;
            };

            for (PartyMemberFacts const* tank : tanks)
            {
                float const distance = PackResolver::Distance(tank->pos, e.pos);
                if (distance > TANK_REACH)
                {
                    note(tank->guid, 0, "out of reach", 0.0f, 0.0f);
                    continue;
                }
                float const tankRate = LooseEnemy::TankRate(world, tank->guid);
                // On the hard line (RouteFact::safeTight, 2026-11-15, stockade-20261115-010336: the
                // player pulled a cell, the opposite cell's margin closed the door to the tank for
                // 14 s while the rogue walked in on the hard line and the player nearly died). A
                // member is being hit: the comfort margin is not worth that.
                bool const walkBlocked = tank->victim != e.guid && distance > MELEE_REACH + e.boundingRadius &&
                                         RouteRisk::Blocked(world, *tank, e, true);
                if (!walkBlocked)
                    add(tank->guid, 0, RescueValue::Threat(world, e, victim, *tank, tankRate, distance));
                else
                    note(tank->guid, 0, "walk blocked", 0.0f, 0.0f);
                for (TauntAbility const& t : tank->taunts)
                {
                    if (noTaunt)
                        break;
                    if (walkBlocked && distance - e.boundingRadius > t.maxRange)
                    {
                        note(tank->guid, t.spellId, "walk blocked, out of its range", 0.0f, 0.0f);
                        continue;
                    }
                    if (!t.ready || !e.InSightOf(tank->guid))
                    {
                        note(tank->guid, t.spellId, !t.ready ? "not ready" : "out of sight", 0.0f, 0.0f);
                        continue;
                    }
                    RescueValue::Option o = RescueValue::Taunt(world, e, victim, *tank, t, tankRate, distance, enemyDps);
                    // Kept for an enemy on this tank about to wipe its threat (Knock Away).
                    o.cost += RescueValue::WipeReserve(world, *tank, t, e.guid);
                    add(tank->guid, t.spellId, o);
                }
            }

            // A free off-tank (OffTank.h, user 2026-11-15: the hunter's pet): no taunt, it wins the
            // enemy with threat; once the enemy hits it, the doctrine keeps it there.
            if (OffTank::MayTake(plan.doctrine, e))
                for (PartyMemberFacts const& h : world.party)
                {
                    if (h.guid == victimGuid || !OffTank::IsFree(world, plan.doctrine, h))
                        continue;
                    float const distance = PackResolver::Distance(h.pos, e.pos);
                    if (distance > TANK_REACH)
                        continue;
                    add(h.guid, 0, RescueValue::Threat(world, e, victim, h, LooseEnemy::TankRate(world, h.guid), distance));
                }

            // The victim's own threat drops (Fade, Feint, Cower, Feign Death, Vanish): only now
            // that the enemy hits it (user 2026-11-14: not while it is merely close to the
            // holder's threat, that is ThreatRoom's stop / switch).
            // A bot's pet too (Cower, WorldModelBuilder's pet facts): its owner has it cast.
            if (member && (member->isBot || member->isPet))
                for (ThreatDropAbility const& a : member->threatDrops)
                    add(member->guid, a.spellId, RescueValue::ThreatDrop(world, e, *member, a));

            if (Trace::On())
                Trace::Emit("rescue", Trace::Format("loose %s on %s: %u that pay%s", Trace::Guid(e.guid).c_str(),
                        Trace::Guid(victimGuid).c_str(), uint32(need.candidates.size()), tanks.empty() ? ", no tank bot" : ""),
                    "{\"tried\":[" + tried + "]}");
            if (!need.candidates.empty())
                out.push_back(std::move(need));
        }

        // 2. Members about to die (Perception/Values/SurvivalValue.h): one spell to keep each alive.
        // No healer bot that can act (a real player heals, or nobody): the spare healers' heals
        // count too (header "Backup heals").
        bool const backupHeals = std::none_of(world.party.begin(), world.party.end(), [](PartyMemberFacts const& h)
            { return h.isBot && !h.isPet && h.CanAct() && h.HealsTeam(); });
        for (PartyMemberFacts const& m : world.party)
        {
            // Pets: only one that holds enemies for the party (an off-tank, user 2026-11-15:
            // the hunter's pet is half a tank); another pet's death costs a revive, not the fight.
            if ((m.isPet && !m.canOffTank) || !m.alive)
                continue;
            SurvivalValue::Danger const danger = SurvivalValue::Of(world, m);
            if (!danger.InDanger())
                continue;
            DutyNeed need;
            need.kind = DutyKind::Save;
            need.target = m.guid;
            need.now = true;
            need.detail = DETAIL_URGENT;
            need.reason = "about to die";
            need.blockedBy = { { DutyKeyKind::LooseTaken, m.guid } };
            need.marks = { { DutyKeyKind::Saved, m.guid } };
            std::vector<bool> consumable;   // per candidate
            for (PartyMemberFacts const& b : world.party)
            {
                // Bots, and bots' pets (Shell Shield on itself: the owner has it cast).
                if (!b.isBot && !b.isPet)
                    continue;
                for (SurvivalAbility const& a : b.survival)
                {
                    RescueValue::Option const o = SurvivalValue::Save(world, m, danger, b, a);
                    if (o.Net() <= 0.0f)
                        continue;
                    DutyCandidate c;
                    c.bot = b.guid;
                    c.spellId = a.spellId;
                    // Consumables (healthstone, healing potion) after every spell that pays
                    // (user 2026-11-15): only when no bot with one is free.
                    c.rank = a.itemId ? o.Net() - CONSUMABLE_RANK_OFFSET : o.Net();
                    c.value = o.Net();
                    c.valued = true;
                    need.candidates.push_back(c);
                    consumable.push_back(a.itemId != 0);
                    need.points = std::max(need.points, o.Net());
                }
            }
            // Backup heals (header): no healer bot, the spare healers' best heal that lands in time.
            if (backupHeals)
                for (PartyMemberFacts const& b : world.party)
                {
                    if (!b.isBot || b.isPet || !b.CanAct() || b.spareHealRates.empty() || Tanks::IsTank(b))
                        continue;
                    RescueValue::Option best;
                    uint32 bestSpell = 0;
                    for (HealRate const& r : b.spareHealRates)
                    {
                        RescueValue::Option const o = SurvivalValue::SaveByHeal(world, m, danger, b, r);
                        if (o.Net() > best.Net())
                        {
                            best = o;
                            bestSpell = r.spellId;
                        }
                    }
                    if (!bestSpell || best.Net() <= 0.0f)
                        continue;
                    DutyCandidate c;
                    c.bot = b.guid;
                    c.spellId = bestSpell;
                    c.rank = best.Net();
                    c.value = best.Net();
                    c.valued = true;
                    need.candidates.push_back(c);
                    consumable.push_back(false);
                    need.points = std::max(need.points, best.Net());
                }
            // The same rule for the allocator's totals: a consumable is worth less than every
            // spell candidate, so it only wins when the spell bots are worth more elsewhere.
            float lowestSpell = std::numeric_limits<float>::max();
            for (size_t i = 0; i < need.candidates.size(); ++i)
                if (!consumable[i])
                    lowestSpell = std::min(lowestSpell, need.candidates[i].value);
            for (size_t i = 0; i < need.candidates.size(); ++i)
                if (consumable[i])
                    need.candidates[i].value = std::min(need.candidates[i].value, lowestSpell - CONSUMABLE_VALUE_GAP);
            if (!need.candidates.empty())
                out.push_back(std::move(need));
        }
    }

    void RescueAssigner::Apply(WorldModel const& world, std::vector<DutyResult> const& results, TeamPlan& plan) const
    {
        std::vector<RescueDuty> rescues;
        for (DutyResult const& r : results)
        {
            if (r.kind == DutyKind::Save && !r.primary.IsEmpty())
            {
                RescueDuty d;
                d.victim = r.target;
                d.bot = r.primary;
                d.spellId = r.primarySpellId;
                d.points = r.points;
                d.urgent = true;
                d.way = RescueWay::Save;
                rescues.push_back(d);
                continue;
            }
            if (r.kind != DutyKind::Rescue || r.primary.IsEmpty())
                continue;
            EnemyFacts const* e = world.FindEnemy(r.target);
            if (!e)
                continue;
            RescueDuty d;
            d.enemy = r.target;
            d.victim = e->victim;
            d.bot = r.primary;
            d.spellId = r.primarySpellId;
            d.points = r.points;
            d.urgent = (r.detail & DETAIL_URGENT) != 0;
            if (!d.spellId)
                d.way = RescueWay::Threat;
            else if (d.bot == d.victim)
                d.way = RescueWay::ThreatDrop;
            else
            {
                d.way = RescueWay::Taunt;
                if (PartyMemberFacts const* tank = world.FindMember(d.bot))
                {
                    float const wait = TauntWaitSec(world, plan, *e, *tank, d.spellId, d.urgent, &d.waitGain);
                    if (wait > 0.0f)
                        d.waitUntilMs = world.refreshedAtMs + uint32(wait * 1000.0f);
                }
            }
            rescues.push_back(d);
        }
        plan.rescues = std::move(rescues);
    }

    void RescueAssigner::Clear(TeamPlan& plan) const
    {
        plan.rescues.clear();
    }
}
