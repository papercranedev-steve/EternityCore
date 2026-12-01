/*
 * .partybot ai [subcommand]   GM debug commands for the Commander.
 *
 *   .partybot ai                     status
 *   .partybot ai on | off            enable / disable the whole Commander
 *   .partybot ai debugsay [on|off]   debug speech: bots say decisions and notes in party chat (BotSpeech.h), runtime only
 *   .partybot ai interval <ms>       bot AI update interval (100-5000), runtime only
 *   .partybot ai stats [reset]       cost of PartyBotAI::UpdateAI ticks
 *   .partybot ai modules             list behavior modules
 *   .partybot ai module <id> on|off  toggle one module
 *   .partybot ai reload              re-read PartyBot.Commander.* (run .reload config first
 *                                    if mangosd.conf was edited)
 *   .partybot ai reload overrides    re-read custom_partybot_*_override, clear profile cache
 *   .partybot ai bot [n]             state of the selected bot and its last n arbiter decisions
 *   .partybot ai profile             selected creature's profile (melee, spells, on-hit debuffs)
 *   .partybot ai spell <id> [level]  one spell's profile and amounts at a caster level
 *   .partybot ai rates               fight-wide rates and value units of your party
 *   .partybot ai control             bots' crowd control spells and what each is worth now (ControlValue.h)
 *   .partybot ai threat              enemies of your party: victim, threat, headroom per member
 *   .partybot ai threat watch [off|target|all]   addon threat meter feed (ThreatFeed.h)
 *   .partybot ai packs               out-of-combat packs within PACK_SCAN_RADIUS (80 yards)
 *   .partybot ai field               position field (PositionField.h): size, build cost, the
 *                                    cell you stand on and each member's grid walk to it
 *   .partybot ai wayin               the way you came into this dungeon (WayIn.h): points, length,
 *                                    and each member's walk back to the door along it
 *   .partybot ai plan                team plan: pull state, focus and intercepts, interrupt abilities and duties
 *   .partybot ai ready               who is not ready to pull (hp, mana, distance, dead)
 *   .partybot ai pull [now|cancel]   bots plan and pull your selection's pack (or the nearest
 *                                    hostile pack) once everyone is ready; "now" skips the wait
 *   .partybot ai pullmethod [auto|ranged|melee]   how the tank opens your pulls and clears
 *                                    (PullMethod.h); no argument shows it
 *   .partybot ai clear [r] [n]       pull every pack within r yards one after another (at most
 *                                    n mobs per pull), waiting until ready in between; "clear stop"
 *   .partybot ai push [r] [n]        dungeon only: the tank leads, clears every pack within r
 *                                    yards, walks on to the next living creature and clears
 *                                    again (PushPlanner.h); bosses are yours; "push stop"
 *   .partybot ai guide [off]         the party follows the selected party bot out of combat
 *                                    instead of you (Guide.h); no selection: show, "off": you again
 *   .partybot ai retreat [stop]      whole party stops attacking and runs to a point out of every
 *                                    enemy's threat area until they give up; in a dungeon out
 *                                    through the door along the way in (also when you run away
 *                                    yourself: RunAwayAssigner)
 *   .partybot ai healsim <n> [name]  predicted threat if the healer heals your selection for n
 *
 * GM commands run on the world thread while map threads are idle (MapManager::Update
 * waits for all maps), so reading world models and units here is safe.
 */

#include "Chat.h"
#include "Player.h"
#include "TeamBotAI.h"
#include "Commander/CommanderMgr.h"
#include "Commander/BotDirectives.h"
#include "Commander/PartyCommander.h"
#include "Commander/Perception/Forecast/ThreatView.h"
#include "Commander/Perception/Profiles/SpellTags.h"
#include "Commander/Coordination/Situation/Pull/PullPlanner.h"
#include "Commander/Coordination/Situation/ClearPlanner.h"
#include "Commander/Coordination/Situation/Guide.h"
#include "Commander/Coordination/Situation/PushPlanner.h"
#include "Commander/Coordination/Situation/RetreatPlanner.h"
#include "Commander/Coordination/Doctrine/TacticalDoctrine.h"
#include "Commander/Coordination/Doctrine/HealerDamage.h"
#include "Commander/Coordination/Doctrine/Battlefield.h"
#include "Commander/Commands/ProfileCommands.h"
#include "Commander/Perception/Spatial/PositionField.h"
#include "Commander/Perception/Spatial/PackResolver.h"
#include "Commander/Perception/Spatial/WayIn.h"
#include "Commander/Perception/WorldModelBuilder.h"
#include "Creature.h"
#include <algorithm>
#include <cstdlib>
#include "SpellMgr.h"
#include "Group.h"
#include "Map.h"
#include "ObjectMgr.h"
#include "Timer.h"
#include <cmath>
#include <cstring>

namespace
{
    std::string NameOf(Map* map, ObjectGuid guid)
    {
        if (guid.IsEmpty())
            return "-";
        if (Unit* unit = map->GetUnit(guid))
            return unit->GetName();
        return guid.GetString();
    }

    std::string Num(float value)
    {
        if (std::isinf(value))
            return value > 0 ? "inf" : "-inf";
        char buf[32];
        snprintf(buf, sizeof(buf), "%.0f", value);
        return buf;
    }

    char const* PackSourceName(Commander::PackSource source)
    {
        switch (source)
        {
            case Commander::PackSource::Database: return "db";
            case Commander::PackSource::Distance: return "dist";
            case Commander::PackSource::Mixed:    return "db+dist";
        }
        return "?";
    }

    std::shared_ptr<Commander::PartyCommander> CommanderFor(ChatHandler* handler, Player* player)
    {
        std::shared_ptr<Commander::PartyCommander> commander = sCommanderMgr.FindCommander(player);
        if (!commander)
            handler->SendSysMessage("No commander for your party on this map (no party bot here, or Commander is off).");
        return commander;
    }

    void ShowAge(ChatHandler* handler, Commander::WorldModel const& world)
    {
        handler->PSendSysMessage("World model v%u, refreshed %u ms ago, packs %u ms ago",
            world.version,
            WorldTimer::getMSTimeDiffToNow(world.refreshedAtMs),
            WorldTimer::getMSTimeDiffToNow(world.packsRefreshedAtMs));
    }

    // .partybot ai threat
    bool ShowThreat(ChatHandler* handler, Player* player)
    {
        auto commander = CommanderFor(handler, player);
        if (!commander)
            return false;

        Commander::WorldModel const& world = commander->GetWorld();
        Map* map = player->GetMap();
        ShowAge(handler, world);
        if (world.enemies.empty())
        {
            handler->SendSysMessage("No enemies.");
            return true;
        }

        uint32 shown = 0;
        for (Commander::EnemyFacts const& e : world.enemies)
        {
            if (++shown > 8)
            {
                handler->PSendSysMessage("... %u more", uint32(world.enemies.size() - 8));
                break;
            }

            ObjectGuid closest;
            float const lead = Commander::ThreatView::VictimLead(e, &closest);
            handler->PSendSysMessage("|cffffcc00%s|r %.0f%%%s%s -> %s (%s) for %.1fs, lead %s (%s)",
                NameOf(map, e.guid).c_str(), e.healthPct,
                e.crowdControlled ? " [CC]" : "",
                e.castingSpellId ? " [casting]" : "",
                NameOf(map, e.victim).c_str(), Num(e.victimThreat).c_str(),
                WorldTimer::getMSTimeDiffToNow(e.victimSinceMs) / 1000.0f,
                Num(lead).c_str(), NameOf(map, closest).c_str());

            for (Commander::ThreatEntry const& t : e.threat)
            {
                if (!t.partySide)
                    continue;
                handler->PSendSysMessage("    %s: %s (%s/s)%s, %s, headroom %s",
                    NameOf(map, t.guid).c_str(), Num(t.threat).c_str(), Num(t.threatPerSec).c_str(),
                    t.onList ? "" : " (not on list)",
                    t.inMeleeReach ? "melee 110%" : "ranged 130%",
                    Num(Commander::ThreatView::Headroom(e, t.guid)).c_str());
            }
        }
        return true;
    }

    // .partybot ai threat watch [off|target|all]   (no argument = target)
    // Replies PBOK;;threatwatch;<mode> for the addon's threat window.
    bool SetThreatWatch(ChatHandler* handler, Player* player, char const* arg)
    {
        Commander::ThreatWatch mode = Commander::ThreatWatch::Target;
        if (arg && !strcmp(arg, "off"))
            mode = Commander::ThreatWatch::Off;
        else if (arg && !strcmp(arg, "all"))
            mode = Commander::ThreatWatch::All;
        else if (arg && strcmp(arg, "target"))
        {
            handler->SendSysMessage("Usage: .partybot ai threat watch [off|target|all]");
            return false;
        }
        sCommanderMgr.SetThreatWatch(player->GetObjectGuid(), mode);
        handler->PSendSysMessage("PBOK;;threatwatch;%s", Commander::ThreatWatchName(mode));
        return true;
    }

