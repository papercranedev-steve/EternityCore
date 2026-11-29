/*
 * Baron Rivendare module (header comment: script, sealed room, the fixed play, limits).
 */

#include "Commander/Encounters/StratholmeRivendare.h"
#include "Commander/Encounters/EncounterHelpers.h"
#include "Commander/Coordination/TeamPlan.h"
#include "Commander/Perception/Forecast/ThreatView.h"
#include "Commander/Perception/Spatial/PackResolver.h"
#include "Commander/Perception/Tanks.h"
#include "Commander/Perception/Values/ValueModel.h"
#include "Commander/Perception/WorldModel.h"
#include "TeamBotAI.h"
#include "Creature.h"
#include "SpellAuras.h"
#include "DBCStores.h"
#include "GameObject.h"
#include "GridSearchers.h"
#include "Map.h"
#include "Player.h"
#include "SharedDefines.h"
#include "SpellMgr.h"
#include "Timer.h"
#include <algorithm>
#include <list>

namespace Commander
{
    namespace
    {
        // The aura's pulse radius from the spell data (30 yd).
        float AuraRadius()
        {
            SpellEntry const* pulse = sSpellMgr.GetSpellEntry(StratholmeRivendare::SPELL_UNHOLY_AURA_PULSE);
            float const r = pulse ? Spells::GetSpellRadius(sSpellRadiusStore.LookupEntry(pulse->EffectRadiusIndex[0])) : 0.0f;
            return r > 0.0f ? r : StratholmeRivendare::AURA_FALLBACK_YD;
        }

        bool IsSkeleton(EnemyFacts const& e)
        {
            return e.entry == StratholmeRivendare::NPC_MINDLESS_SKELETON && e.health;
        }

        bool MeleeBot(PartyMemberFacts const& m)
        {
            return m.isBot && !m.isPet && m.role == ROLE_MELEE_DPS;
        }

        // Header "the fixed play": what taking `e` off `victim` saves.
        float SkeletonPoints(WorldModel const& world, EnemyFacts const& e, PartyMemberFacts const& victim)
        {
            return Value::HitLoss(world, e, victim, StratholmeRivendare::HITS_SEC) + e.expiryPoints;
        }
    }

    SealedRoom StratholmeRivendare::Room()
    {
        SealedRoom room;
        room.active = true;
        room.door.x = GATE_X;
        room.door.y = GATE_Y;
        room.door.z = GATE_Z;
        room.boss.x = HOME_X;
        room.boss.y = HOME_Y;
        room.boss.z = HOME_Z;
        room.pullYd = AuraRadius();
        // The gate is in the south wall, which runs west to east; the door-to-boss way is 6
        // degrees off it, and the room reaches past the gate's line beside it
        // (rivendare-20261129-164407: the mage 0.5 yd south of it, in the room, counted as
        // shut out).
        room.inX = 0.0f;
        room.inY = 1.0f;
        room.depthYd = GATE_DEPTH_YD;
        // The room's south-west and south-east reach 7 yd south of the gate's line (units stood
        // at y -3372 inside; rivendare-20261129-191909: the mage at (4018.6, -3365.8) was
        // counted as shut out).
        room.outsideHalfWidthYd = GATE_OUTSIDE_HALF_WIDTH_YD;
        return room;
    }

    BossLayout StratholmeRivendare::Places(ObjectGuid boss)
    {
        BossLayout l;
        l.active = true;
        l.boss = boss;
        l.tankAt.x = TANK_AT_X;
        l.tankAt.y = TANK_AT_Y;
        l.tankAt.z = HOME_Z;
        l.rangedAt.x = RANGED_AT_X;
        l.rangedAt.y = RANGED_AT_Y;
        l.rangedAt.z = HOME_Z;
        return l;
    }

