/*
 * PartyBot Commander boss module: Archaedas, Uldaman (doc .kiro/docs/dungeon-encounters/bosses/
 * uldaman-archaedas.md).
 *
 * Match: map 70 and Archaedas (2748) among the enemies.
 *
 * The one fact it adds: his wall minions (Earthen Custodian 7309, Hallshaper 7077, Guardian
 * 7076) and the two Vault Warders (10120) go away when he dies (instance_uldaman.cpp, DONE:
 * DespawnMinion on every one of them). Each gets EnemyFacts::vanishesWith = him while he lives,
 * so an area spell on them is worth nothing (AreaValue.h "Vanishes with"): the mage's
 * Blizzard goes to him alone, which the single-target filler does faster
 * (user 2026-11-30, archaedas-20261130-172417). Everything else (the ability sheet, the altar,
 * the kill order) is generic.
 */

#ifndef MANGOS_COMMANDER_ENCOUNTER_ULDAMAN_ARCHAEDAS_H
#define MANGOS_COMMANDER_ENCOUNTER_ULDAMAN_ARCHAEDAS_H

#include "Commander/Encounters/IEncounter.h"
#include "Commander/Perception/WorldModel.h"

namespace Commander
{
    class UldamanArchaedas : public IEncounter
    {
    public:
        static constexpr uint32 MAP_ID = 70;
        static constexpr uint32 NPC_ARCHAEDAS = 2748;

        char const* GetId() const override { return "archaedas"; }
        bool Matches(WorldModel const& world, uint32 mapId) const override;
        void AddFacts(WorldModel& world) override;
        void OnReset() override {}

    private:
        static bool IsMinion(uint32 entry);
    };
}

#endif