    // .partybot ai pullmethod [auto|ranged|melee]   (no argument = show)
    // Replies PBOK;;pullmethod;<method> for the addon's pull method button.
    bool SetPullMethod(ChatHandler* handler, Player* player, char const* arg)
    {
        Commander::PullMethod method = sCommanderMgr.GetPullMethod(player->GetObjectGuid());
        if (arg && !Commander::ParsePullMethod(arg, method))
        {
            handler->SendSysMessage("Usage: .partybot ai pullmethod [auto|ranged|face|melee]");
            return false;
        }
        if (arg)
            sCommanderMgr.SetPullMethod(player->GetObjectGuid(), method);
        // Indexed by PullMethod.
        static char const* const meaning[] = {
            "the tank decides (walks in; shoots or face pulls when that brings fewer or the pack is brought back)",
            "the tank shoots whenever it has a ranged pull",
            "the tank always walks in",
            "the tank stands where the target sees it and lets it come",
        };
        handler->PSendSysMessage("Pull method: %s, %s.", Commander::PullMethodName(method), meaning[uint8(method)]);
        handler->PSendSysMessage("PBOK;;pullmethod;%s", Commander::PullMethodName(method));
        return true;
    }

    // .partybot ai pullplace [auto|corner]   (no argument = show)
    // Replies PBOK;;pullplace;<place> for the addon's fight place button.
    bool SetPullPlace(ChatHandler* handler, Player* player, char const* arg)
    {
        Commander::PullPlace place = sCommanderMgr.GetPullPlace(player->GetObjectGuid());
        if (arg && !Commander::ParsePullPlace(arg, place))
        {
            handler->SendSysMessage("Usage: .partybot ai pullplace [auto|corner]");
            return false;
        }
        if (arg)
            sCommanderMgr.SetPullPlace(player->GetObjectGuid(), place);
        handler->PSendSysMessage("Fight place: %s, %s.", Commander::PullPlaceName(place),
            place == Commander::PullPlace::Corner
                ? "the tank always takes the pack round a corner, out of the pulled enemies' sight"
                : "where the pack stands, brought back, or round a corner when the fight looks hard and an enemy casts or shoots");
        handler->PSendSysMessage("PBOK;;pullplace;%s", Commander::PullPlaceName(place));
        return true;
    }

    // .partybot ai pullstance [active|passive]   (no argument = show; the choice is saved)
    // Replies PBOK;;pullstance;<stance>.
    bool SetPullStance(ChatHandler* handler, Player* player, char const* arg)
    {
        Commander::PullStance stance = sCommanderMgr.GetPullStance(player->GetObjectGuid());
        if (arg && !Commander::ParsePullStance(arg, stance))
        {
            handler->SendSysMessage("Usage: .partybot ai pullstance [active|passive]");
            return false;
        }
        if (arg)
            sCommanderMgr.SetPullStance(player->GetObjectGuid(), stance);
        handler->PSendSysMessage("Pull stance: %s, %s.", Commander::PullStanceName(stance),
            stance == Commander::PullStance::Active
                ? "the tank pulls nearby packs on its own while the party is idle (needs a tank bot)"
                : "the party fights what you start");
        handler->PSendSysMessage("PBOK;;pullstance;%s", Commander::PullStanceName(stance));
        return true;
    }

    char const* PullPhaseName(Commander::PullPhase phase)
    {
        switch (phase)
        {
            case Commander::PullPhase::None:      return "none";
            case Commander::PullPhase::WaitReady: return "waiting for ready";
            case Commander::PullPhase::Approach:  return "tank approaching";
            case Commander::PullPhase::Return:    return "tank returning";
            case Commander::PullPhase::Settle:    return "tank building threat";
        }
        return "?";
    }

    std::string SpellName(uint32 spellId)
    {
        if (!spellId)
            return "-";
        if (SpellEntry const* spell = sSpellMgr.GetSpellEntry(spellId))
            return spell->SpellName[0];
        return std::to_string(spellId);
    }

