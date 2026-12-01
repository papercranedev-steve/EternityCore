#include "Commander/Behaviors/Arbiter.h"
#include "Commander/Behaviors/Constraints.h"
#include "Commander/Behaviors/CurrentAction.h"
#include "Commander/BotDirectives.h"
#include "Commander/Commands/BotSpeech.h"
#include "Commander/CommanderMgr.h"
#include "TeamBotAI.h"
#include "GameObject.h"
#include "Map.h"
#include "MotionMaster.h"
#include "Pet.h"
#include "Spell.h"
#include "SpellEntry.h"
#include "Timer.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace Commander
{
    namespace
    {
        // Fix: the arbiter charges a cast for ending the one in progress (CurrentAction::
        // InterruptCost, "ends the cast"), but a player's non-triggered spell is refused while
        // another one is cast (Spell::prepare: SPELL_FAILED_SPELL_IN_PROGRESS): a player stops
        // the cast first. strat-20261125-233314: attacked during Aimed Shot, the hunter's Feign
        // Death failed 7 times, the rescue gave up and he finished the cast under the hits;
        // Rapid Fire / Bestial Wrath failed 17 times, healers' heals 19 times that evening.
        // A channel needs nothing: Spell::prepare skips it and the new cast ends it.
        // Only when the new spell can go now (timers, power, range), else the cast is kept.
        void EndCastInProgress(TeamBotAI* bot, Unit* pTarget, SpellEntry const* spell)
        {
            Player* me = bot->me;
            Spell const* current = me->GetCurrentSpell(CURRENT_GENERIC_SPELL);
            if (!current || current->getState() != SPELL_STATE_PREPARING || !current->m_spellInfo ||
                current->m_spellInfo->Id == spell->Id)
                return;
            bool const canGo = pTarget ? bot->CanTryToCastSpell(pTarget, spell)
                                       : me->IsSpellReady(spell) && !me->HasGCD(spell);
            if (canGo)
                me->InterruptSpell(CURRENT_GENERIC_SPELL, false);
        }

        char const* ActionName(BotActionType type)
        {
            switch (type)
            {
                case BotActionType::Cast:   return "cast";
                case BotActionType::Attack: return "attack";
                case BotActionType::MoveTo: return "move";
                case BotActionType::StopMove: return "stop";
                case BotActionType::Backpedal: return "backpedal";
                case BotActionType::Chase:  return "chase";
                case BotActionType::StopChase: return "stop-chase";
                case BotActionType::Hold:   return "hold";
                case BotActionType::KeepWalking: return "keep-walking";
                case BotActionType::Rest:   return "rest";
                case BotActionType::HoldFire: return "holdfire";
                case BotActionType::DropTarget: return "drop-target";
                case BotActionType::Retreat: return "retreat";
                case BotActionType::UseObject: return "use";
                case BotActionType::UseItem: return "use-item";
                case BotActionType::Resurrect: return "resurrect";
                case BotActionType::PetAttack: return "pet-attack";
                case BotActionType::PetFollow: return "pet-follow";
                case BotActionType::PetStay: return "pet-stay";
                case BotActionType::PetAutocastOn: return "pet-autocast-on";
                case BotActionType::PetAutocastOff: return "pet-autocast-off";
                case BotActionType::PetCast: return "pet-cast";
            }
            return "?";
        }

        // Every module walk runs at run speed. MoveSplineInit takes walk mode from the movement
        // flags when the order does not say (MOVEFLAG_WALK_MODE stays after FollowMovementGenerator's
        // last short step, < 2 yd, or a chase spread / back step), so a plain MovePoint after one
        // walked at 2.5 yd/s (strat-20261108-174726: the priest crossed the fight walking).
        void RunTo(Player* me, float x, float y, float z)
        {
            me->GetMotionMaster()->MovePoint(0, x, y, z, MOVE_PATHFINDING | MOVE_RUN_MODE);
        }

        bool IsPetAction(BotActionType type)
        {
            switch (type)
            {
                case BotActionType::PetAttack:
                case BotActionType::PetFollow:
                case BotActionType::PetStay:
                case BotActionType::PetAutocastOn:
                case BotActionType::PetAutocastOff:
                case BotActionType::PetCast:
                    return true;
                default:
                    return false;
            }
        }

        // Moves the pet: at most one per tick. Autocast toggles do not conflict with each other.
        bool IsPetCommand(BotActionType type)
        {
            return type == BotActionType::PetAttack || type == BotActionType::PetFollow ||
                   type == BotActionType::PetStay;
        }

        // The original rotation still runs in the tick the action executed (Arbiter::Run).
        bool LetsRotationRun(BotActionType type)
        {
            return type == BotActionType::Attack || type == BotActionType::Backpedal ||
                   type == BotActionType::StopMove || type == BotActionType::Chase ||
                   type == BotActionType::StopChase || type == BotActionType::UseItem;
        }

        // Arbiter.h "Two channels".
        enum class Channel : uint8 { Move, Act, Exclusive };

        Channel ChannelOf(BotActionType type)
        {
            switch (type)
            {
                case BotActionType::MoveTo:
                case BotActionType::Backpedal:
                case BotActionType::Chase:
                case BotActionType::KeepWalking:
                    return Channel::Move;
                case BotActionType::Cast:
                case BotActionType::UseItem:
                case BotActionType::Attack:
                case BotActionType::HoldFire:
                    return Channel::Act;
                default:
                    return Channel::Exclusive;
            }
        }

        // `act` can be done while `move` goes on: an instant cast that does not need the bot
        // to stop (no cast time, not a channel moving ends, not an auto shot; a spell that must
        // face its target only when the bot faces it already: DoCastSpell would stop the walk
        // to turn), or a target switch / stop hitting that is not against a chase (a chase
        // attacks its own target).
        bool GoTogether(TeamBotAI const* bot, Proposal const& move, Proposal const& act)
        {
            Player* me = bot->me;
            switch (act.action.type)
            {
                case BotActionType::Cast:
                case BotActionType::UseItem:
                {
                    SpellEntry const* spell = act.action.spell;
                    if (!spell || CurrentAction::NeedsStandingStill(bot, spell) || spell->IsAutoRepeatRangedSpell())
                        return false;
                    // Turned first (Blink): the walk would turn it back.
                    if (act.action.facing >= 0.0f)
                        return false;
                    if (act.action.target.IsEmpty() || act.action.target == me->GetObjectGuid() || !spell->IsNeedFaceTarget())
                        return true;
                    Unit const* target = me->GetMap()->GetUnit(act.action.target);
                    return target && me->IsFacingTarget(target);
                }
                case BotActionType::Attack:
                case BotActionType::HoldFire:
                    return move.action.type != BotActionType::Chase;
                default:
                    return false;
            }
        }

        // Cast failures per (target, spell) for the eyes (BotDirectives CastFailure).
        void NoteCastOutcome(BotDirectives& directives, Proposal const& p, bool executed, uint32 nowMs)
        {
            if (p.action.type != BotActionType::Cast || !p.action.spell)
                return;
            if (executed)
                directives.NoteCastExecuted(p.action.spell->Id);
            else
                directives.NoteCastFailed(p.action.target, p.action.spell->Id, nowMs);
        }

        // Highest tier first, then the highest score inside the tier.
        bool IsBetter(Proposal const& a, Proposal const& b)
        {
            if (a.tier != b.tier)
                return a.tier < b.tier;
            return a.score > b.score;
        }

        char const* VetoName(VetoType type)
        {
            switch (type)
            {
                case VetoType::None:   return "none";

                case VetoType::Heal:   return "no-heal";
            }
            return "?";
        }

        std::string TargetName(TeamBotAI const* bot, ObjectGuid guid)
        {
            if (guid.IsEmpty())
                return "self";
            if (guid.IsGameObject())
            {
                if (GameObject* go = bot->me->GetMap()->GetGameObject(guid))
                    return go->GetName();
                return guid.GetString();
            }
            if (Unit* unit = bot->me->GetMap()->GetUnit(guid))
                return unit->GetName();
            return guid.GetString();
        }

        CandidateRecord MakeRecord(std::string what, Proposal const& p)
        {
            CandidateRecord r;
            r.source = p.source;
            r.what = std::move(what);
            r.kind = p.kind;
            r.tier = uint8(p.tier);
            r.score = p.score;
            r.valued = p.valued;
            r.benefit = p.benefit;
            r.cost = p.cost;
            r.reason = p.reason;
            if (p.interruptCost > 0.0f)
            {
                char buf[96];
                snprintf(buf, sizeof(buf), " [cost +%.2f: %s]", p.interruptCost, p.interrupts);
                r.reason += buf;
            }
            return r;
        }
    }

    std::string Arbiter::Describe(TeamBotAI const* bot, Proposal const& p)
    {
        char buf[200];
        if (p.kind == ProposalKind::Veto)
        {
            snprintf(buf, sizeof(buf), "%s %s spell%u", VetoName(p.veto.type),
                TargetName(bot, p.veto.target).c_str(), p.veto.spellId);
            return buf;
        }
        if (p.action.type == BotActionType::UseItem)
        {
            snprintf(buf, sizeof(buf), "%s %s item%u spell%u", ActionName(p.action.type),
                TargetName(bot, p.action.target).c_str(), p.action.itemId, p.action.spell ? p.action.spell->Id : 0);
            return buf;
        }
        snprintf(buf, sizeof(buf), "%s %s spell%u", p.kind == ProposalKind::HealOrder ? "heal" : ActionName(p.action.type),
            TargetName(bot, p.action.target).c_str(), p.action.spell ? p.action.spell->Id : 0);
        return buf;
    }

    bool Arbiter::Run(TeamBotAI* bot, WorldModel const& world, TeamPlan const& plan,
                      BehaviorList const& behaviors)
    {
        std::vector<IBehavior const*> active;
        for (auto const& slot : behaviors)
            if (slot->enabled.load(std::memory_order_relaxed) && slot->module->AppliesTo(bot))
                active.push_back(slot->module.get());

        if (active.empty())
            return false;

        uint32 const now = WorldTimer::getMSTime();
        BotDirectives& directives = bot->Directives();

        // Decisions modules take over from the class rotation (taunts, escapes, interrupts,
        // heals, Fade). Renewed every tick; they expire by themselves if the module is disabled
        // or the Commander is turned off. A heal order of the last tick is dropped below: no
        // order now = no heal (rest).
        for (size_t i = 0; i < size_t(Takeover::Count); ++i)
        {
            Takeover const what = Takeover(i);
            bool taken = false;
            for (IBehavior const* b : active)
            {
                if (b->TakesOver(what, bot, world, plan))
                {
                    directives.TakeOver(what, now, TAKEOVER_MS);
                    taken = true;
                    break;
                }
            }
            // Stance is taken over only while the party fights (the stance modules' TakesOver
            // checks world.InFight). When the fight ends, end the lease now instead of holding
            // the bot still for the rest of TAKEOVER_MS: the stance modules stop proposing a
            // spot at once (InFight false), but IsStanceControlled stayed true until the lease
            // expired, so follow was blocked and the bot stood where it last fought for up to 3 s.
            if (what == Takeover::Stance && !taken && !world.InFight(bot->me->IsInCombat()))
                directives.Release(what);
        }
        directives.ClearHealOrder();

        std::vector<Proposal> proposals;
        for (IBehavior const* b : active)
            b->Propose(bot, world, plan, proposals);

        if (proposals.empty())
        {
            // The first tick without a proposal after one with: an empty record, once. Without it
            // the log and the review showed the last proposal as what the bot was doing: "pull
            // hold, 4.2 s ago" for a rogue no module proposed anything to for 20 s
            // (stockade-20261114-203133). The class rotation may still act on such a tick.
            std::deque<DecisionRecord> const& log = directives.GetDecisionLog();
            if (!log.empty() && !log.back().candidates.empty())
            {
                DecisionRecord none;
                none.timeMs = now;
                directives.RecordDecision(std::move(none));
                directives.SetLastDecision(now, "no proposal");
            }
            return false;
        }

        for (IBehavior const* b : active)
            b->Adjust(bot, world, proposals);

        // What the bot is doing now has a value (Behaviors/CurrentAction.h): a valued proposal
        // that ends the running cast, channel or walk pays for it. Unvalued ones are orders.
        CurrentAction::State const current = CurrentAction::Read(bot, world, plan);
        bool const anyCurrent = current.Casting() || current.walkOwner;
        if (anyCurrent)
        {
            for (Proposal& p : proposals)
            {
                if (p.kind != ProposalKind::Replace || !p.valued || IsPetAction(p.action.type))
                    continue;
                char const* what = "";
                float const extra = CurrentAction::InterruptCost(bot, current, p.action, what);
                if (extra <= 0.0f)
                    continue;
                p.interruptCost = extra;
                p.interrupts = what;
                p.cost += extra;
                p.score = p.benefit - p.cost;
            }
        }

        DecisionRecord record;
        record.timeMs = now;

        // Value-scored proposals that are not worth it, and vetoes.
        std::vector<Proposal> replace;
        std::vector<Proposal> petActions;
        std::vector<Proposal> healOrders;
        uint32 const vetoMs = VETO_MS;
        for (Proposal const& p : proposals)
        {
            // The brain's constraints, whichever module proposed it (Constraints.h).
            if (char const* constraint = Constraints::Broken(bot, world, plan, p, now))
            {
                record.candidates.push_back(MakeRecord(Describe(bot, p), p));
                CandidateRecord& r = record.candidates.back();
                r.result = CandidateRecord::Result::Forbidden;
                r.reason = std::string(constraint) + " (" + p.reason + ")";
                continue;
            }
            // A heal order's mana ranks it but does not drop it (Proposal::manaCost).
            float const dropCost = p.kind == ProposalKind::HealOrder ? p.cost - p.manaCost : p.cost;
            if (p.valued && p.benefit <= dropCost)
            {
                record.candidates.push_back(MakeRecord(Describe(bot, p), p));
                record.candidates.back().result = CandidateRecord::Result::Dropped;
                continue;
            }
            if (p.kind == ProposalKind::Veto)
            {
                directives.AddVeto(p.veto, now, vetoMs);
                record.candidates.push_back(MakeRecord(Describe(bot, p), p));
                record.candidates.back().result = CandidateRecord::Result::VetoSet;
                continue;
            }
            if (p.kind == ProposalKind::HealOrder)
            {
                healOrders.push_back(p);
                continue;
            }
            if (IsPetAction(p.action.type))
            {
                petActions.push_back(p);
                continue;
            }
            replace.push_back(p);
        }

        std::stable_sort(replace.begin(), replace.end(), IsBetter);
        std::stable_sort(petActions.begin(), petActions.end(), IsBetter);
        std::stable_sort(healOrders.begin(), healOrders.end(), IsBetter);

        // The best heal order waits for the rotation's heal step (this tick, unless a Replace
        // below executes; the order is proposed again next tick then). Its lifetime stays one
        // bot interval on purpose: it is an order for this tick only (cleared at the start of
        // every run), not a decision kept between ticks like takeovers and vetoes.
        for (size_t i = 0; i < healOrders.size(); ++i)
        {
            record.candidates.push_back(MakeRecord(Describe(bot, healOrders[i]), healOrders[i]));
            if (i == 0)
            {
                directives.SetHealOrder(healOrders[i], healOrders[i].tier <= ProposalTier::Urgent,
                                        now, sCommanderMgr.GetBotUpdateInterval());
                record.candidates.back().result = CandidateRecord::Result::OrderSet;
            }
        }
        // A heal order and a Replace compete for the same tick (a Replace skips the rotation and
        // with it the heal step): one in a lower tier, or lower in score in the same tier, than
        // the heal order stands down. Attack / Backpedal let the rotation run, they are kept.
        Proposal const* bestHeal = healOrders.empty() ? nullptr : &healOrders.front();

        bool executed = false;
        bool endedCurrent = false;
        bool rotationMayRun = false;
        size_t const firstReplaceRecord = record.candidates.size();
        Proposal const* primary = nullptr;
        if (!replace.empty())
        {
            ProposalTier const topTier = replace.front().tier;
            for (Proposal const& p : replace)
            {
                record.candidates.push_back(MakeRecord(Describe(bot, p), p));
                CandidateRecord& r = record.candidates.back();

                // Lower tiers are only considered when nothing in the top tier exists,
                // not when the top tier failed to execute.
                if (p.tier != topTier)
                {
                    r.result = CandidateRecord::Result::LowerTier;
                    continue;
                }
                if (executed)
                    continue;   // NotTried
                // A walk and an instant heal order go together (Arbiter.h "Two channels"): the
                // walk does not stand down, the heal goes with it below.
                bool const walksWithHeal = bestHeal && ChannelOf(p.action.type) == Channel::Move &&
                                           GoTogether(bot, p, *bestHeal);
                if (bestHeal && !walksWithHeal && !LetsRotationRun(p.action.type) && IsBetter(*bestHeal, p))
                {
                    r.result = bestHeal->tier != p.tier ? CandidateRecord::Result::LowerTier
                                                        : CandidateRecord::Result::NotTried;
                    continue;
                }

                if (Execute(bot, p))
                {
                    executed = true;
                    endedCurrent = p.interruptCost > 0.0f;
                    // A target switch only changes the victim: the original rotation can act on
                    // the new target in the same tick. Otherwise a tank switching between loose
                    // adds every tick never casts Thunder Clap or Sunder (combat scenario 9).
                    // Walking backwards is the same: the tank keeps hitting and building threat.
                    rotationMayRun = LetsRotationRun(p.action.type);
                    r.result = CandidateRecord::Result::Executed;
                    directives.SetLastDecision(now, std::string(p.source) + " " + r.what);
                    directives.NoteExecuted(p, now);
                    NoteCastOutcome(directives, p, true, now);
                    BotSpeech::OnExecuted(bot, p, now);
                    primary = &p;
                }
                else
                {
                    r.result = CandidateRecord::Result::Failed;
                    NoteCastOutcome(directives, p, false, now);
                }
            }
            if (!executed && !(bestHeal && IsBetter(*bestHeal, replace.front())))
                directives.SetLastDecision(now, "failed: " + std::string(replace.front().source) + " " + Describe(bot, replace.front()));
        }

        // The other channel (Arbiter.h "Two channels"): the executed proposal moves the bot or
        // acts; the best proposal of the other channel that goes with it runs too (the tank's
        // shout or target switch while walking backwards to its corner; strat-20261108-200046:
        // the walk won every tick and the shout never went out). Its own best tier, not the
        // winner's: moving and acting do not take from each other.
        if (primary && primary->tier != ProposalTier::Override && ChannelOf(primary->action.type) != Channel::Exclusive)
        {
            Channel const want = ChannelOf(primary->action.type) == Channel::Move ? Channel::Act : Channel::Move;
            bool tierSet = false;
            ProposalTier secondTier = ProposalTier::Routine;
            // The walk won and the best heal order is an instant that goes with it (Power Word:
            // Shield, Renew, Rejuvenation, Swiftmend...): cast it now, unless an action that goes
            // with the walk is better (user 2026-11-29: a healer walking out of a cleave still
            // heals with what needs no standing still). Before, the walk skipped the heal step.
            bool healWent = false;
            if (want == Channel::Act && bestHeal && GoTogether(bot, *primary, *bestHeal))
            {
                bool actBetter = false;
                for (size_t i = 0; i < replace.size() && !actBetter; ++i)
                {
                    Proposal const& p = replace[i];
                    CandidateRecord const& r = record.candidates[firstReplaceRecord + i];
                    actBetter = &p != primary && ChannelOf(p.action.type) == Channel::Act &&
                        (r.result == CandidateRecord::Result::NotTried || r.result == CandidateRecord::Result::LowerTier) &&
                        GoTogether(bot, *primary, p) && IsBetter(p, *bestHeal);
                }
                if (!actBetter && bot->CastHealOrder())
                {
                    CandidateRecord& r = record.candidates[firstReplaceRecord - healOrders.size()];
                    r.result = CandidateRecord::Result::Executed;
                    r.reason += " [with the walk]";
                    NoteCastOutcome(directives, *bestHeal, true, now);
                    directives.SetLastDecision(now, std::string(primary->source) + " " + Describe(bot, *primary) +
                                                    " + heal " + Describe(bot, *bestHeal));
                    healWent = true;
                }
            }
            for (size_t i = 0; i < replace.size() && !healWent; ++i)
            {
                Proposal const& p = replace[i];
                CandidateRecord& r = record.candidates[firstReplaceRecord + i];
                if (&p == primary || ChannelOf(p.action.type) != want ||
                    (r.result != CandidateRecord::Result::NotTried && r.result != CandidateRecord::Result::LowerTier))
                    continue;
                if (tierSet && p.tier != secondTier)
                    break;      // a lower tier of this channel: only when its top tier has none
                Proposal const& move = want == Channel::Move ? p : *primary;
                Proposal const& act = want == Channel::Act ? p : *primary;
                if (!GoTogether(bot, move, act))
                    continue;
                if (bestHeal && !LetsRotationRun(p.action.type) && IsBetter(*bestHeal, p))
                    continue;
                tierSet = true;
                secondTier = p.tier;
                if (!Execute(bot, p))
                {
                    r.result = CandidateRecord::Result::Failed;
                    NoteCastOutcome(directives, p, false, now);
                    continue;
                }
                r.result = CandidateRecord::Result::Executed;
                NoteCastOutcome(directives, p, true, now);
                r.reason += " [with the ";
                r.reason += want == Channel::Act ? "walk]" : "action]";
                rotationMayRun = rotationMayRun && LetsRotationRun(p.action.type);
                endedCurrent = endedCurrent || p.interruptCost > 0.0f;
                directives.SetLastDecision(now, std::string(move.source) + " " + Describe(bot, move) + " + " +
                                                std::string(act.source) + " " + Describe(bot, act));
                // The action last: CurrentAction reads the last executed cast (its order's worth).
                directives.NoteExecuted(move, now);
                directives.NoteExecuted(act, now);
                BotSpeech::OnExecuted(bot, p, now);
                break;
            }
        }

        // Pet actions, besides the bot's own action: every autocast toggle, and the best pet
        // command that executes. During a retreat RetreatBehavior calls the pet back itself.
        bool const retreating = !replace.empty() && replace.front().tier == ProposalTier::Override;
        bool petCommanded = false;
        bool petCast = false;       // one cast per tick: the pet's global cooldown
        for (Proposal const& p : petActions)
        {
            record.candidates.push_back(MakeRecord(Describe(bot, p), p));
            CandidateRecord& r = record.candidates.back();
            bool const command = IsPetCommand(p.action.type);
            bool const cast = p.action.type == BotActionType::PetCast;
            if (command && retreating)
            {
                r.result = CandidateRecord::Result::LowerTier;
                continue;
            }
            if ((command && petCommanded) || (cast && petCast))
                continue;   // NotTried
            if (Execute(bot, p))
            {
                r.result = CandidateRecord::Result::Executed;
                petCommanded = petCommanded || command;
                petCast = petCast || cast;
            }
            else
                r.result = CandidateRecord::Result::Failed;
        }

        // The running action as a candidate of its own, so the log shows what it was worth.
        if (anyCurrent)
        {
            CandidateRecord r;
            char buf[64];
            if (current.Casting())
            {
                snprintf(buf, sizeof(buf), "continue spell%u", current.spell->Id);
                r.source = current.keepFrom;
                r.reason = current.keepReason;
                r.benefit = current.keep;
            }
            else
            {
                snprintf(buf, sizeof(buf), "keep walking");
                r.source = current.walkOwner;
                r.reason = "the walk's order";
                r.benefit = current.walkKeep;
            }
            r.what = buf;
            r.valued = true;
            r.score = r.benefit;
            r.result = endedCurrent ? CandidateRecord::Result::Ended : CandidateRecord::Result::Kept;
            record.candidates.push_back(std::move(r));
        }

        directives.RecordDecision(std::move(record));
        return executed && !rotationMayRun;
    }

    bool Arbiter::Execute(TeamBotAI* bot, Proposal const& proposal)
    {
        Player* me = bot->me;
        BotAction const& action = proposal.action;

        // A resting bot (RestBehavior) gets up for anything else. Pet actions are not the bot's own.
        if (action.type == BotActionType::Rest)
            return bot->StartResting();
        if (!IsPetAction(action.type) && !me->IsStandingUp())
            me->SetStandState(UNIT_STAND_STATE_STAND);

        // The target is a gameobject, not a unit: handled before the unit lookup below.
        if (action.type == BotActionType::UseObject)
            return ExecuteUseObject(bot, action);
        // The target is dead (maybe a ghost elsewhere, its corpse here).
        if (action.type == BotActionType::Resurrect)
            return bot->CastResurrection(action.spell, action.target);

        Unit* pTarget = nullptr;
        if (!action.target.IsEmpty())
        {
            pTarget = me->GetMap()->GetUnit(action.target);
            if (!pTarget || !pTarget->IsInWorld() || !pTarget->IsAlive())
                return false;
        }

        switch (action.type)
        {
            case BotActionType::Cast:
            {
                if (!action.spell)
                    return false;
                // Feign Death waits for the last Auto Shot to land (TeamBotAI::AutoShotLandsInMs):
                // its hit would end it at once. Up to then no new shot and nothing else from the
                // rotation (true: done this tick); the rescue proposes it again next tick.
                // All 5 Feign Deaths of 2026-11-25 ended within 0.7 s; in strat-20261125-225806
                // and -233532 the hit of a shot fired just before is seen ending it.
                if (action.spell->HasAura(SPELL_AURA_FEIGN_DEATH) && bot->AutoShotLandsInMs())
                {
                    if (me->GetCurrentSpell(CURRENT_AUTOREPEAT_SPELL))
                        me->InterruptSpell(CURRENT_AUTOREPEAT_SPELL, true);
                    return true;
                }
                EndCastInProgress(bot, action.atPoint || action.facing >= 0.0f ? nullptr : (pTarget ? pTarget : me),
                                  action.spell);
                if (action.atPoint)
                    return bot->DoCastAt(action.x, action.y, action.z, action.spell) == SPELL_CAST_OK;
                if (action.facing >= 0.0f)
                {
                    if (action.jumpTurn && bot->OrderJumpCast(action.spell, action.facing))
                        return true;
                    return bot->DoCastFacing(action.facing, action.spell) == SPELL_CAST_OK;
                }
                Unit* pCastTarget = pTarget ? pTarget : me;
                // A warrior swaps stance first when needed (Thunder Clap or Mocking Blow from
                // Defensive Stance): TeamBotAI::DoCastWithStance, doc 2026-11-01-warrior-tank.md.
                if (action.prepResets)
                {
                    // The spell is on cooldown until the reset is cast (Cold Snap, Preparation).
                    if (!bot->CastPrepSpell(action.prepSpell) || !bot->CanCastWithStance(pCastTarget, action.spell))
                        return false;
                }
                else
                {
                    if (!bot->CanCastWithStance(pCastTarget, action.spell))
                        return false;
                    if (!bot->CastPrepSpell(action.prepSpell))
                        return false;
                }
                // Fix: an auto-repeat shot (Auto Shot, ranged pull) cast on a unit that is not the
                // bot's victim is cancelled by PartyBotAI::UpdateAI on the next tick ("stop auto
                // shot if no target") before its 0.5 s wind-up ends when the bot ticks faster than
                // that. Set the victim without melee (Unit::Attack, meleeAttack = false: no chase,
                // no combat by itself) so the shot is kept.
                if (action.spell->IsAutoRepeatRangedSpell() && pTarget && me->GetVictim() != pTarget &&
                    bot->IsValidHostileTarget(pTarget))
                {
                    if (me->IsMounted())
                        me->RemoveSpellsCausingAura(SPELL_AURA_MOUNTED);
                    me->Attack(pTarget, false);
                }
                if (bot->DoCastWithStance(pCastTarget, action.spell) != SPELL_CAST_OK)
                    return false;
                if (action.dropTarget && pTarget && me->GetVictim() == pTarget)
                    me->AttackStop();
                return true;
            }
            case BotActionType::Attack:
            {
                if (!pTarget || me->GetVictim() == pTarget || !bot->IsValidHostileTarget(pTarget))
                    return false;
                if (me->IsMounted())    // Unit::Attack refuses while mounted
                    me->RemoveSpellsCausingAura(SPELL_AURA_MOUNTED);
                if (!bot->AttackStart(pTarget))
                    return false;
                // Fix: Unit::Attack does not retarget a running Auto Shot / wand, and the rotations
                // only start one when none is active, so a hunter or wand user kept shooting the old
                // target (also the one it is about to pull aggro from). Stop it; the rotation starts
                // it again on the new victim (this tick for hunters, next tick for wands).
                if (Spell* autoRepeat = me->GetCurrentSpell(CURRENT_AUTOREPEAT_SPELL))
                    if (autoRepeat->m_targets.getUnitTargetGuid() != pTarget->GetObjectGuid())
                        me->InterruptSpell(CURRENT_AUTOREPEAT_SPELL, true);
                return true;
            }
            case BotActionType::MoveTo:
            {
                if (me->HasUnitState(UNIT_STATE_ROOT))
                    return false;
                RunTo(me, action.x, action.y, action.z);
                bot->Directives().HoldMovement(WorldTimer::getMSTime(), action.holdMs, proposal.source);
                return true;
            }
            case BotActionType::StopMove:
            {
                // Only a module's own walk (BotActionType::StopMove): another module's MoveTo
                // or a player command started since then is left alone.
                BotDirectives& directives = bot->Directives();
                char const* owner = directives.GetMovementOwner(WorldTimer::getMSTime());
                if (!owner || !proposal.source || strcmp(owner, proposal.source) != 0)
                    return false;
                directives.ReleaseMovement();
                if (!me->IsStopped())
                    me->StopMoving();
                me->GetMotionMaster()->Clear(false, true);
                me->GetMotionMaster()->MoveIdle();
                return true;
            }
            case BotActionType::Backpedal:
            {
                Position3 to;
                to.x = action.x;
                to.y = action.y;
                to.z = action.z;
                if (!bot->OrderBackpedal(to, action.target, action.holdMs))
                    return false;
                // Original follow / chase off while walking (the order is renewed every tick).
                bot->Directives().HoldMovement(WorldTimer::getMSTime(), action.holdMs);
                return true;
            }
            case BotActionType::Chase:
            {
                if (!pTarget || !bot->IsValidHostileTarget(pTarget))
                    return false;
                if (me->GetVictim() != pTarget)
                {
                    if (me->IsMounted())    // Unit::Attack refuses while mounted
                        me->RemoveSpellsCausingAura(SPELL_AURA_MOUNTED);
                    if (!bot->AttackStart(pTarget))
                        return false;
                }
                // (x = angle, y = gap, 0 = the default one)
                return bot->OrderChase(pTarget, action.x,
                                       action.y > 0.0f ? action.y : TeamBotAI::DEFAULT_CHASE_GAP);
            }
            case BotActionType::StopChase:
            {
                if (me->GetMotionMaster()->GetCurrentMovementGeneratorType() != CHASE_MOTION_TYPE)
                    return false;
                if (!me->IsStopped())
                    me->StopMoving();
                me->GetMotionMaster()->Clear(false, true);
                me->GetMotionMaster()->MoveIdle();
                return true;
            }
            case BotActionType::Hold:
            case BotActionType::KeepWalking:
                return true;
            case BotActionType::HoldFire:
            {
                if (me->GetCurrentSpell(CURRENT_AUTOREPEAT_SPELL))
                    me->InterruptSpell(CURRENT_AUTOREPEAT_SPELL, true);
                if (me->HasUnitState(UNIT_STATE_MELEE_ATTACKING))
                {
                    // Keep the victim so the original AI resumes on it (AttackStart re-enables melee).
                    me->ClearUnitState(UNIT_STATE_MELEE_ATTACKING);
                    if (Unit* pVictim = me->GetVictim())
                        me->SendMeleeAttackStop(pVictim);
                }
                return true;
            }
            case BotActionType::DropTarget:
            {
                if (!pTarget || me->GetVictim() != pTarget)
                    return false;
                if (me->GetCurrentSpell(CURRENT_AUTOREPEAT_SPELL))
                    me->InterruptSpell(CURRENT_AUTOREPEAT_SPELL, true);
                me->AttackStop();
                if (me->GetMotionMaster()->GetCurrentMovementGeneratorType() == CHASE_MOTION_TYPE)
                {
                    if (!me->IsStopped())
                        me->StopMoving();
                    me->GetMotionMaster()->Clear(false, true);
                    me->GetMotionMaster()->MoveIdle();
                }
                return true;
            }
            case BotActionType::Retreat:
            {
                // Every hit extends the enemy's leash, and the whole assisting group shares one
                // timer (combat scenario 11, 1.5): drop the target completely. HoldFire keeps the
                // victim and melee would resume; AttackStop clears it.
                if (me->GetCurrentSpell(CURRENT_AUTOREPEAT_SPELL))
                    me->InterruptSpell(CURRENT_AUTOREPEAT_SPELL, true);
                if (me->GetVictim())
                    me->AttackStop();

                // Pets count as attackers too. Same server path as the player's "Follow" button
                // (Unit::HandlePetCommand: AttackStop, interrupt, MoveFollow). Only re-sent when the
                // pet attacks again (defensive pets hit back) so it is not restarted every tick.
                if (Pet* pet = me->GetPet())
                    if (pet->IsAlive() && pet->GetCharmInfo() &&
                        (pet->GetVictim() || pet->GetCharmInfo()->GetCommandState() != COMMAND_FOLLOW))
                        pet->HandlePetCommand(COMMAND_FOLLOW, nullptr);

                if (action.holdMs && !me->HasUnitState(UNIT_STATE_ROOT))
                {
                    uint32 const now = WorldTimer::getMSTime();
                    // A new MovePoint every tick restarts the spline; only send it when the bot
                    // stopped or the previous hold ran out.
                    bool const onTheWay = me->IsMoving() && bot->Directives().IsMovementHeld(now);
                    if (!onTheWay)
                    {
                        RunTo(me, action.x, action.y, action.z);
                        bot->Directives().HoldMovement(now, action.holdMs);
                    }
                }
                // True even when rooted or standing at the point: the original rotation must not
                // run, it would pick the nearest attacker and hit it again.
                return true;
            }
            case BotActionType::UseItem:
                return action.itemId && bot->UseBagItem(action.itemId, pTarget ? pTarget : me);
            case BotActionType::UseObject:
            case BotActionType::Rest:
                break;      // handled above
            case BotActionType::PetAttack:
            case BotActionType::PetFollow:
            case BotActionType::PetStay:
            case BotActionType::PetAutocastOn:
            case BotActionType::PetAutocastOff:
            case BotActionType::PetCast:
                return ExecutePetAction(bot, action, pTarget);
        }

        return false;
    }

    bool Arbiter::ExecutePetAction(TeamBotAI* bot, BotAction const& action, Unit* pTarget)
    {
        Pet* pet = bot->me->GetPet();
        // A pet mind controlled by an enemy is not ours to command.
        if (!pet || !pet->IsAlive() || pet->IsCharmed() || !pet->GetCharmInfo())
            return false;
        CharmInfo* charmInfo = pet->GetCharmInfo();

        switch (action.type)
        {
            case BotActionType::PetAttack:
            {
                if (!pTarget || pet->GetVictim() == pTarget || !bot->IsValidHostileTarget(pTarget))
                    return false;
                // Same server path as the pet bar's Attack button (sets "commanded attack", so a
                // passive pet or one returning after Follow attacks too).
                pet->HandlePetCommand(COMMAND_ATTACK, pTarget);
                return pet->GetVictim() == pTarget;
            }
            case BotActionType::PetFollow:
            {
                // Same path as the Follow button (as in Retreat). Only re-sent when the pet attacks
                // or the rotation could send it in again: while it runs back after Follow,
                // PetAI::CanAttack refuses the rotation's AttackStart. Once it reached the bot the
                // flags are cleared and Follow is sent once more.
                // An idle pet already on Follow is not sent it again: each resend runs AttackStop
                // and InterruptNonMeleeSpells on it (cuts channels such as Consume Shadows).
                if (!pet->GetVictim() && charmInfo->HasCommandState(COMMAND_FOLLOW))
                    return true;
                if (pet->GetVictim() || !(charmInfo->IsReturning() && charmInfo->IsCommandFollow()))
                    pet->HandlePetCommand(COMMAND_FOLLOW, nullptr);
                return true;
            }
            case BotActionType::PetStay:
            {
                // Same path as the Stay button: stops and saves where it stands as its stay
                // position. Re-sent only when it is not standing at it: after a victim of its own
                // dies, PetAI::HandleReturnMovement walks it back to the older stay position.
                if (pet->GetVictim())
                    return false;
                if (charmInfo->HasCommandState(COMMAND_STAY) && charmInfo->IsAtStay())
                    return true;
                pet->HandlePetCommand(COMMAND_STAY, nullptr);
                return true;
            }
            case BotActionType::PetAutocastOn:
            case BotActionType::PetAutocastOff:
            {
                if (!action.spell || !pet->HasSpell(action.spell->Id) || !action.spell->IsAutocastable())
                    return false;
                // Same calls as the client's autocast toggle (WorldSession::HandlePetSpellAutocastOpcode).
                bool const on = action.type == BotActionType::PetAutocastOn;
                pet->ToggleAutocast(action.spell->Id, on);
                charmInfo->SetSpellAutocast(action.spell->Id, on);
                return true;
            }
            case BotActionType::PetCast:
            {
                SpellEntry const* spell = action.spell;
                if (!spell || !pet->HasSpell(spell->Id) || spell->IsPassiveSpell() || !pet->IsSpellReady(spell))
                    return false;
                Unit* target = pTarget ? pTarget : pet;
                // On an enemy: attack it first, as a player presses Attack before Charge or Cower
                // (Charge's MoveCharge runs over the chase and the pet fights on after it).
                if (target != pet && pet->GetVictim() != target)
                {
                    if (!bot->IsValidHostileTarget(target))
                        return false;
                    pet->HandlePetCommand(COMMAND_ATTACK, target);
                }
                // The pet bar's spell button (WorldSession::HandlePetCastSpellOpcode).
                Spell* cast = new Spell(pet, spell, false);
                SpellCastTargets targets;
                targets.setUnitTarget(target);
                cast->m_targets = std::move(targets);
                if (cast->CheckPetCast(nullptr) != SPELL_CAST_OK)
                {
                    cast->finish(false);
                    cast->Delete();
                    return false;
                }
                pet->SendPetAIReaction();
                cast->prepare();
                return true;
            }
            default:
                return false;
        }
    }

    bool Arbiter::ExecuteUseObject(TeamBotAI* bot, BotAction const& action)
    {
        Player* me = bot->me;
        if (action.target.IsEmpty() || !action.target.IsGameObject())
            return false;
        GameObject* go = me->GetMap()->GetGameObject(action.target);
        if (!go || !go->IsInWorld() || !go->isSpawned())
            return false;

        // In reach: same check and call as HandlePartyBotUseGObjectHelper (`.partybot usegobject`).
        // GameObject::Use runs the script hook (OnGameObjectUse) first, then the type handler.
        if (me->IsWithinDist(go, INTERACTION_DISTANCE))
        {
            if (me->IsNonMeleeSpellCasted(false, false, true))
                return false;   // let the cast finish; the next tick uses it
            go->Use(me);
            return true;
        }

        if (me->HasUnitState(UNIT_STATE_ROOT))
            return false;

        // Walk to a point USE_APPROACH_YARDS in front of the object (on the side the bot comes
        // from): the object's own position can be inside the wall it is mounted on.
        uint32 const now = WorldTimer::getMSTime();
        bool const onTheWay = me->IsMoving() && bot->Directives().IsMovementHeld(now);
        if (!onTheWay)
        {
            float const angle = go->GetAngle(me);
            float const x = go->GetPositionX() + USE_APPROACH_YARDS * std::cos(angle);
            float const y = go->GetPositionY() + USE_APPROACH_YARDS * std::sin(angle);
            float const z = go->GetPositionZ();
            RunTo(me, x, y, z);
        }
        // Keep the original follow / chase off while walking. Renewed every tick the module
        // proposes it, so it runs out about holdMs after the module stops.
        uint32 const holdMs = action.holdMs ? action.holdMs : MOVEMENT_HOLD_MS;
        bot->Directives().HoldMovement(now, holdMs);
        return true;
    }
}