    bool StratholmeRivendare::Fits(WorldModel const& world)
    {
        bool healer = false;
        bool area = false;
        for (PartyMemberFacts const& m : world.party)
        {
            if (!m.alive || m.isPet || !m.CanAct())
                continue;
            if (m.HealsTeam())
                healer = true;
            if (!m.isBot || m.role != ROLE_RANGE_DPS)
                continue;
            if (m.classId == CLASS_HUNTER)
                area = true;
            for (AreaSpellFacts const& a : m.areaSpells)
                if (m.areaChannel.spellId || float(m.mana) >= a.mana)
                    area = true;
        }
        return healer && area;
    }

    // The healer bot the skeletons on the tank are brought to: the one nearest the ranged's place.
    PartyMemberFacts const* StratholmeRivendare::PullHealer(WorldModel const& world)
    {
        Position3 at;
        at.x = RANGED_AT_X;
        at.y = RANGED_AT_Y;
        at.z = HOME_Z;
        PartyMemberFacts const* best = nullptr;
        for (PartyMemberFacts const& m : world.party)
            if (m.alive && m.HealsTeam() && m.CanAct() &&
                (!best || PackResolver::Distance(m.pos, at) < PackResolver::Distance(best->pos, at)))
                best = &m;
        return best;
    }

    bool StratholmeRivendare::Matches(WorldModel const& world, uint32 mapId) const
    {
        return mapId == MAP_ID && EncounterHelpers::HasEnemyEntry(world, NPC_RIVENDARE);
    }

    void StratholmeRivendare::OnReset()
    {
        // (the gate's guid stays: same instance)
        m_lockedOutSaid = false;
        m_decided = false;
        m_scripted = false;
    }

    void StratholmeRivendare::BeforePull(WorldModel const& world, std::vector<BossPrep>& out) const
    {
        for (PackFacts const& pack : world.packs)
            for (PackCreature const& c : pack.members)
                if (c.entry == NPC_RIVENDARE)
                {
                    BossPrep prep;
                    prep.boss = c.guid;
                    prep.bossPos = c.pos;
                    prep.seal = Room();
                    if (Fits(world))
                    {
                        prep.layout = Places(c.guid);
                        prep.planKey = "voice.boss.rivendare.plan";
                    }
                    out.push_back(prep);
                    return;
                }
    }

    void StratholmeRivendare::Layout(WorldModel const& world, BossLayout& out) const
    {
        if (!m_scripted)
            return;
        EnemyFacts const* baron = EncounterHelpers::FindEnemyByEntry(world, NPC_RIVENDARE);
        if (!baron)
            return;
        out = Places(baron->guid);
        // Away from the corner the ranged and healers stand in his aura or out of reach: their
        // output over PLACE_LOSS_SEC.
        for (PartyMemberFacts const& m : world.party)
            if (m.isBot && !m.isPet && m.alive && (m.role == ROLE_RANGE_DPS || m.HealsTeam()))
                out.points += Value::ContributionPerSec(world, m) * PLACE_LOSS_SEC;
    }

    void StratholmeRivendare::Refresh(TeamBotAI* bot, WorldModel const& world)
    {
        m_pactInMs = 0;
        if (!bot || !bot->me->IsInWorld())
            return;
        ReadDeathPact(bot, world);
        CheckGate(bot, world);
    }

    void StratholmeRivendare::ReadDeathPact(TeamBotAI* bot, WorldModel const& world)
    {
        EnemyFacts const* baron = EncounterHelpers::FindEnemyByEntry(world, NPC_RIVENDARE);
        if (!baron)
            return;
        Creature const* unit = bot->me->GetMap()->GetCreature(baron->guid);
        SpellAuraHolder const* raise = unit ? unit->GetSpellAuraHolder(SPELL_RAISE_DEAD_AURA) : nullptr;
        if (raise && raise->GetAuraDuration() > 0)
            m_pactInMs = uint32(raise->GetAuraDuration());
    }