    // .partybot ai plan
    bool ShowPlan(ChatHandler* handler, Player* player)
    {
        auto commander = CommanderFor(handler, player);
        if (!commander)
            return false;

        Commander::WorldModel const& world = commander->GetWorld();
        Commander::TeamPlan const& plan = commander->GetPlan();
        Map* map = player->GetMap();
        handler->PSendSysMessage("Team plan v%u", plan.version);

        // Roles (Perception/Tanks.h, RoleAssigner): what each member plays and can do.
        handler->SendSysMessage("Roles (tank / heal / melee / ranged):");
        for (Commander::PartyMemberFacts const& m : world.party)
        {
            if (m.isPet)
                continue;
            static char const* const names[] = { "auto", "melee", "ranged", "tank", "healer" };
            char const* role = m.role < sizeof(names) / sizeof(names[0]) ? names[m.role] : "?";
            // Coverage (RoleAssigner): hold / heal / damage, "+" = added because nobody else had it.
            std::string functions;
            if (Commander::MemberCover const* c = plan.coverage.Find(m.guid))
            {
                static struct { Commander::TeamFunction bit; char const* name; } const kinds[] = {
                    { Commander::FUNCTION_HOLD, "hold" }, { Commander::FUNCTION_HEAL, "heal" },
                    { Commander::FUNCTION_DAMAGE, "damage" } };
                for (auto const& k : kinds)
                    if (c->functions & k.bit)
                        functions += std::string(functions.empty() ? "" : " ") + ((c->added & k.bit) ? "+" : "") + k.name;
                if (c->added)
                    functions += std::string(" (") + c->reason + ")";
            }
            handler->PSendSysMessage("    %s: %s%s%s  %.2f / %.2f / %.2f / %.2f  [%s]", NameOf(map, m.guid).c_str(), role,
                m.roleLocked ? " (locked)" : "", m.isBot ? "" : " (player)", m.cap.tank, m.cap.heal, m.cap.melee, m.cap.ranged,
                functions.c_str());
        }
        if (plan.coverage.noHolder)
            handler->SendSysMessage("    nobody holds: each member takes the enemies that hit it");

        // Healer damage tiers (Doctrine/HealerDamage.h).
        if (!plan.healerDamage.healers.empty())
        {
            handler->PSendSysMessage("Healer damage (0 none / 1 free / 2 spare / 3 full)%s:",
                plan.healerDamage.hard ? ", forecast hard" : "");
            for (Commander::HealerDamageDuty const& d : plan.healerDamage.healers)
                handler->PSendSysMessage("    %s: %u %s%s%s (%s)", NameOf(map, d.bot).c_str(), uint32(d.tier),
                    Commander::HealerDamageAssigner::Name(d.tier), d.melee ? ", melee" : "",
                    d.noReserve ? ", no reserve" : "", d.reason);
        }

        handler->SendSysMessage("Interrupters:");
        for (Commander::PartyMemberFacts const& m : world.party)
        {
            if (m.interrupts.empty())
                continue;
            std::string list;
            for (Commander::InterruptAbility const& a : m.interrupts)
            {
                if (!list.empty())
                    list += ", ";
                list += SpellName(a.spellId) + (a.ready ? "" : " (cd)");
            }
            handler->PSendSysMessage("    %s: %s", NameOf(map, m.guid).c_str(), list.c_str());
        }

        if (plan.pull.phase != Commander::PullPhase::None)
            handler->PSendSysMessage("Pull: %s, %s -> %s, %u expected, phase for %.1fs",
                plan.pull.awaitArrival ? "tank waiting for the pack" : PullPhaseName(plan.pull.phase),
                NameOf(map, plan.pull.tank).c_str(), NameOf(map, plan.pull.target).c_str(),
                uint32(plan.pull.expected.size()), WorldTimer::getMSTimeDiffToNow(plan.pull.phaseSinceMs) / 1000.0f);
        if (plan.pull.phase != Commander::PullPhase::None && !plan.pull.placeWhy.empty())
            handler->PSendSysMessage("    fight place: %s (%s)",
                plan.pull.returnToSpot ? "bring back" : plan.pull.corner ? "corner" : "here", plan.pull.placeWhy.c_str());
        if (plan.pull.phase == Commander::PullPhase::None)
            handler->SendSysMessage("Pull: none");
        if (plan.clear.active)
            handler->PSendSysMessage("Clear: running, %.0f yd%s, max %u mobs (0 = by the fight estimate), %u packs done, %u skipped",
                plan.clear.radius, plan.clear.frontOnly ? " (in front of you only)" : "", plan.clear.maxMobs,
                plan.clear.cleared, plan.clear.skippedPacks);
        if (plan.retreat.active)
            handler->PSendSysMessage("Retreat%s%s: to (%.1f, %.1f, %.1f), %.0f yd from you, for %.1fs, %u enemies left",
                plan.retreat.toDoor ? " out through the door" : "", plan.retreat.automatic ? " (you ran)" : "",
                plan.retreat.point.x, plan.retreat.point.y, plan.retreat.point.z,
                player->GetDistance(plan.retreat.point.x, plan.retreat.point.y, plan.retreat.point.z),
                WorldTimer::getMSTimeDiffToNow(plan.retreat.startedMs) / 1000.0f, uint32(world.enemies.size()));

        // Wipe protection (WipeAssigner).
        if (plan.wipe.active)
        {
            std::string revivers, hiders;
            for (ObjectGuid g : plan.wipe.revivers)
                revivers += (revivers.empty() ? "" : ", ") + NameOf(map, g);
            for (Commander::WipeHider const& h : plan.wipe.hiders)
                hiders += (hiders.empty() ? "" : ", ") + NameOf(map, h.bot);
            handler->PSendSysMessage("Wipe called (%s) %.1fs ago: rise and resurrect: %s; Soulstone: %s; hide: %s",
                plan.wipe.why.c_str(), WorldTimer::getMSTimeDiffToNow(plan.wipe.sinceMs) / 1000.0f,
                revivers.empty() ? "nobody" : revivers.c_str(),
                plan.wipe.stoneBy.IsEmpty() ? "-" : (NameOf(map, plan.wipe.stoneBy) + " -> " + NameOf(map, plan.wipe.stoneOn)).c_str(),
                hiders.empty() ? "nobody" : hiders.c_str());
        }

        // Contingencies (CrisisAssigner): every option with its forecast, * = best.
        if (plan.crisis.lost)
        {
            handler->PSendSysMessage("Crisis: %s%s for %.1fs",
                (plan.crisis.lost & Commander::CRISIS_TANK) ? "tank down " : "",
                (plan.crisis.lost & Commander::CRISIS_HEALER) ? "healer down " : "",
                WorldTimer::getMSTimeDiffToNow(plan.crisis.sinceMs) / 1000.0f);
            for (size_t i = 0; i < plan.crisis.options.size(); ++i)
            {
                Commander::CrisisOption const& o = plan.crisis.options[i];
                std::string healers;
                for (ObjectGuid g : o.healers)
                    healers += (healers.empty() ? "" : ", ") + NameOf(map, g);
                handler->PSendSysMessage("  %s%s%s%s: %s, %s",
                    int(i) == plan.crisis.best ? "* " : "  ",
                    o.standIn.IsEmpty() ? "tank as is" : (NameOf(map, o.standIn) + " " + Commander::StandIn::Describe(o.way)).c_str(),
                    healers.empty() ? "" : " + heals: ", healers.c_str(),
                    o.bearable ? "bearable" : "NOT bearable", o.forecast.c_str());
            }
        }

        // Focus and intercepts (FocusAssigner). Score = harm rate / kill time.
        if (plan.focus.enemy.IsEmpty())
            handler->SendSysMessage("Focus: none");
        else
            handler->PSendSysMessage("Focus: |cffffcc00%s|r score %.3f (%.2f pt/s, kill %.1fs) for %.1fs: %s",
                NameOf(map, plan.focus.enemy).c_str(), plan.focus.score, plan.focus.harmRate, plan.focus.killSec,
                WorldTimer::getMSTimeDiffToNow(plan.focus.sinceMs) / 1000.0f, plan.focus.reason.c_str());
        // Every bot's target (TargetAssigner).
        if (!plan.targets.empty())
        {
            handler->SendSysMessage("Targets:");
            for (Commander::TargetDuty const& d : plan.targets)
            {
                Commander::PartyMemberFacts const* m = world.FindMember(d.bot);
                bool const already = m && m->victim == d.enemy;
                if (d.forced)
                    handler->PSendSysMessage("    %s -> |cffffcc00%s|r (%s, must)%s", NameOf(map, d.bot).c_str(),
                        NameOf(map, d.enemy).c_str(), d.reason, already ? "" : " switching");
                else
                    handler->PSendSysMessage("    %s -> |cffffcc00%s|r (%s, %.1f - %.1f pt%s) for %.1fs%s",
                        NameOf(map, d.bot).c_str(), NameOf(map, d.enemy).c_str(), d.reason, d.benefit, d.cost,
                        d.urgent ? ", urgent" : "", WorldTimer::getMSTimeDiffToNow(d.sinceMs) / 1000.0f,
                        already ? "" : " switching");
            }
        }
        if (!plan.orders.attack.IsEmpty())
            handler->PSendSysMessage("Order: attack |cffffcc00%s|r%s", NameOf(map, plan.orders.attack).c_str(),
                plan.orders.attackTanksOnly ? " (tanks)" : "");
        for (ObjectGuid const& g : plan.orders.leaveAlone)
            handler->PSendSysMessage("Order: leave |cffffcc00%s|r alone", NameOf(map, g).c_str());
        // Constraints in force (TeamPlan, directive types doc): the arbiter drops proposals breaking them.
        if (plan.patrolGuard.active)
            for (ObjectGuid const& g : plan.patrolGuard.avoid)
                handler->PSendSysMessage("Constraint: nobody engages |cffffcc00%s|r (in a patrol's path, except its interceptor)",
                    NameOf(map, g).c_str());
        // Where the tank keeps the pile (FightSpotAssigner).
        if (plan.fightSpot.moving)
            handler->PSendSysMessage("Fight spot: %s moves the fight (%.1f - %.1f pt): %s",
                NameOf(map, plan.fightSpot.tank).c_str(), plan.fightSpot.benefit, plan.fightSpot.cost,
                plan.fightSpot.why.c_str());
        else if (plan.fightSpot.planned && !plan.fightSpot.plannedSpots.empty())
            handler->PSendSysMessage("Fight spot: planned %.0f yd from the pull's spot (%.1f - %.1f pt): %s",
                Commander::PackResolver::Distance(plan.fightSpot.plannedFor, plan.fightSpot.plannedSpots.front()),
                plan.fightSpot.plannedBenefit, plan.fightSpot.plannedCost, plan.fightSpot.plannedWhy.c_str());
        // Doctrine (TacticalDoctrine): how this fight is fought, the stamps the duties read.
        if (plan.doctrine.phase != Commander::FightPhase::None)
        {
            Commander::DoctrinePlan const& d = plan.doctrine;
            handler->PSendSysMessage("Doctrine: %s, %s for %.1fs (%s)", Commander::TacticalDoctrine::Name(d.phase),
                Commander::TacticalDoctrine::Name(d.tactic),
                d.sinceMs ? WorldTimer::getMSTimeDiffToNow(d.sinceMs) / 1000.0f : 0.0f, d.why.c_str());
            if (d.tankJob != Commander::TankJob::None)
                handler->PSendSysMessage("    main tank: %s", Commander::TacticalDoctrine::Name(d.tankJob));
            if (d.outliers != Commander::OutlierTactic::None)
                handler->PSendSysMessage("    away from the tank: %s (%s)", Commander::TacticalDoctrine::Name(d.outliers),
                    d.outliersWhy.c_str());
            // The holds the fight needs (TacticCheck.h).
            if (!d.holdsWhy.empty())
                handler->PSendSysMessage("    fight check: %s", d.holdsWhy.c_str());
            for (Commander::DoctrineHold const& h : d.holds)
                handler->PSendSysMessage("    hold |cffffcc00%s|r: %s (%.1f points)", NameOf(map, h.enemy).c_str(),
                    h.why.c_str(), h.points);
            // The pull's patrol hold before the patrol comes (PatrolHold.h).
            if (plan.patrolHold.active)
                handler->PSendSysMessage("    patrol hold |cffffcc00%s|r by %s: %s", NameOf(map, plan.patrolHold.patrol).c_str(),
                    NameOf(map, plan.patrolHold.bot).c_str(), plan.patrolHold.why.c_str());
            // The battlefield split (Battlefield.h): each group, its tactic and members.
            for (Commander::DoctrineGroup const& g : d.groups)
            {
                std::string names;
                for (ObjectGuid const& m : g.members)
                    names += (names.empty() ? "" : ", ") + NameOf(map, m);
                handler->PSendSysMessage("    group %s: %s", Commander::Battlefield::Describe(d, g).c_str(), names.c_str());
            }
            for (Commander::DoctrineEnemy const& x : d.enemies)
                handler->PSendSysMessage("    |cffffcc00%s|r: %s", NameOf(map, x.guid).c_str(),
                    Commander::TacticalDoctrine::Describe(x).c_str());
        }
        for (ObjectGuid const& g : plan.protectedEnemies)
            handler->PSendSysMessage("Constraint: no damage on |cffffcc00%s|r (control coming)", NameOf(map, g).c_str());
        for (Commander::EnemyFacts const& e : world.enemies)
            if (e.control.spellId && e.control.breaksOnDamage)
                handler->PSendSysMessage("Constraint: no damage on |cffffcc00%s|r (controlled)", NameOf(map, e.guid).c_str());
        if (plan.ForbidsGapCloser(plan.pull.tank))
            handler->PSendSysMessage("Constraint: %s does not charge (pull)", NameOf(map, plan.pull.tank).c_str());
        if (plan.retreat.active || plan.noRest)
            handler->PSendSysMessage("Constraint: nobody eats or drinks (%s)", plan.retreat.active ? "retreat" : "boss module");
        else if (plan.ForbidsRest(plan.pull.tank))
            handler->PSendSysMessage("Constraint: %s does not eat or drink (on its way to pull)", NameOf(map, plan.pull.tank).c_str());
        if (!plan.intercepts.empty())
        {
            handler->SendSysMessage("Intercepts:");
            for (Commander::InterceptDuty const& d : plan.intercepts)
            {
                handler->PSendSysMessage("    |cffffcc00%s|r: %s (%s, %.1f pt)",
                    NameOf(map, d.enemy).c_str(), NameOf(map, d.bot).c_str(), d.reason, d.points);
                for (Commander::DutyResult const& r : plan.duties)
                    if (r.kind == Commander::DutyKind::Intercept && r.target == d.enemy)
                        for (Commander::DutyPass const& pass : r.passed)
                            handler->PSendSysMessage("        passed over %s: %s", NameOf(map, pass.bot).c_str(),
                                Commander::DutyAllocator::DescribePass(pass, NameOf(map, pass.busyTarget)).c_str());
            }
        }

        if (!plan.dispels.empty())
        {
            handler->SendSysMessage("Dispels:");
            for (Commander::DispelDuty const& d : plan.dispels)
                handler->PSendSysMessage("    %s: %s from |cffffcc00%s|r with %s (%.1f pt%s)",
                    NameOf(map, d.bot).c_str(), SpellName(d.auraSpellId).c_str(), NameOf(map, d.target).c_str(),
                    SpellName(d.spellId).c_str(), d.points, d.control ? ", cannot act" : d.manaCritical ? ", healer mana" : "");
        }

        // Crowd control (CrowdControlAssigner); values per option: .partybot ai control
        if (!plan.controls.empty())
        {
            handler->SendSysMessage("Controls:");
            for (Commander::ControlDuty const& d : plan.controls)
            {
                handler->PSendSysMessage("    %s: %s on |cffffcc00%s|r (%.1f pt%s)",
                    NameOf(map, d.bot).c_str(), SpellName(d.spellId).c_str(), NameOf(map, d.enemy).c_str(),
                    d.points, d.area ? ", area" : "");
                for (Commander::DutyResult const& r : plan.duties)
                    if (r.kind == Commander::DutyKind::CrowdControl && r.target == d.enemy)
                        for (Commander::DutyPass const& pass : r.passed)
                            handler->PSendSysMessage("        passed over %s: %s", NameOf(map, pass.bot).c_str(),
                                Commander::DutyAllocator::DescribePass(pass, NameOf(map, pass.busyTarget)).c_str());
            }
        }

        // Area phase (AreaPhaseAssigner): who casts which area spell, from where, what first.
        for (Commander::AreaCast const& a : plan.area.casts)
        {
            static char const* const steps[] = { "walk to spot", "shield first", "cast", "channelling" };
            handler->PSendSysMessage("Area phase: %s, %s on |cffffcc00%s|r, %s (net %.1f, here %.1f, end costs %.1f, taunts kept %.1f)",
                NameOf(map, a.caster).c_str(), SpellName(a.spellId).c_str(),
                a.centre.IsEmpty() ? "itself" : NameOf(map, a.centre).c_str(), steps[uint8(a.step)],
                a.net, a.netHere, a.endCost, a.tauntReserve);
            if (a.shieldSpellId)
                handler->PSendSysMessage("    first %s (+%.1f)", SpellName(a.shieldSpellId).c_str(), a.shieldGain);
            if (!a.allyShieldBot.IsEmpty())
                handler->PSendSysMessage("    %s puts %s on it (+%.1f)", NameOf(map, a.allyShieldBot).c_str(),
                    SpellName(a.allyShieldSpellId).c_str(), a.allyShieldGain);
        }

        // Team rescue (RescueAssigner): one way off each loose enemy's victim.
        if (!plan.rescues.empty())
        {
            handler->SendSysMessage("Rescues:");
            for (Commander::RescueDuty const& d : plan.rescues)
            {
                char const* way = d.way == Commander::RescueWay::Save ? "keep alive with" :
                                  d.way == Commander::RescueWay::Taunt ? "taunt" :
                                  d.way == Commander::RescueWay::ThreatDrop ? "threat drop" : "win back with threat";
                handler->PSendSysMessage("    |cffffcc00%s|r on %s: %s, %s%s (%.1f pt%s)",
                    d.enemy.IsEmpty() ? "(about to die)" : NameOf(map, d.enemy).c_str(), NameOf(map, d.victim).c_str(), NameOf(map, d.bot).c_str(), way,
                    d.spellId ? (" " + SpellName(d.spellId)).c_str() : "", d.points, d.urgent ? ", urgent" : "");
                if (d.waitUntilMs)
                    handler->PSendSysMessage("        waits %.1f s for its victim's threat (+%.0f expected)",
                        std::max(0, int32(d.waitUntilMs - WorldTimer::getMSTime())) / 1000.0f, d.waitGain);
                for (Commander::DutyResult const& r : plan.duties)
                    if ((r.kind == Commander::DutyKind::Rescue && r.target == d.enemy) ||
                        (r.kind == Commander::DutyKind::Save && d.way == Commander::RescueWay::Save && r.target == d.victim))
                        for (Commander::DutyPass const& pass : r.passed)
                            handler->PSendSysMessage("        passed over %s: %s", NameOf(map, pass.bot).c_str(),
                                Commander::DutyAllocator::DescribePass(pass, NameOf(map, pass.busyTarget)).c_str());
            }
        }

        // Team cooldown budget (DutyReserve): later casts the allocation kept a kick for.
        if (!plan.reserves.empty())
        {
            handler->SendSysMessage("Reserves (later casts, the bots that could stop them, chance it comes in their cooldown):");
            for (Commander::DutyReserve const& r : plan.reserves)
            {
                std::string covers;
                for (Commander::DutyReserve::Cover const& c : r.covers)
                    covers += (covers.empty() ? "" : ", ") + NameOf(map, c.bot) + " " + SpellName(c.spellId) +
                              " " + std::to_string(int(c.share * 100.0f + 0.5f)) + "%";
                handler->PSendSysMessage("    |cffffcc00%s|r %s (%.1f pt): %s",
                    NameOf(map, r.group).c_str(), SpellName(r.spellId).c_str(), r.points, covers.c_str());
            }
        }

        if (plan.interrupts.empty())
        {
            handler->SendSysMessage("No interrupt duties (no enemy has cast an interruptible spell yet).");
            return true;
        }
        handler->SendSysMessage("Interrupt duties:");
        for (Commander::InterruptDuty const& d : plan.interrupts)
        {
            Commander::EnemyFacts const* e = world.FindEnemy(d.enemy);
            std::string cast = "-";
            if (e && e->castingSpellId)
                cast = SpellName(e->castingSpellId) + (e->castInterruptible ? "" : " (not interruptible)");
            else if (e && e->lastCastSpellId)
                cast = "last " + SpellName(e->lastCastSpellId);
            handler->PSendSysMessage("    |cffffcc00%s|r [%s, %s]: %s (%s), backup %s (%s)",
                NameOf(map, d.enemy).c_str(), cast.c_str(),
                Commander::SpellTags::CategoryName(Commander::CastCategory(d.category)),
                NameOf(map, d.primary).c_str(), SpellName(d.primarySpellId).c_str(),
                NameOf(map, d.backup).c_str(), SpellName(d.backupSpellId).c_str());
            // Better-ranked bots the allocator did not make primary (DutyAllocator.h).
            for (Commander::DutyResult const& r : plan.duties)
            {
                if (r.kind != Commander::DutyKind::Interrupt || r.target != d.enemy)
                    continue;
                for (Commander::DutyPass const& pass : r.passed)
                    handler->PSendSysMessage("        passed over %s: %s", NameOf(map, pass.bot).c_str(),
                        Commander::DutyAllocator::DescribePass(pass, NameOf(map, pass.busyTarget)).c_str());
            }
        }
        return true;
    }

