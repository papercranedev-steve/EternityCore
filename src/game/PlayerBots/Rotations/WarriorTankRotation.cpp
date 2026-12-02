/*
 * Warrior tank rotation (user, 2026-11-02): the class mechanics only, no decisions.
 * Doc: .kiro/docs/2026-11-01-warrior-tank.md. Damage warriors: Rotations/WarriorRotation.cpp.
 *
 * Out of combat: Defensive Stance (the tank's home stance) only. Battle Shout and Bloodrage moved
 * into the fight (user, 2026-11-15): out of combat they were cast after every fight.
 *
 * In combat, in this order:
 *   1. Back to Defensive Stance when out of it (x1.3 threat; Taunt, Revenge and Shield Block need
 *      it). Not while a swap for a Commander cast is waiting (TeamBotAI::DoCastWithStance).
 *   2. Bloodrage below BLOODRAGE_BELOW_RAGE and above BLOODRAGE_MIN_HEALTH_PCT (no GCD).
 *   3. Revenge (5 rage, the most threat per rage).
 *   4. Shield Block: attacked, shield, below SHIELD_BLOCK_HEALTH_PCT (strat-20261101-210522: with
 *      "or 2+ attackers" it took the rage Sunder and Shield Slam needed).
 *   5. Shield Slam.
 *   6. Battle Shout when missing, with its cost above the reserve (spare rage, after the threat skills).
 *   7. Sunder Armor.
 *   8. Rage for the dump above the reserve: Cleave (2+ enemies next to the victim) or Heroic
 *      Strike, on the next swing.
 *
 * The reserve (review fight-20261202-223159, 2026-12-02): the rage the next threat skill needs,
 * the dearest of Sunder Armor (known), Shield Bash (a shield: the interrupt module's), Shield Slam
 * (ready within STRIKE_RESERVE_MS) and, for a Heroic Strike dump with 2+ enemies around, Thunder
 * Clap (the threat module's area threat; Cleave is area threat itself). Before: a flat 30 rage,
 * which kept Sunder's 15 behind a 15 rage Heroic Strike. A level 11 tank without Sunder (no money
 * for the trainer) never got 30 rage (18.8 at most) and cast nothing in the whole fight. With
 * Sunder known the line stays 30 (15 + 15); Shield Slam about to come raises it to 35.
 * No Rend for the tank: 15 damage over 9 s for 10 rage, Heroic Strike rank 2 adds 19 damage and
 * 39 threat for 15 rage (spell_threat), about twice the threat per rage.
 *
 * Decisions the rotation no longer makes (user, 2026-11-02), and who makes them:
 *   Charge                 the pull module (PullBehavior, ClassKit::OpenerCharge); the old
 *                          rotation charged every victim out of combat, so stood in Battle Stance.
 *   Thunder Clap opener    the threat module's area threat (ThreatBehavior, stance swap costed).
 *   Demoralizing Shout     the threat module's area threat (ClassKit::AreaThreat); kept up for
 *                          its damage reduction by the mitigation module (MitigationBehavior).
 *   Shield Bash,           the interrupt module (InterruptBehavior, ClassKit::Interrupts); the old
 *   Concussion Blow        rotation stunned on any cast, on moving targets, below 50%.
 *   Shield Wall, Last Stand  the team rescue (RescueAssigner / RescueBehavior).
 *   Taunts                 the team rescue (RescueAssigner / RescueBehavior).
 */

#include "Rotations/ClassRotation.h"
#include "Commander/Perception/Profiles/SpellTags.h"
#include "TeamBotAI.h"
#include "Player.h"
#include "MotionMaster.h"
#include <algorithm>

namespace
{
    float const SHIELD_BLOCK_HEALTH_PCT = 60.0f;
    float const CLEAVE_RADIUS = 8.0f;
    int32 const STRIKE_RESERVE_MS = 1500;       // Shield Slam ready this soon keeps its rage
    uint32 const BLOODRAGE_BELOW_RAGE = 200;    // 20 rage
    float const BLOODRAGE_MIN_HEALTH_PCT = 50.0f;

    class WarriorTankRotation : public ClassRotation
    {
    public:
        using ClassRotation::ClassRotation;

