/*
 * PartyBot Commander boss module: Baron Rivendare, Stratholme (boss doc 2.4, script doc
 * .kiro/docs/2026-11-29-rivendare-script.md).
 *
 * Script: EventAI (creature_ai_scripts 1044001): his aggro sets TYPE_BARON IN_PROGRESS, and
 * instance_stratholme.cpp shuts the gate GO_ZIGGURAT5 (175796) at (4032.69, -3364.54), 28 yd
 * from him; DONE (his death) or FAIL (evade) opens it again. His Unholy Aura (17467) hits
 * everyone within 30 yd (17466's radius) every 2 s; a pulse usually starts him as the party
 * walks in (rivendare-20261129-190529: 5 yd past the gate; -164407 had two bots 22 yd from him
 * for 5 s without it), so the fight's places come from Layout, not only from the pull.
 *
 * Before the pull (BeforePull): a sealed room (BossPrep::seal, Perception/Spatial/SealedRoom.h)
 * from the gate (the south wall's normal, GATE_DEPTH_YD), him and the aura's radius. The generic
 * parts do the rest: the bots follow the leader close near the gate (HumanFollow CLOSE_*), the
 * player walking in starts him (SealedPull), the others walk in behind the tank (PullBehavior),
 * and the party says the gate shuts (voice.boss.sealed.gather).
 *
 * The fixed play (script doc, user 2026-11-29), while it fits (Fits: a healer bot, and a ranged
 * bot with an area spell and the mana for it, or a hunter; decided when the fight starts, given
 * up for the rest of it once it no longer fits):
 *  - Places (BossLayout, before the pull and in the fight): the tank takes him to the north-west
 *    corner (TANK_AT), the ranged and healers stand at the east wall (RANGED_AT), out of the
 *    aura. The layout is also said to the party (voice.boss.rivendare.plan, BossPrep::planKey).
 *  - His skeletons (Raise Dead, 6 every 15 s from fixed points, his pets: the first player they
 *    see within ~18-20 yd, else his victim; then threat, any threat turns them):
 *      melee leave them (STAMP_NO_MELEE, ShapeDoctrine); one whose victim is a melee bot is
 *      that bot's to kill (a kill need, OfferDuties: its hits keep it there anyway);
 *      the tank is stamped MEMBER_PULL_HEAL while skeletons hit it: the healer's heal or shield
 *      turns them to the healer (HealPlanBehavior "Pull heal"); those get EnemyFacts::heading =
 *      that healer (AddFacts), so the area phase waits for them there (AreaWait::Coming);
 *      a hunter (EncounterHelpers::QuickRanged) gets kill needs on the skeletons hitting the
 *      tank or a healer at once, the ones it can shoot first, its pet with it;
 *      FocusAssigner's intercepts of them are taken off the melee bots (OfferDuties).
 *    Fallbacks (default: the others may fail): a skeleton the player hits (his threat on it)
 *    or one not at the ranged STRAY_MS after it appeared is not stamped (the melee may kill it).
 *  - Death Pact (AddFacts): Raise Dead's aura on him (17473, 12 s) triggers Death Pact (17471)
 *    when it ends; every Mindless Skeleton still alive then dies and heals him DEATH_PACT_HEAL
 *    (rivendare-20261129-012342: 12000 in one fight). Each skeleton gets EnemyFacts::
 *    expiresInSec = the aura left and expiryPoints = the fight that heal adds
 *    (Value::FightExtension, his missing health shared out): the kill order and the area
 *    spells' kill value (AreaValue.h) then want them dead before it.
 * Not fitting: none of the fixed play; the skeletons are the generic modules' fodder.
 *
 * In the fight (Refresh): the gate shut with a member surely outside: said once
 * (voice.boss.sealed.locked_out).
 *
 * Known limits: a member left outside only waits at the gate (no way in until the fight is
 * over). TANK_AT and RANGED_AT were taken from where units stood in the recordings, not measured
 * against the walls.
 */

#ifndef MANGOS_COMMANDER_ENCOUNTER_STRATHOLME_RIVENDARE_H
#define MANGOS_COMMANDER_ENCOUNTER_STRATHOLME_RIVENDARE_H

#include "Commander/Encounters/IEncounter.h"
#include "Commander/Perception/Spatial/SealedRoom.h"
#include "ObjectGuid.h"