    // .partybot ai ready
    // The damage meter (Perception/Forecast/DamageMeter.h), to hold against the player's own.
    bool ShowDps(ChatHandler* handler, Player* player)
    {
        auto commander = CommanderFor(handler, player);
        if (!commander)
            return false;
        Commander::DamageMeterFacts const& d = commander->GetWorld().damage;
        Map* map = player->GetMap();
        handler->PSendSysMessage("Damage meter: last %u fights of %.0f s and more%s.", uint32(Commander::DamageMeter::KEEP_FIGHTS),
            Commander::DamageMeter::MIN_FIGHT_SEC, d.fighting ? "" : " (no fight now)");
        Commander::DpsPacePlan const& pace = commander->GetPlan().dpsPace;
        for (Commander::MemberDamage const& m : d.members)
        {
            std::string paced;
            for (Commander::BotPace const& p : pace.bots)
                if (p.bot == m.guid)
                {
                    char buf[96];
                    snprintf(buf, sizeof(buf), ", cap %.0f, pace %.2f", p.capDps, p.pace);
                    paced = buf;
                }
            if (d.fighting)
                handler->PSendSysMessage("  %s: %.0f dps (%u fights, %.0f%% area)%s, now %u in %.0f s (%.0f dps)",
                    NameOf(map, m.guid).c_str(), m.dps, m.fights, m.areaShare * 100.0f, paced.c_str(), m.currentDamage,
                    d.currentSec, d.currentSec > 0.0f ? m.currentDamage / d.currentSec : 0.0f);
            else
                handler->PSendSysMessage("  %s: %.0f dps (%u fights, %.0f%% area)%s",
                    NameOf(map, m.guid).c_str(), m.dps, m.fights, m.areaShare * 100.0f, paced.c_str());
        }
        if (pace.full)
            handler->PSendSysMessage("Pace: everyone at full now (%s).", pace.reason.c_str());
        return true;
    }