    void StratholmeRivendare::DecidePlay(WorldModel const& world)
    {
        // (a wiped party: nothing to decide; rivendare-20261129-190529 noted it again at 92 s)
        if (std::none_of(world.party.begin(), world.party.end(),
                         [](PartyMemberFacts const& m) { return m.alive && !m.isPet; }))
            return;
        bool const fits = Fits(world);
        if (!m_decided)
        {
            m_decided = true;
            m_scripted = fits;
            Note(fits ? "Rivendare: the fixed play (tank and melee on him in the north-west corner, "
                        "skeletons to the ranged at the east wall)."
                      : "Rivendare: no healer bot or no ranged area dealer: the usual play.");
        }
        else if (m_scripted && !fits)
        {
            m_scripted = false;
            Note("Rivendare: the healer or the ranged area dealers are down or out of mana: the usual play from now on.");
        }
    }

    void StratholmeRivendare::AddFacts(WorldModel& world)
    {
        DecidePlay(world);

        // Header "the fixed play": the skeletons on the tank go to the healer it heals.
        if (m_scripted)
        {
            PartyMemberFacts const* tank = Tanks::Main(world, false);
            PartyMemberFacts const* healer = PullHealer(world);
            if (tank && healer)
                for (EnemyFacts& e : world.enemies)
                    if (IsSkeleton(e) && e.victim == tank->guid && !LeftToMelee(world, e))
                        e.heading = healer->guid;
        }

        // Death Pact (header).
        if (!m_pactInMs)
            return;
        EnemyFacts const* baron = EncounterHelpers::FindEnemyByEntry(world, NPC_RIVENDARE);
        if (!baron)
            return;
        uint32 skeletons = 0;
        for (EnemyFacts const& e : world.enemies)
            if (IsSkeleton(e))
                ++skeletons;
        if (!skeletons)
            return;
        // Each heal is capped by what he is missing, shared out over the skeletons left.
        float const missing = float(baron->maxHealth - std::min(baron->health, baron->maxHealth));
        float const heal = std::min(DEATH_PACT_HEAL, missing / float(skeletons));
        float const points = heal > 0.0f ? Value::FightExtension(world, heal / Value::DealtDps(world)) : 0.0f;
        for (EnemyFacts& e : world.enemies)
        {
            if (!IsSkeleton(e))
                continue;
            e.expiresInSec = float(m_pactInMs) / 1000.0f;
            e.expiryPoints = points;
        }
    }

    bool StratholmeRivendare::LeftToMelee(WorldModel const& world, EnemyFacts const& e) const
    {
        PartyMemberFacts const* victim = world.FindMember(e.victim);
        // The player hits it (his threat on it): the melee may help him.
        if (victim && !victim->isBot && !Tanks::IsTank(*victim))
            if (ThreatEntry const* own = ThreatView::FindEntry(e, victim->guid))
                if (own->threat > 0.0f)
                    return true;
        // Not at the ranged STRAY_MS after it appeared (nobody took it, held, stuck).
        if (!e.firstSeenMs || WorldTimer::getMSTimeDiff(e.firstSeenMs, world.refreshedAtMs) < STRAY_MS)
            return false;
        Position3 at;
        at.x = RANGED_AT_X;
        at.y = RANGED_AT_Y;
        at.z = HOME_Z;
        bool const atRanged = victim && (victim->role == ROLE_RANGE_DPS || victim->role == ROLE_HEALER ||
                                         PackResolver::Distance(victim->pos, at) <= AT_RANGED_YD);
        return !atRanged;
    }

    void StratholmeRivendare::ShapeDoctrine(WorldModel const& world, TeamPlan& plan)
    {
        if (!m_scripted)
            return;
        PartyMemberFacts const* tank = Tanks::Main(world, false);
        float onTankPoints = 0.0f;
        uint32 onTank = 0;
        for (EnemyFacts const& e : world.enemies)
        {
            if (!IsSkeleton(e) || LeftToMelee(world, e))
                continue;
            plan.doctrine.Enemy(e.guid).stamps |= STAMP_NO_MELEE;
            if (tank && e.victim == tank->guid)
            {
                onTankPoints += SkeletonPoints(world, e, *tank);
                ++onTank;
            }
        }
        // The healer turns them off the tank to itself (header).
        if (onTank)
        {
            DoctrineMember dm;
            dm.guid = tank->guid;
            dm.stamps = MEMBER_PULL_HEAL;
            dm.pullPoints = onTankPoints / float(onTank);
            dm.why = "rivendare: a heal brings the skeletons on the tank to the ranged";
            plan.doctrine.members.push_back(dm);
        }
    }