namespace Commander
{
    class StratholmeRivendare : public IEncounter
    {
    public:
        static constexpr uint32 MAP_ID = 329;
        static constexpr uint32 NPC_RIVENDARE = 10440;
        static constexpr uint32 GO_GATE = 175796;
        static constexpr float GATE_X = 4032.69f;
        static constexpr float GATE_Y = -3364.54f;
        static constexpr float GATE_Z = 115.054f;
        // His spawn point (creature 10440): the room's side, fixed (he walks in the fight).
        static constexpr float HOME_X = 4035.83f;
        static constexpr float HOME_Y = -3336.31f;
        static constexpr float HOME_Z = 115.144f;
        // Half the gate's depth (SealedRoom::depthYd): a guess on the safe side.
        static constexpr float GATE_DEPTH_YD = 1.5f;
        // The way out south of the gate, half its width (SealedRoom::outsideHalfWidthYd): a guess.
        static constexpr float GATE_OUTSIDE_HALF_WIDTH_YD = 6.0f;
        static constexpr uint32 SPELL_UNHOLY_AURA_PULSE = 17466;
        static constexpr float AURA_FALLBACK_YD = 30.0f;
        static constexpr float GATE_SEARCH_YD = 120.0f;
        static constexpr uint32 GATE_SEARCH_RETRY_MS = 5000;
        // A member this near the gate on the outside counts as shut out (not one that ran off).
        static constexpr float LOCKED_OUT_YD = 40.0f;

        // Death Pact (header): Raise Dead's aura on him triggers it when it ends.
        static constexpr uint32 NPC_MINDLESS_SKELETON = 11197;
        static constexpr uint32 SPELL_RAISE_DEAD_AURA = 17473;
        // His heal per skeleton it takes (spell 17471, rivendare-20261129-012342: 2000 each).
        static constexpr float DEATH_PACT_HEAL = 2000.0f;

        // The fixed play's places (header): the north-west corner by the north-west skeleton
        // point (17475), the middle of the east wall by the east one (17479); 35 yd apart.
        static constexpr float TANK_AT_X = 4016.0f;
        static constexpr float TANK_AT_Y = -3339.0f;
        static constexpr float RANGED_AT_X = 4049.0f;
        static constexpr float RANGED_AT_Y = -3351.0f;
        // A skeleton not at the ranged this long after it appeared: the melee may kill it.
        static constexpr uint32 STRAY_MS = 7000;
        // Its victim within this of RANGED_AT counts as at the ranged.
        static constexpr float AT_RANGED_YD = 12.0f;
        // A skeleton's hits on the member it is on, over this long: what taking it away saves
        // (the kill need's and the pull heal's points, with its Death Pact points).
        static constexpr float HITS_SEC = 6.0f;
        // Fighting away from the corner: the ranged's and healers' output over this long is lost
        // (BossLayout::points; the tank's walk back is weighed against it).
        static constexpr float PLACE_LOSS_SEC = 10.0f;

        char const* GetId() const override { return "rivendare"; }
        bool Matches(WorldModel const& world, uint32 mapId) const override;
        void Refresh(TeamBotAI* bot, WorldModel const& world) override;
        void AddFacts(WorldModel& world) override;
        void ShapeDoctrine(WorldModel const& world, TeamPlan& plan) override;
        void OfferDuties(WorldModel const& world, TeamPlan const& plan, std::vector<DutyNeed>& needs) const override;
        void BeforePull(WorldModel const& world, std::vector<BossPrep>& out) const override;
        void Layout(WorldModel const& world, BossLayout& out) const override;
        void OnReset() override;

    private:
        static SealedRoom Room();
        static BossLayout Places(ObjectGuid boss);
        static bool Fits(WorldModel const& world);
        static PartyMemberFacts const* PullHealer(WorldModel const& world);
        void ReadDeathPact(TeamBotAI* bot, WorldModel const& world);
        void CheckGate(TeamBotAI* bot, WorldModel const& world);
        void DecidePlay(WorldModel const& world);
        // Header: a skeleton the melee may kill (the player hits it, or it strayed).
        bool LeftToMelee(WorldModel const& world, EnemyFacts const& e) const;

        ObjectGuid m_gate;
        uint32 m_lastSearchMs = 0;
        bool m_lockedOutSaid = false;
        // Ms until his Death Pact (Raise Dead's aura left), read in Refresh; 0 = no aura.
        uint32 m_pactInMs = 0;
        // The fixed play (header): decided when the fight starts, given up once it does not fit.
        bool m_decided = false;
        bool m_scripted = false;
    };
}

#endif