    bool ShowReady(ChatHandler* handler, Player* player)
    {
        auto commander = CommanderFor(handler, player);
        if (!commander)
            return false;
        Map* map = player->GetMap();
        // Same healer mana gate as the pull that is waiting (from its fight estimate, PullPlanner::Plan).
        Commander::PullPlan const& pull = commander->GetPlan().pull;
        float const healerMana = pull.phase == Commander::PullPhase::WaitReady ? pull.healerManaPct
                                                                               : Commander::PullPlanner::READY_MANA_PCT;
        // The waiting pull may also be held for a patrol (PullPlanner::RecheckBeforeApproach).
        if (pull.phase == Commander::PullPhase::WaitReady && pull.patrolWaitSinceMs)
            handler->PSendSysMessage("Pull held for patrol %s for %.0fs (at most %u s).",
                NameOf(map, pull.patrolWaitingFor).c_str(),
                WorldTimer::getMSTimeDiffToNow(pull.patrolWaitSinceMs) / 1000.0f,
                Commander::PullPlanner::PATROL_WAIT_MAX_MS / 1000);
        // (the waiting pull's own check: the player's "go without them" left out)
        auto issues = pull.phase == Commander::PullPhase::WaitReady
            ? Commander::PullPlanner::CheckPullReady(commander->GetWorld(), commander->GetPlan())
            : Commander::PullPlanner::CheckReady(commander->GetWorld(), healerMana);
        // The waiting pull's timeline, and when the tank goes counting bots resting on into the
        // pull (PullPlanner::ForecastReady, the early go of PullAssigner's WaitReady).
        Commander::PullPlanner::ReadyForecast forecast;
        bool const hasForecast = pull.phase == Commander::PullPhase::WaitReady &&
            Commander::PullPlanner::ForecastReady(commander->GetWorld(), pull, issues, forecast);
        if (hasForecast)
            handler->PSendSysMessage("If the tank went now: walk %.0fs, pull starts at %.0fs, pack on the tank at %.0fs, "
                "damage from %.0fs.", forecast.timeline.walkSec, forecast.timeline.openSec,
                forecast.timeline.contactSec, forecast.timeline.damageSec);
        // Where the party is meanwhile (the patrol check's places, straight-line walk here).
        Commander::PullTimeline::Input in;
        if (hasForecast && Commander::PullPlanner::TimelineInput(commander->GetWorld(), pull, in))
        {
            std::vector<Commander::PullTimeline::Zone> const zones = Commander::PullTimeline::Presence(
                in, forecast.timeline, std::vector<Commander::Position3>(), std::vector<Commander::Position3>{ in.packAt },
                pull.spot);
            std::string places;
            uint32 walkPoints = 0;
            for (Commander::PullTimeline::Zone const& z : zones)
            {
                if (z.kind == Commander::PullTimeline::ZoneKind::Walk || !strcmp(z.what, "walk back"))
                {
                    ++walkPoints;
                    continue;
                }
                char buf[96];
                snprintf(buf, sizeof(buf), "%s%s %.0f-%s", places.empty() ? "" : ", ", z.what, z.fromSec,
                         z.toSec >= Commander::PullTimeline::FOREVER ? "end" : std::to_string(int32(z.toSec + 0.5f)).c_str());
                places += buf;
            }
            handler->PSendSysMessage("Patrol check places (s): %s; %u walk points.", places.c_str(), walkPoints);
        }
        if (issues.empty())
        {
            handler->SendSysMessage("Everyone is ready.");
            return true;
        }
        for (size_t n = 0; n < issues.size(); ++n)
        {
            auto const& i = issues[n];
            char when[64] = "";
            if (hasForecast && n < forecast.waits.size() && forecast.waits[n].readySec >= 0.0f)
            {
                if (forecast.waits[n].neededAtSec > 0.0f)
                    snprintf(when, sizeof(when), " (there in %.0fs, needed at %.0fs)",
                             forecast.waits[n].readySec, forecast.waits[n].neededAtSec);
                else
                    snprintf(when, sizeof(when), " (there in %.0fs, needed at the go)", forecast.waits[n].readySec);
            }
            if (!strcmp(i.what, "hp") || !strcmp(i.what, "mana"))
                handler->PSendSysMessage("    %s: %s %.0f%%%s%s", NameOf(map, i.who).c_str(), i.what, i.value, when,
                    Commander::PullPlanner::NoDrinkIssue(commander->GetWorld(), i) ? " (nothing to drink)" : "");
            else if (!strcmp(i.what, "far"))
                handler->PSendSysMessage("    %s: %.0f yd away", NameOf(map, i.who).c_str(), i.value);
            else
                handler->PSendSysMessage("    %s: %s", NameOf(map, i.who).c_str(), i.what);
        }
        if (hasForecast)
        {
            if (!Commander::PullPlanner::EarlyGoAllowed(pull))
                handler->SendSysMessage("The tank waits until everyone is ready (an ambush with no spot on the patrol's way now, a fight hard even at full mana, "
                    "or held back once).");
            else if (forecast.goInSec >= 0.0f)
                handler->PSendSysMessage("Resting on into the pull counted, the tank goes in %.0fs.", forecast.goInSec);
            else
                handler->SendSysMessage("The tank waits until everyone is ready (a player, or not only resting bots).");
        }
        return true;
    }

    // .partybot ai pull [now|cancel]   target = your selection, or the nearest hostile pack
    bool StartPull(ChatHandler* handler, Player* player, char const* option, Creature* selected)
    {
        auto commander = CommanderFor(handler, player);
        if (!commander)
            return false;

        if (option && !strcmp(option, "cancel"))
        {
            commander->GetPlanMutable().pull = Commander::PullPlan();
            Commander::ClearPlanner::Stop(*commander, "you cancelled the pull.");
            handler->SendSysMessage("Pull cancelled.");
            return true;
        }
        if (option && strcmp(option, "now"))
        {
            handler->SendSysMessage("Usage: .partybot ai pull [now|cancel]");
            return false;
        }
        if (!sCommanderMgr.IsModuleEnabled("pull"))
        {
            handler->SendSysMessage("Module 'pull' is off (.partybot ai module pull on).");
            return false;
        }
        if (commander->GetPlan().retreat.active)
        {
            handler->SendSysMessage("Retreating. '.partybot ai retreat stop' first.");
            return false;
        }
        if (player->IsInCombat())
        {
            handler->SendSysMessage("You are in combat.");
            return false;
        }

        // A dead selection (usually the corpse of the last pull) counts as no selection.
        if (selected && !selected->IsAlive())
        {
            handler->PSendSysMessage("%s is dead, pulling the nearest pack instead.", selected->GetName());
            selected = nullptr;
        }

        std::vector<std::string> report;
        bool const ok = Commander::PullPlanner::Plan(player, *commander, selected, option != nullptr, report);
        for (std::string const& line : report)
            handler->SendSysMessage(line.c_str());
        return ok;
    }

    // ClearPlan::maxMobs for the player: a limit he gave, or the fight estimate.
    std::string LimitText(uint32 maxMobs)
    {
        if (!maxMobs)
            return "packs the fight estimate says are too hard skipped";
        return "at most " + std::to_string(maxMobs) + " mobs per pull";
    }

    // .partybot ai clear [radius] [maxmobs] | stop
    bool StartClear(ChatHandler* handler, Player* player, char const* first, char const* second)
    {
        auto commander = CommanderFor(handler, player);
        if (!commander)
            return false;

        if (first && !strcmp(first, "stop"))
        {
            Commander::TeamPlan& plan = commander->GetPlanMutable();
            plan.pull = Commander::PullPlan();
            if (plan.clear.active)
                Commander::ClearPlanner::Stop(*commander, "you stopped it.");
            else
                handler->SendSysMessage("Clear is not running.");
            return true;
        }
        if (!sCommanderMgr.IsModuleEnabled("pull"))
        {
            handler->SendSysMessage("Module 'pull' is off (.partybot ai module pull on).");
            return false;
        }

        if (commander->GetPlan().retreat.active)
        {
            handler->SendSysMessage("Retreating. '.partybot ai retreat stop' first.");
            return false;
        }
        if (commander->GetPlan().push.active)
        {
            handler->SendSysMessage("Push is running (it runs its own clears). '.partybot ai push stop' first.");
            return false;
        }

        float radius = 40.0f;
        uint32 maxMobs = 0;
        if (first)
            radius = float(atof(first));
        if (second)
            maxMobs = uint32(atoi(second));
        // The clear only sees packs in the pack scan.
        float const maxRadius = Commander::WorldModelBuilder::PACK_SCAN_RADIUS;
        if (radius < 10.0f || radius > maxRadius || maxMobs > 10)
        {
            handler->PSendSysMessage("Usage: .partybot ai clear [radius 10-%.0f, default 40] [max mobs per pull 1-10, default 0 = "
                "the fight estimate decides] | stop", maxRadius);
            return false;
        }

        Commander::ClearPlanner::Start(player, *commander, radius, maxMobs);
        commander->GetPlanMutable().autoClear.started = false;     // the player's own: the passive stance leaves it
        handler->PSendSysMessage("Clearing packs within %.0f yd walk of here (open ways first, then those behind another pack), "
            "%s "
            "(assistance and aggro range counted; waits up to %u s for patrols to pass). ",
            radius, LimitText(maxMobs).c_str(), Commander::PullPlanner::PATROL_WAIT_MAX_MS / 1000);
        handler->PSendSysMessage(
            "Pauses while you are more than %.0f yd away (goes on where you stop); stops when nothing is left, "
            "the tank is gone or someone dies twice. '.partybot ai clear stop' to stop.",
            Commander::ClearPlanner::MAX_LEADER_DRIFT);
        return true;
    }