    void StratholmeRivendare::OfferDuties(WorldModel const& world, TeamPlan const& plan,
                                          std::vector<DutyNeed>& needs) const
    {
        if (!m_scripted)
            return;
        // The melee stay on him: FocusAssigner's intercepts of the stamped skeletons are not theirs.
        for (DutyNeed& n : needs)
        {
            if (n.kind != DutyKind::Intercept || !plan.doctrine.Has(n.target, STAMP_NO_MELEE))
                continue;
            auto const melee = [&world, &plan](DutyCandidate const& c)
            {
                PartyMemberFacts const* m = world.FindMember(c.bot);
                return m && plan.InMelee(m->guid, m->role);
            };
            for (DutyCandidate const& c : n.candidates)
                if (melee(c))
                {
                    n.rejected.push_back(c);
                    n.rejected.back().why = "rivendare: melee stay on the baron";
                }
            n.candidates.erase(std::remove_if(n.candidates.begin(), n.candidates.end(), melee), n.candidates.end());
        }

        for (EnemyFacts const& e : world.enemies)
        {
            if (!IsSkeleton(e) || !e.acting)
                continue;
            PartyMemberFacts const* victim = world.FindMember(e.victim);
            if (!victim)
                continue;
            float const points = SkeletonPoints(world, e, *victim);
            // It went for a melee bot first: that bot kills it (its hits keep it there anyway).
            if (MeleeBot(*victim))
            {
                ObjectGuid const own = victim->guid;
                EncounterHelpers::AddKillNeed(world, e, points, "rivendare: the skeleton on me", victim->pos,
                    [own](PartyMemberFacts const& m) { return m.guid == own; }, needs);
                continue;
            }
            // On the tank or a healer: a quick ranged bot (the hunter) kills it at once.
            if (Tanks::IsTank(*victim) || victim->HealsTeam())
                EncounterHelpers::AddKillNeed(world, e, points, "rivendare: a skeleton on the tank or healer",
                                              victim->pos, &EncounterHelpers::QuickRanged, needs);
        }
    }

    void StratholmeRivendare::CheckGate(TeamBotAI* bot, WorldModel const& world)
    {
        if (m_lockedOutSaid)
            return;
        EnemyFacts const* baron = EncounterHelpers::FindEnemyByEntry(world, NPC_RIVENDARE);
        if (!baron)
            return;

        Map* map = bot->me->GetMap();
        if (m_gate.IsEmpty())
        {
            uint32 const now = WorldTimer::getMSTime();
            uint32 const retryMs = GATE_SEARCH_RETRY_MS;
            if (m_lastSearchMs && WorldTimer::getMSTimeDiff(m_lastSearchMs, now) < retryMs)
                return;
            m_lastSearchMs = now;
            std::list<GameObject*> found;
            GetGameObjectListWithEntryInGrid(found, bot->me, GO_GATE, GATE_SEARCH_YD);
            if (found.empty())
                return;
            m_gate = found.front()->GetObjectGuid();
        }
        GameObject const* gate = map->GetGameObject(m_gate);
        if (!gate || gate->GetGoState() != GO_STATE_READY)     // READY = shut
            return;

        SealedRoom const room = Room();
        for (PartyMemberFacts const& m : world.party)
        {
            if (!m.alive || m.isPet || !room.SurelyOutside(m.pos) || room.DoorDistance(m.pos) > LOCKED_OUT_YD)
                continue;
            m_lockedOutSaid = true;
            Say(EncounterHelpers::Line("voice.boss.sealed.locked_out", VoiceTier::Essential,
                                       m.isBot ? m.guid : ObjectGuid()));
            Note("Rivendare's gate shut with a member outside: it waits at the gate until the fight is over.");
            return;
        }
    }
}