        void UpdateOutOfCombat() override
        {
            // No Battle Shout / Bloodrage here (user, 2026-11-15): rage decays out of combat, so every
            // shout that ran out cost a Bloodrage (health and its cooldown) between fights. Both moved
            // into the fight.
            KeepDefensiveStance();
        }

        void UpdateInCombat() override
        {
            TeamBotAI& bot = m_bot;
            Player* me = bot.me;
            auto const& w = bot.m_spells.warrior;

            // Before the victim check (review 2026-11-26): between two enemies the tank stayed in
            // the stance a Commander swap had left it in, and its next Taunt or Revenge needed a swap.
            if (KeepDefensiveStance())
                return;

            Unit* pVictim = me->GetVictim();
            if (!pVictim)
                return;

            bool const shield = bot.IsWearingShield(me);
            uint32 const rage = me->GetPower(POWER_RAGE);

            // Bloodrage first: no global cooldown, so it costs no threat GCD, and the opening is
            // where the tank is short of rage for Revenge / Sunder. Not when low (it costs health).
            if (rage < BLOODRAGE_BELOW_RAGE && me->GetHealthPercent() > BLOODRAGE_MIN_HEALTH_PCT &&
                Cast(me, w.pBloodrage))
                return;

            if (Cast(pVictim, w.pRevenge))
                return;

            if (shield && !me->GetAttackers().empty() &&
                me->GetHealthPercent() < SHIELD_BLOCK_HEALTH_PCT &&
                Cast(me, w.pShieldBlock))
                return;

            if (shield && Cast(pVictim, w.pShieldSlam))
                return;

            // Battle Shout below the threat skills: only with rage to spare (the same line as the
            // Heroic Strike dump), so it never takes the rage or the GCD Sunder needs. Any
            // warrior's shout of this rank counts.
            bool const cleave = w.pCleave && me->GetEnemyCountInRadiusAround(pVictim, CLEAVE_RADIUS) > 1;
            uint32 const reserve = RageReserve(shield, cleave);

            if (w.pBattleShout && rage >= PowerCost(w.pBattleShout) + reserve &&
                !me->HasAura(w.pBattleShout->Id) && Cast(me, w.pBattleShout))
                return;

            if (Cast(pVictim, w.pSunderArmor))
                return;

            // (where the tank stands: the Commander tank stance module, TankStanceBehavior)

            // Rage left over: on the next swing (no global cooldown).
            SpellEntry const* pDump = cleave ? w.pCleave : w.pHeroicStrike;
            if (pDump && rage >= PowerCost(pDump) + reserve)
                Cast(pVictim, pDump);
        }

    private:
        // The rage kept for the next threat skill (header): the dearest one, a global cooldown
        // casts one of them at a time.
        uint32 RageReserve(bool shield, bool cleaveDump) const
        {
            TeamBotAI const& bot = m_bot;
            Player* me = bot.me;
            auto const& w = bot.m_spells.warrior;
            uint32 reserve = 0;
            auto keep = [&](SpellEntry const* pSpell) { reserve = std::max(reserve, PowerCost(pSpell)); };

            keep(w.pSunderArmor);
            if (shield)
            {
                keep(w.pShieldBash);
                if (w.pShieldSlam)
                {
                    int32 const left = me->GetSpellCooldownLeft(w.pShieldSlam);
                    if (left >= 0 && left <= STRIKE_RESERVE_MS)
                        keep(w.pShieldSlam);
                }
            }
            if (!cleaveDump && w.pThunderClap &&
                me->GetEnemyCountInRadiusAround(me, Commander::SpellTags::AreaRadius(w.pThunderClap)) > 1)
                keep(w.pThunderClap);
            return reserve;
        }

        // True = the stance spell was cast: it goes off on the next spell update, another cast
        // in this tick would replace it. A stance on cooldown does not stop the rotation.
        bool KeepDefensiveStance()
        {
            TeamBotAI& bot = m_bot;
            SpellEntry const* pStance = bot.m_spells.warrior.pDefensiveStance;
            if (!pStance || bot.me->GetShapeshiftForm() == FORM_DEFENSIVESTANCE || bot.m_stanceSwap.spell)
                return false;
            return Cast(bot.me, pStance);
        }
    };
}

std::unique_ptr<ClassRotation> ClassRotations::MakeWarriorTank(TeamBotAI& bot)
{
    return std::make_unique<WarriorTankRotation>(bot);
}