    // .partybot ai push [radius] [maxmobs] | stop
    bool StartPush(ChatHandler* handler, Player* player, char const* first, char const* second)
    {
        auto commander = CommanderFor(handler, player);
        if (!commander)
            return false;

        if (first && !strcmp(first, "stop"))
        {
            if (commander->GetPlan().push.active)
                Commander::PushPlanner::Stop(*commander, player->GetMap(), "you stopped it.");
            else
                handler->SendSysMessage("Push is not running.");
            return true;
        }

        float radius = 40.0f;
        uint32 maxMobs = 0;
        if (first)
            radius = float(atof(first));
        if (second)
            maxMobs = uint32(atoi(second));
        float const maxRadius = Commander::WorldModelBuilder::PACK_SCAN_RADIUS;
        if (radius < 10.0f || radius > maxRadius || maxMobs > 10)
        {
            handler->PSendSysMessage("Usage: .partybot ai push [radius 10-%.0f, default 40] [max mobs per pull 1-10, default 0 = "
                "the fight estimate decides] | stop", maxRadius);
            return false;
        }

        std::vector<std::string> report;
        bool const ok = Commander::PushPlanner::Start(player, *commander, radius, maxMobs, report);
        for (std::string const& line : report)
            handler->SendSysMessage(line.c_str());
        return ok;
    }

    // .partybot ai guide [off]   (selection: the party bot to follow)
    bool SetGuide(ChatHandler* handler, Player* player, char const* option, Player* selected)
    {
        auto commander = CommanderFor(handler, player);
        if (!commander)
            return false;
        Commander::TeamPlan& plan = commander->GetPlanMutable();

        if (option && !strcmp(option, "off"))
        {
            plan.guide.Clear();
            handler->SendSysMessage("The party follows you again.");
            return true;
        }
        if (option)
        {
            handler->SendSysMessage("Usage: .partybot ai guide [off]   (select the party bot to follow; no selection: show)");
            return false;
        }

        bool const isPartyBot = selected && selected != player && selected->GetGroup() == player->GetGroup() &&
            selected->AI() && dynamic_cast<TeamBotAI*>(selected->AI());
        if (!isPartyBot)
        {
            Player* current = Commander::Guide::Current(plan, player);
            if (current)
                handler->PSendSysMessage("The party follows %s. Select another party bot to change, '.partybot ai guide off' to follow you.",
                    current->GetName());
            else if (!plan.guide.IsEmpty())
                handler->SendSysMessage("A guide is set but cannot lead now (dead, gone or on another map): the party follows you.");
            else
                handler->SendSysMessage("The party follows you. Select a party bot and run this again to make it the guide.");
            return true;
        }

        plan.guide = selected->GetObjectGuid();
        handler->PSendSysMessage("The party follows %s out of combat; %s stands until walked "
            "(.partybot cometome). If it dies or leaves, the party follows you. '.partybot ai guide off' to end.",
            selected->GetName(), selected->GetName());
        return true;
    }

    // .partybot ai retreat [stop]
    // Only the player starts a retreat: the player is not controlled by us, bots running on their
    // own would leave the player to die alone (combat scenario 11, T+18s).
    bool StartRetreat(ChatHandler* handler, Player* player, char const* option)
    {
        auto commander = CommanderFor(handler, player);
        if (!commander)
            return false;

        if (option && !strcmp(option, "stop"))
        {
            if (!commander->GetPlan().retreat.active)
            {
                handler->SendSysMessage("No retreat is running.");
                return true;
            }
            Commander::RetreatPlanner::Stop(player, *commander, "you stopped it. Bots fight normally again.");
            handler->SendSysMessage("Retreat stopped.");
            return true;
        }
        if (option)
        {
            handler->SendSysMessage("Usage: .partybot ai retreat [stop]");
            return false;
        }
        if (!sCommanderMgr.IsModuleEnabled("retreat"))
        {
            handler->SendSysMessage("Module 'retreat' is off (.partybot ai module retreat on).");
            return false;
        }

        // Running again plans a new point from where the player is now.
        std::vector<std::string> report;
        bool const ok = Commander::RetreatPlanner::Start(player, *commander, report);
        for (std::string const& line : report)
            handler->SendSysMessage(line.c_str());
        return ok;
    }

    // .partybot ai packs
    bool ShowPacks(ChatHandler* handler, Player* player)
    {
        auto commander = CommanderFor(handler, player);
        if (!commander)
            return false;

        Commander::WorldModel const& world = commander->GetWorld();
        Map* map = player->GetMap();
        ShowAge(handler, world);
        if (world.packs.empty())
        {
            handler->PSendSysMessage("No out-of-combat packs within %.0f yards.", Commander::WorldModelBuilder::PACK_SCAN_RADIUS);
            return true;
        }

        uint32 index = 0;
        for (Commander::PackFacts const& pack : world.packs)
        {
            if (++index > 10)
            {
                handler->PSendSysMessage("... %u more", uint32(world.packs.size() - 10));
                break;
            }

            std::string names;
            for (Commander::PackCreature const& c : pack.members)
            {
                if (!names.empty())
                    names += ", ";
                names += NameOf(map, c.guid);
                if (!c.aggressive)
                    names += "(neutral)";
            }
            // Walk from you (PackRoutes.h): length, or why not known, and who stands in the way.
            std::string walk;
            switch (pack.route.state)
            {
                case Commander::PackRouteState::Walk:
                    walk = "walk " + std::to_string(int32(pack.route.walkYd + 0.5f)) + "yd";
                    break;
                case Commander::PackRouteState::Straight:
                    walk = "no navmesh";
                    break;
                case Commander::PackRouteState::NoWay:
                    walk = "no way";
                    break;
                default:
                    walk = "walk ?";
                    break;
            }
            if (!pack.route.blocker.IsEmpty())
                walk += ", past " + NameOf(map, pack.route.blocker);
            handler->PSendSysMessage("#%u %.0fyd (%s) [%s] %u mobs, %u elite, max lvl %u: %s",
                index, pack.distanceToLeader, walk.c_str(), PackSourceName(pack.source),
                uint32(pack.members.size()), pack.eliteCount, pack.maxLevel, names.c_str());
        }
        return true;
    }

    // .partybot ai field
    bool ShowField(ChatHandler* handler, Player* player)
    {
        auto commander = CommanderFor(handler, player);
        if (!commander)
            return false;

        Commander::WorldModel const& world = commander->GetWorld();
        Map* map = player->GetMap();
        ShowAge(handler, world);
        Commander::PositionField const* field = world.field.get();
        if (!field)
        {
            handler->SendSysMessage("No position field: no fight, no pull and no idle creature or patrol near the party.");
            return true;
        }
        Commander::FieldStats const& s = field->stats;
        handler->PSendSysMessage("Field v%u: %u blocks, %u standable cells, %u covered by %u idle creatures, %u on a patrol's way",
            field->worldVersion, s.blocks, s.standable, s.idleCells, uint32(field->Idle().size()), s.patrolCells);
        handler->PSendSysMessage("Build %u us (max %u), %u new cells, %u navmesh queries, %u sight checks%s%s",
            s.buildMicros, s.maxBuildMicros, s.newCells, s.navQueries, s.sightChecks,
            s.navmesh ? "" : ", no navmesh (heights only)", s.budgetHit ? ", budget hit (rest next refresh)" : "");

        Commander::Position3 here;
        here.x = player->GetPositionX();
        here.y = player->GetPositionY();
        here.z = player->GetPositionZ();
        int32 const cx = Commander::PositionField::CellOf(here.x), cy = Commander::PositionField::CellOf(here.y);
        Commander::FieldCell const* cell = field->At(cx, cy);
        if (!cell)
        {
            handler->SendSysMessage("You stand outside the field.");
            return true;
        }
        static char const* const DIRS[Commander::FIELD_DIRS] = { "E", "NE", "N", "NW", "W", "SW", "S", "SE" };
        std::string links;
        for (uint8 d = 0; d < Commander::FIELD_DIRS; ++d)
            if (cell->links & (1 << d))
                links += std::string(links.empty() ? "" : " ") + DIRS[d];
        std::string idle;
        for (uint32 i = 0; i < field->Idle().size(); ++i)
            if (cell->idle & (uint64(1) << i))
                idle += (idle.empty() ? "" : ", ") + NameOf(map, field->Idle()[i].guid) +
                        (field->Idle()[i].sightChecked ? "" : " (distance only)");
        handler->PSendSysMessage("Your cell (%d, %d): %s, ground %.1f (you %.1f), links [%s]",
            cx, cy, cell->standable ? "standable" : "not standable", cell->z, here.z, links.c_str());
        handler->PSendSysMessage("  idle: %s; patrol: %s", idle.empty() ? "none" : idle.c_str(),
            cell->patrolSec < 0.0f ? "none" : (std::to_string(int32(cell->patrolSec)) + " s").c_str());
        for (Commander::PartyMemberFacts const& m : world.party)
        {
            if (m.isPet || m.guid == player->GetObjectGuid())
                continue;
            float const walk = field->WalkYd(m, here);
            float const dx = m.pos.x - here.x, dy = m.pos.y - here.y;
            if (walk < 0.0f)
                handler->PSendSysMessage("  %s: no grid walk here (straight %.1f yd)", NameOf(map, m.guid).c_str(),
                    std::sqrt(dx * dx + dy * dy));
            else
                handler->PSendSysMessage("  %s: grid walk %.1f yd (straight %.1f yd)", NameOf(map, m.guid).c_str(),
                    walk, std::sqrt(dx * dx + dy * dy));
        }
        return true;
    }

