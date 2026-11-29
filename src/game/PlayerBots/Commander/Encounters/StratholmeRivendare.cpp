/*
 * Baron Rivendare module (header comment: script, sealed room, limits).
 */

#include "Commander/Encounters/StratholmeRivendare.h"
#include "Commander/Encounters/EncounterHelpers.h"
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
        return room;
    }

    bool StratholmeRivendare::Matches(WorldModel const& world, uint32 mapId) const
    {
        return mapId == MAP_ID && EncounterHelpers::HasEnemyEntry(world, NPC_RIVENDARE);
    }

    void StratholmeRivendare::OnReset()
    {
        // (the gate's guid stays: same instance)
        m_lockedOutSaid = false;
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
                    out.push_back(prep);
                    return;
                }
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

    void StratholmeRivendare::AddFacts(WorldModel& world)
    {
        if (!m_pactInMs)
            return;
        EnemyFacts const* baron = EncounterHelpers::FindEnemyByEntry(world, NPC_RIVENDARE);
        if (!baron)
            return;
        uint32 skeletons = 0;
        for (EnemyFacts const& e : world.enemies)
            if (e.entry == NPC_MINDLESS_SKELETON && e.health)
                ++skeletons;
        if (!skeletons)
            return;
        // Each heal is capped by what he is missing, shared out over the skeletons left.
        float const missing = float(baron->maxHealth - std::min(baron->health, baron->maxHealth));
        float const heal = std::min(DEATH_PACT_HEAL, missing / float(skeletons));
        float const points = heal > 0.0f ? Value::FightExtension(world, heal / Value::DealtDps(world)) : 0.0f;
        for (EnemyFacts& e : world.enemies)
        {
            if (e.entry != NPC_MINDLESS_SKELETON || !e.health)
                continue;
            e.expiresInSec = float(m_pactInMs) / 1000.0f;
            e.expiryPoints = points;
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