    // .partybot ai wayin
    bool ShowWayIn(ChatHandler* handler, Player* player)
    {
        if (!player->GetMap()->IsDungeon())
        {
            handler->SendSysMessage("Not in a dungeon: no way in is recorded here.");
            return true;
        }
        Commander::Way const way = Commander::WayIn::Copy(player->GetObjectGuid(), player->GetMapId(), player->GetInstanceId());
        if (way.points.empty())
        {
            handler->SendSysMessage("No way in recorded for you on this map (Commander off, no group, or not moved yet).");
            return true;
        }
        uint32 oneWays = 0, gaps = 0;
        for (Commander::WayPoint const& p : way.points)
        {
            oneWays += p.oneWay ? 1 : 0;
            gaps += p.gap ? 1 : 0;
        }
        handler->PSendSysMessage("Way in: %u points, %.0f yd, %u drops, %u gaps, recorded for %u s; %s (start %.0f yd from the zone-in)",
            uint32(way.points.size()), Commander::WayIn::LengthBack(way, way.points.size() - 1), oneWays, gaps,
            WorldTimer::getMSTimeDiffToNow(way.startedMs) / 1000,
            way.fromEntrance ? "from the door" : "NOT from the door", way.startToEntranceYd);

        auto showBack = [&](std::string const& name, Commander::Position3 const& at)
        {
            Commander::WayBack const back = Commander::WayIn::Back(way, at);
            if (!back.found)
                handler->PSendSysMessage("  %s: not near the way", name.c_str());
            else
                handler->PSendSysMessage("  %s: joins point %u (%.1f yd), %.0f yd to the first point, %u drops, %u gaps%s",
                    name.c_str(), uint32(back.joinIndex), back.joinYd, back.lengthYd, back.oneWays, back.gaps,
                    back.ToDoor(way) ? ", walkable to the door" : "");
        };
        Commander::Position3 here;
        here.x = player->GetPositionX();
        here.y = player->GetPositionY();
        here.z = player->GetPositionZ();
        showBack("you", here);
        if (auto commander = sCommanderMgr.FindCommander(player))
            for (Commander::PartyMemberFacts const& m : commander->GetWorld().party)
                if (!m.isPet && m.guid != player->GetObjectGuid())
                    showBack(NameOf(player->GetMap(), m.guid), m.pos);
        return true;
    }

    // .partybot ai healsim <amount> [healer]   heal target = your selection, or yourself
    bool HealSim(ChatHandler* handler, Player* player, uint32 amount, char const* healerName, Unit* target)
    {
        auto commander = CommanderFor(handler, player);
        if (!commander)
            return false;

        Group* group = player->GetGroup();
        Player* healer = nullptr;
        if (healerName)
        {
            healer = sObjectMgr.GetPlayer(healerName);
        }
        else
        {
            for (GroupReference* itr = group->GetFirstMember(); itr && !healer; itr = itr->next())
            {
                Player* member = itr->getSource();
                if (member && member->IsInWorld() && member->GetMap() == player->GetMap() && member->AI())
                    if (TeamBotAI const* ai = dynamic_cast<TeamBotAI const*>(member->AI()))
                        if (ai->m_role == ROLE_HEALER)
                            healer = member;
            }
        }
        if (!healer || healer->GetMap() != player->GetMap() || !group->IsMember(healer->GetObjectGuid()))
        {
            handler->SendSysMessage("Healer not found in your party on this map. Give a name or set a bot to healer.");
            return false;
        }

        if (!target)
            target = player;

        float const missing = float(target->GetMaxHealth() - target->GetHealth());
        float const effective = std::min(float(amount), missing);

        // No spell: base 0.5 / 0.25 heal threat with the healer's general threat modifiers.
        std::vector<Commander::ThreatView::EnemyThreatDelta> deltas;
        Commander::ThreatView::PredictHealThreat(healer, target, effective, nullptr, deltas);

        Commander::WorldModel const& world = commander->GetWorld();
        Map* map = player->GetMap();
        handler->PSendSysMessage("%s heals %s for %u (effective %.0f, missing %.0f), split over %u enemies:",
            healer->GetName(), target->GetName(), amount, effective, missing, uint32(deltas.size()));

        for (auto const& d : deltas)
        {
            Commander::EnemyFacts const* e = world.FindEnemy(d.enemy);
            float const before = e ? Commander::ThreatView::Headroom(*e, healer->GetObjectGuid()) : Commander::ThreatView::NO_LIMIT;
            float const after = before - d.added;
            handler->PSendSysMessage("    %s: +%s threat, headroom %s -> %s%s",
                NameOf(map, d.enemy).c_str(), Num(d.added).c_str(), Num(before).c_str(), Num(after).c_str(),
                after < 0.0f ? "  |cffff4040PULLS AGGRO|r" : "");
        }

        ObjectGuid worst;
        float const worstAfter = Commander::ThreatView::WorstHeadroomAfter(world, healer->GetObjectGuid(), deltas, &worst);
        handler->PSendSysMessage("Worst: %s on %s", Num(worstAfter).c_str(), NameOf(map, worst).c_str());
        return true;
    }

    void ShowStats(ChatHandler* handler)
    {
        Commander::TickStats const s = sCommanderMgr.GetStats();
        double const seconds = s.elapsedMs ? s.elapsedMs / 1000.0 : 0.0;
        double const avgUs = s.ticks ? double(s.totalMicros) / s.ticks : 0.0;
        double const ticksPerSec = seconds > 0.0 ? s.ticks / seconds : 0.0;
        // Share of one CPU core spent inside bot AI ticks.
        double const corePercent = s.elapsedMs ? (s.totalMicros / 1000.0) / s.elapsedMs * 100.0 : 0.0;

        handler->PSendSysMessage("Bot AI ticks: %llu in %.1fs (%.1f/s), avg %.1f us, max %llu us, %.3f%% of one core",
            (unsigned long long)s.ticks, seconds, ticksPerSec, avgUs, (unsigned long long)s.maxMicros, corePercent);
    }

    void ShowStatus(ChatHandler* handler)
    {
        uint32 enabledModules = 0;
        for (auto const& slot : sCommanderMgr.GetBehaviors())
            if (slot->enabled.load())
                ++enabledModules;
        for (auto const& slot : sCommanderMgr.GetAssigners())
            if (slot->enabled.load())
                ++enabledModules;

        handler->PSendSysMessage("Commander: %s, bot update %u ms, perception %u ms, %u party commanders, modules %u/%u enabled",
            sCommanderMgr.IsEnabled() ? "on" : "off",
            sCommanderMgr.GetBotUpdateInterval(),
            sCommanderMgr.GetPerceptionInterval(),
            uint32(sCommanderMgr.GetCommanderCount()),
            enabledModules, uint32(sCommanderMgr.GetBehaviors().size() + sCommanderMgr.GetAssigners().size()));
        ShowStats(handler);
    }
}

bool ChatHandler::HandlePartyBotAiCommand(char* args)
{
    char* sub = ExtractLiteralArg(&args);
    if (!sub || !strcmp(sub, "status"))
    {
        ShowStatus(this);
        return true;
    }

    if (!strcmp(sub, "on") || !strcmp(sub, "off"))
    {
        sCommanderMgr.SetEnabled(!strcmp(sub, "on"));
        ShowStatus(this);
        return true;
    }

    // .partybot ai debugsay [on|off]: debug speech, bots say decisions and notes in party chat
    // (BotSpeech.h). Replies PBOK;;debugsay;on|off for PartyBot_Dev's diagnostics window.
    if (!strcmp(sub, "debugsay"))
    {
        char* state = ExtractLiteralArg(&args);
        if (state && strcmp(state, "on") && strcmp(state, "off"))
        {
            SendSysMessage("Usage: .partybot ai debugsay [on|off]");
            SetSentErrorMessage(true);
            return false;
        }
        if (state)
            sCommanderMgr.SetDebugSpeechEnabled(!strcmp(state, "on"));
        PSendSysMessage("PBOK;;debugsay;%s", sCommanderMgr.IsDebugSpeechEnabled() ? "on" : "off");
        return true;
    }

    if (!strcmp(sub, "interval"))
    {
        uint32 ms = 0;
        if (!ExtractUInt32(&args, ms))
        {
            PSendSysMessage("Bot update interval: %u ms. Usage: .partybot ai interval <100-5000>", sCommanderMgr.GetBotUpdateInterval());
            return true;
        }
        sCommanderMgr.SetBotUpdateInterval(ms);
        sCommanderMgr.ResetStats();
        PSendSysMessage("Bot update interval set to %u ms (not saved). Stats reset.", sCommanderMgr.GetBotUpdateInterval());
        return true;
    }

    if (!strcmp(sub, "stats"))
    {
        char* opt = ExtractLiteralArg(&args);
        if (opt && !strcmp(opt, "reset"))
        {
            sCommanderMgr.ResetStats();
            SendSysMessage("Stats reset.");
            return true;
        }
        ShowStats(this);
        return true;
    }

    if (!strcmp(sub, "modules"))
    {
        for (auto const& slot : sCommanderMgr.GetAssigners())
            PSendSysMessage("  %s (team assignment): %s", slot->module->GetId(), slot->enabled.load() ? "on" : "off");
        for (auto const& slot : sCommanderMgr.GetBehaviors())
            PSendSysMessage("  %s (behavior): %s", slot->module->GetId(), slot->enabled.load() ? "on" : "off");
        return true;
    }

    if (!strcmp(sub, "module"))
    {
        char* id = ExtractLiteralArg(&args);
        char* state = ExtractLiteralArg(&args);
        if (!id || !state || (strcmp(state, "on") && strcmp(state, "off")))
        {
            SendSysMessage("Usage: .partybot ai module <id> on|off");
            SetSentErrorMessage(true);
            return false;
        }
        if (!sCommanderMgr.SetModuleEnabled(id, !strcmp(state, "on")))
        {
            PSendSysMessage("Unknown module '%s'. See .partybot ai modules", id);
            SetSentErrorMessage(true);
            return false;
        }
        PSendSysMessage("Module %s: %s", id, state);
        return true;
    }

    if (!strcmp(sub, "reload"))
    {
        char* what = ExtractLiteralArg(&args);
        if (what && !strcmp(what, "overrides"))
        {
            Commander::ProfileCommands::ReloadOverrides(this);
            return true;
        }
        sCommanderMgr.LoadConfig();
        ShowStatus(this);
        return true;
    }

    if (!strcmp(sub, "profile"))
    {
        if (!Commander::ProfileCommands::ShowCreature(this, GetSelectedCreature()))
        {
            SetSentErrorMessage(true);
            return false;
        }
        return true;
    }

    if (!strcmp(sub, "spell"))
    {
        uint32 spellId = 0;
        if (!ExtractUInt32(&args, spellId))
        {
            SendSysMessage("Usage: .partybot ai spell <spell id> [caster level]");
            SetSentErrorMessage(true);
            return false;
        }
        uint32 level = 0;
        if (!ExtractOptUInt32(&args, level, 0) || !level)
            level = GetSelectedCreature() ? GetSelectedCreature()->GetLevel() : m_session->GetPlayer()->GetLevel();
        if (!Commander::ProfileCommands::ShowSpell(this, spellId, level))
        {
            SetSentErrorMessage(true);
            return false;
        }
        return true;
    }

    if (!strcmp(sub, "control"))
    {
        if (!Commander::ProfileCommands::ShowControls(this, m_session->GetPlayer()))
        {
            SetSentErrorMessage(true);
            return false;
        }
        return true;
    }

    if (!strcmp(sub, "flee"))
    {
        if (!Commander::ProfileCommands::ShowFlee(this, m_session->GetPlayer()))
        {
            SetSentErrorMessage(true);
            return false;
        }
        return true;
    }

    if (!strcmp(sub, "rates"))
    {
        if (!Commander::ProfileCommands::ShowRates(this, m_session->GetPlayer()))
        {
            SetSentErrorMessage(true);
            return false;
        }
        return true;
    }

    if (!strcmp(sub, "bot"))
    {
        Player* pBot = GetSelectedPlayer();
        TeamBotAI* pAI = (pBot && pBot->AI()) ? dynamic_cast<TeamBotAI*>(pBot->AI()) : nullptr;
        if (!pAI)
        {
            SendSysMessage("Select a party bot first.");
            SetSentErrorMessage(true);
            return false;
        }

        // Read-only peek from the GM's thread; good enough for a debug command.
        uint32 const now = WorldTimer::getMSTime();
        // const overload: never creates the directives from this thread
        Commander::BotDirectives const& d = static_cast<TeamBotAI const*>(pAI)->Directives();
        PSendSysMessage("%s: movement hold %u ms left", pBot->GetName(), d.GetMovementHoldRemaining(now));
        if (d.GetLastDecision().empty())
            SendSysMessage("  last decision: none");
        else
            PSendSysMessage("  last decision %u ms ago: %s", WorldTimer::getMSTimeDiff(d.GetLastDecisionMs(), now), d.GetLastDecision().c_str());
        uint32 count = 1;
        ExtractOptUInt32(&args, count, 1);
        Commander::ProfileCommands::ShowDecisions(this, d, std::max(1u, std::min(count, uint32(Commander::BotDirectives::LOG_SIZE))));
        return true;
    }

    if (!strcmp(sub, "threat") || !strcmp(sub, "packs") || !strcmp(sub, "healsim") || !strcmp(sub, "plan") ||
        !strcmp(sub, "pull") || !strcmp(sub, "ready") || !strcmp(sub, "dps") || !strcmp(sub, "clear") || !strcmp(sub, "retreat") ||
        !strcmp(sub, "pullmethod") || !strcmp(sub, "pullplace") || !strcmp(sub, "pullstance") || !strcmp(sub, "field") || !strcmp(sub, "wayin") ||
        !strcmp(sub, "guide") || !strcmp(sub, "push"))
    {
        Player* player = m_session->GetPlayer();
        bool ok = false;
        if (!strcmp(sub, "push"))
        {
            char const* first = ExtractLiteralArg(&args);
            char const* second = ExtractLiteralArg(&args);
            ok = StartPush(this, player, first, second);
        }
        else if (!strcmp(sub, "guide"))
            ok = SetGuide(this, player, ExtractLiteralArg(&args), GetSelectedPlayer());
        else if (!strcmp(sub, "wayin"))
            ok = ShowWayIn(this, player);
        else if (!strcmp(sub, "field"))
            ok = ShowField(this, player);
        else if (!strcmp(sub, "pullmethod"))
            ok = SetPullMethod(this, player, ExtractLiteralArg(&args));
        else if (!strcmp(sub, "pullplace"))
            ok = SetPullPlace(this, player, ExtractLiteralArg(&args));
        else if (!strcmp(sub, "pullstance"))
            ok = SetPullStance(this, player, ExtractLiteralArg(&args));
        else if (!strcmp(sub, "threat"))
        {
            char const* arg = ExtractLiteralArg(&args);
            ok = arg && !strcmp(arg, "watch") ? SetThreatWatch(this, player, ExtractLiteralArg(&args))
                                               : ShowThreat(this, player);
        }
        else if (!strcmp(sub, "retreat"))
            ok = StartRetreat(this, player, ExtractLiteralArg(&args));
        else if (!strcmp(sub, "clear"))
        {
            char const* first = ExtractLiteralArg(&args);
            char const* second = ExtractLiteralArg(&args);
            ok = StartClear(this, player, first, second);
        }
        else if (!strcmp(sub, "ready"))
            ok = ShowReady(this, player);
        else if (!strcmp(sub, "dps"))
            ok = ShowDps(this, player);
        else if (!strcmp(sub, "pull"))
            ok = StartPull(this, player, ExtractLiteralArg(&args), GetSelectedCreature());
        else if (!strcmp(sub, "plan"))
            ok = ShowPlan(this, player);
        else if (!strcmp(sub, "packs"))
            ok = ShowPacks(this, player);
        else
        {
            uint32 amount = 0;
            if (!ExtractUInt32(&args, amount) || !amount)
            {
                SendSysMessage("Usage: .partybot ai healsim <heal amount> [healer name]   (target = your selection)");
                SetSentErrorMessage(true);
                return false;
            }
            char const* healerName = ExtractLiteralArg(&args);
            ok = HealSim(this, player, amount, healerName, GetSelectedUnit());
        }
        if (!ok)
            SetSentErrorMessage(true);
        return ok;
    }

    SendSysMessage("Usage: .partybot ai [status|on|off|debugsay [on|off]|interval <ms>|stats [reset]|modules|module <id> on|off|reload [overrides]|bot [n]|threat [watch off|target|all]|packs|field|wayin|plan|ready|dps|pull [now|cancel]|pullmethod [auto|ranged|face|melee]|pullplace [auto|corner]|pullstance [active|passive]|clear [radius] [maxmobs]|clear stop|push [radius] [maxmobs]|push stop|guide [off]|retreat [stop]|healsim <amount> [healer]|profile|spell <id> [level]|rates]");
    SetSentErrorMessage(true);
    return false;
}
