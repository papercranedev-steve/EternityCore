#include "Commander/Behaviors/Movement/HumanFollow.h"
#include "Commander/CommanderMgr.h"
#include "Commander/PartyCommander.h"
#include "Commander/Perception/Profiles/PlayerActivity.h"
#include "Commander/Perception/Spatial/PlayerView.h"
#include "Commander/Perception/Tanks.h"
#include "Commander/Team.h"
#include "MotionMaster.h"
#include "Player.h"
#include "TargetedMovementGenerator.h"
#include "MoveSpline.h"
#include "Timer.h"
#include "Utilities/Random.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace Commander
{
namespace HumanFollow
{
    namespace
    {
        // Deterministic 0..1 values from the character guid (splitmix64 steps).
        class Dice
        {
        public:
            explicit Dice(uint64 seed) : m_state(seed) {}

            float Next()
            {
                uint64 z = (m_state += 0x9E3779B97F4A7C15ULL);
                z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
                z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
                z ^= z >> 31;
                return float(z >> 40) / float(1ULL << 24);
            }

            float Range(float lo, float hi) { return lo + (hi - lo) * Next(); }

        private:
            uint64 m_state;
        };
    }

    Personality Of(Player const* bot)
    {
        Dice dice(bot->GetObjectGuid().GetRawValue());
        Personality p;
        float const side = dice.Range(SIDE_MIN, SIDE_MAX) * (dice.Next() < 0.5f ? -1.0f : 1.0f);
        p.offset.dist = dice.Range(DIST_MIN, DIST_MAX);
        p.offset.angle = float(M_PI) + side;
        p.reactionMs = uint32(dice.Range(float(REACTION_MIN_MS), float(REACTION_MAX_MS)));
        p.startSlack = dice.Range(START_SLACK_MIN, START_SLACK_MAX);
        // Fix: the stop band inside the start band. A bot with stopSlack above its startSlack
        // stopped early where it already counted as left behind and started again: stop, step,
        // stop.
        p.stopSlack = std::min(dice.Range(STOP_SLACK_MIN, STOP_SLACK_MAX), p.startSlack - BAND_GAP);
        p.faceArc = dice.Next() < ATTENTIVE_SHARE ? ATTENTIVE_ARC : LAZY_ARC;
        p.turnDelayMs = uint32(dice.Range(float(TURN_DELAY_MIN_MS), float(TURN_DELAY_MAX_MS)));
        p.idleAfterMs = uint32(dice.Range(float(IDLE_AFTER_MIN_MS), float(IDLE_AFTER_MAX_MS)));
        return p;
    }

    namespace
    {
        // `who` follows `leader` (any follow, styled or not).
        FollowMovementGenerator<Player> const* FollowOf(Player const* who, Unit const* leader)
        {
            MotionMaster const* mm = who->GetMotionMaster();
            if (mm->empty() || mm->GetCurrentMovementGeneratorType() != FOLLOW_MOTION_TYPE)
                return nullptr;
            auto const* follow = dynamic_cast<FollowMovementGenerator<Player> const*>(mm->GetCurrent());
            return follow && follow->GetTarget() == leader ? follow : nullptr;
        }

        // A point in the leader's frame: x along `heading`.
        struct Spot
        {
            float x = 0.0f;
            float y = 0.0f;
        };

        Spot SpotOf(FollowSpot::Offset const& o)
        {
            return { o.dist * std::cos(o.angle), o.dist * std::sin(o.angle) };
        }

        float Clamp01(float v)
        {
            return std::max(0.0f, std::min(1.0f, v));
        }

        // The zone behind the leader for this bot: where the team's other members are going to
        // stand (the follow point of those that follow `leader`, else where they stand) and how
        // deep it is for the number following.
        struct Zone
        {
            std::vector<Spot> taken;
            float inner = DIST_MIN;
            float depth = DIST_MAX;
            float arc = ZONE_ARC;           // radians, total width (LOOSE_ARC spread out)

            // Distance <-> share 0..1 of the zone's area (area-uniform: as many places near the
            // inner edge as at the outer one).
            float DistOf(float share) const
            {
                return std::sqrt(inner * inner + Clamp01(share) * (depth * depth - inner * inner));
            }
            float ShareOf(float dist) const
            {
                return Clamp01((dist * dist - inner * inner) / (depth * depth - inner * inner));
            }
        };

        // `loose`: spread out while he stands (LOOSE_*); `leads`: the lead's zone ahead (LEAD_*,
        // not when spread out).
        Zone ZoneOf(Player const* bot, Unit const* leader, float heading, bool loose, bool leads)
        {
            Zone z;
            z.arc = loose ? LOOSE_ARC : ZONE_ARC;
            uint32 followers = 1;
            float const c = std::cos(-heading);
            float const s = std::sin(-heading);
            for (Player const* m : Team::Members(bot))
            {
                // (other maps belong to other threads)
                if (m == bot || m == leader || !m->IsInWorld() || m->GetMap() != bot->GetMap() || !m->IsAlive())
                    continue;
                if (FollowMovementGenerator<Player> const* f = FollowOf(m, leader))
                {
                    ++followers;
                    FollowSpot::Offset o;
                    o.dist = f->GetOffset();
                    o.angle = f->GetAngle();
                    z.taken.push_back(SpotOf(o));
                    continue;
                }
                float const dx = m->GetPositionX() - leader->GetPositionX();
                float const dy = m->GetPositionY() - leader->GetPositionY();
                z.taken.push_back({ dx * c - dy * s, dx * s + dy * c });
            }
            float const minDepth = loose ? LOOSE_DIST_MAX : DIST_MAX;
            float const area = loose ? LOOSE_AREA_PER_FOLLOWER : AREA_PER_FOLLOWER;
            z.depth = std::max(minDepth, std::sqrt(DIST_MIN * DIST_MIN + 2.0f * followers * area / z.arc));
            if (leads && !loose)
            {
                // (one lead: the zone does not grow with the followers behind)
                z.arc = LEAD_ARC;
                z.inner = LEAD_DIST_MIN;
                z.depth = LEAD_DIST_MAX;
            }
            return z;
        }

        // The middle of the bot's zone, as an offset angle: straight behind, ahead for the lead.
        float CenterOf(bool leads)
        {
            return leads ? 0.0f : float(M_PI);
        }

        // Dart throwing around (`share`, `angle`) in the zone around `center`: the first
        // candidate MIN_GAP from every taken spot, else the one farthest from them.
        FollowSpot::Offset Place(Zone const& z, float center, float share, float angle, float shareSpread, float angleSpread)
        {
            float const lo = center - z.arc / 2.0f;
            float const hi = center + z.arc / 2.0f;
            // (within pi of the centre first: FollowSpot's candidates may come as -pi..pi)
            angle = center + std::remainder(angle - center, 2.0f * float(M_PI));

            FollowSpot::Offset best;
            float bestGap2 = -1.0f;
            for (uint32 i = 0; i < PLACE_TRIES; ++i)
            {
                FollowSpot::Offset o;
                o.dist = z.DistOf(share + frand(-shareSpread, shareSpread));
                o.angle = std::max(lo, std::min(hi, angle + frand(-angleSpread, angleSpread)));
                Spot const p = SpotOf(o);
                float gap2 = std::numeric_limits<float>::max();
                for (Spot const& t : z.taken)
                    gap2 = std::min(gap2, (p.x - t.x) * (p.x - t.x) + (p.y - t.y) * (p.y - t.y));
                if (gap2 >= MIN_GAP * MIN_GAP)
                    return o;
                if (gap2 > bestGap2)
                {
                    best = o;
                    bestGap2 = gap2;
                }
            }
            return best;
        }

        // Around the current place (a drift, a step). False: the place is outside the bot's
        // zone (FollowSpot moved it for safety, the tank behind the leader near a pack): it
        // stays there, a drift would clamp it back to where it was not safe; the next stop
        // rerolls.
        // Spread out (IdleState::spread): in the loose zone around its centre.
        bool Drifted(Player const* bot, Unit const* leader, FollowSpot::Offset const& current, FollowSpot::Offset& next,
                     IdleState const& s)
        {
            bool const leads = Leads(bot, leader);
            float const center = s.spread ? s.spreadCenter : CenterOf(leads);
            Zone const z = ZoneOf(bot, leader, Heading(bot, leader), s.spread, leads);
            if (FollowSpot::AngleGap(current.angle, center) > z.arc / 2.0f + 0.01f)
                return false;
            next = Place(z, center, z.ShareOf(current.dist), current.angle, DRIFT_SPREAD, DRIFT_ANGLE);
            return true;
        }

        // A place in the loose zone (IdleState::spread), the personality's part of it; the lead
        // behind him while he deals with an NPC.
        FollowSpot::Offset Spread(Player const* bot, Unit const* leader, PlayerActivity const& act, IdleState& s)
        {
            Personality const p = Of(bot);
            s.spread = true;
            s.spreadCenter = CenterOf(Leads(bot, leader) && act.atNpc.IsEmpty());
            Zone const z = ZoneOf(bot, leader, Heading(bot, leader), true, false);
            float const share = (p.offset.dist - DIST_MIN) / (DIST_MAX - DIST_MIN);
            float const side = p.offset.angle - float(M_PI);
            return Place(z, s.spreadCenter, share, s.spreadCenter + side * (LOOSE_ARC / ZONE_ARC), PLACE_SPREAD, PLACE_ANGLE);
        }

        bool IsStill(Unit const* u)
        {
            return !u->IsMoving() && u->movespline->Finalized();
        }

        Position3 PosOf(Unit const* u)
        {
            Position3 p;
            p.x = u->GetPositionX();
            p.y = u->GetPositionY();
            p.z = u->GetPositionZ();
            return p;
        }

        bool GoesIn(SealedRoom const& seal, Position3 const& leader)
        {
            return seal.Inside(leader) || seal.InReach(leader);
        }

        // The close place at a sealed room's door (CLOSE_*), as an offset in the leader's frame:
        // beside him as deep as he is while he is outside and out of reach, ENTER_YD inside
        // once he goes in; the personality's side and distance.
        FollowSpot::Offset ClosePlace(Player const* bot, Unit const* leader, float heading, SealedRoom const& seal)
        {
            Personality const p = Of(bot);
            float const share = Clamp01((p.offset.dist - DIST_MIN) / (DIST_MAX - DIST_MIN));
            float const sign = std::remainder(p.offset.angle - float(M_PI), 2.0f * float(M_PI)) >= 0.0f ? 1.0f : -1.0f;
            Position3 const at = PosOf(leader);

            Position3 want;
            if (GoesIn(seal, at))
                want = seal.PointAt(SealedRoom::ENTER_YD, sign * share * SealedRoom::HALF_WIDTH_YD);
            else
            {
                float const gap = CLOSE_DIST_MIN + share * (CLOSE_DIST_MAX - CLOSE_DIST_MIN);
                float const across = seal.Across(at);
                float side = across + sign * gap;
                // (the other side when its own would leave the doorway and the other is nearer its middle)
                if (std::fabs(side) > SealedRoom::HALF_WIDTH_YD && std::fabs(across - sign * gap) < std::fabs(side))
                    side = across - sign * gap;
                // As deep as he is, but out of reach (off the line it is nearer the boss than he is).
                float const toBoss = seal.PastDoor(seal.boss);
                float const safe = seal.pullYd + SealedRoom::SAFE_MARGIN_YD;
                float past = seal.PastDoor(at);
                if (std::fabs(side) < safe)
                    past = std::min(past, toBoss - std::sqrt(safe * safe - side * side));
                want = seal.PointAt(past, side);
            }

            float const dx = want.x - at.x;
            float const dy = want.y - at.y;
            FollowSpot::Offset o;
            o.dist = std::max(CLOSE_MIN_OFFSET, std::sqrt(dx * dx + dy * dy));
            o.angle = std::remainder(std::atan2(dy, dx) - heading, 2.0f * float(M_PI));
            return o;
        }

        float SpotGap(FollowSpot::Offset const& a, FollowSpot::Offset const& b)
        {
            Spot const pa = SpotOf(a);
            Spot const pb = SpotOf(b);
            return std::sqrt((pa.x - pb.x) * (pa.x - pb.x) + (pa.y - pb.y) * (pa.y - pb.y));
        }

        bool Due(uint32 now, uint32 at)
        {
            return int32(now - at) >= 0;
        }
    }

    bool NearSealedRoom(Player const* bot, Unit const* leader, SealedRoom& out)
    {
        if (bot == leader)
            return false;
        std::shared_ptr<PartyCommander> const commander = sCommanderMgr.FindCommander(bot);
        if (!commander)
            return false;
        Position3 const at = PosOf(leader);
        for (BossPrep const& prep : commander->GetPlan().bossPreps)
        {
            if (prep.seal.active && prep.seal.DoorDistance(at) <= SealedRoom::CLOSE_FOLLOW_YD)
            {
                out = prep.seal;
                return true;
            }
        }
        return false;
    }

    bool GoesInSealedRoom(Player const* bot, Unit const* leader)
    {
        SealedRoom seal;
        return NearSealedRoom(bot, leader, seal) && GoesIn(seal, PosOf(leader));
    }

    bool Leads(Player const* bot, Unit const* leader)
    {
        if (bot == leader)
            return false;
        SealedRoom seal;
        if (NearSealedRoom(bot, leader, seal))
            return false;
        // (the commander of the bot's own map: this map thread)
        std::shared_ptr<PartyCommander> const commander = sCommanderMgr.FindCommander(bot);
        if (!commander)
            return false;
        PartyMemberFacts const* tank = Tanks::Main(commander->GetWorld());
        return tank && tank->guid == bot->GetObjectGuid() && tank->guid != leader->GetObjectGuid();
    }

    FollowSpot::Offset Reroll(Player const* bot, Unit const* leader, float heading)
    {
        SealedRoom seal;
        if (NearSealedRoom(bot, leader, seal))
            return ClosePlace(bot, leader, heading, seal);
        Personality const p = Of(bot);
        bool const leads = Leads(bot, leader);
        Zone const z = ZoneOf(bot, leader, heading, false, leads);
        // (the personality's distance as a share of the 1-follower zone: the same part of a
        // deeper zone with more followers; its side the same off the middle of either zone,
        // scaled to the narrower lead zone)
        float const share = (p.offset.dist - DIST_MIN) / (DIST_MAX - DIST_MIN);
        float const center = CenterOf(leads);
        float const side = (p.offset.angle - float(M_PI)) * (z.arc / ZONE_ARC);
        return Place(z, center, share, center + side, PLACE_SPREAD, PLACE_ANGLE);
    }

    float CenterAngle(Player const* bot, Unit const* leader)
    {
        return CenterOf(Leads(bot, leader));
    }

    float CatchUpRate(Player const* bot, Unit const* leader, Player const* viewer,
                      FollowSpot::Offset const& current, float heading)
    {
        if (bot->IsInCombat() || leader->IsInCombat())
            return 1.0f;
        Position3 const p = FollowSpot::PointOf(bot, leader, current, heading);
        float const behind = bot->GetDistance2d(p.x, p.y) - CATCH_UP_FROM_YD;
        if (behind <= 0.0f)
            return 1.0f;
        bool const seen = viewer && viewer->IsInWorld() && viewer->GetMap() == bot->GetMap() &&
            PlayerView::Inside(viewer, bot->GetPositionX(), bot->GetPositionY()) > 0.0f;
        return seen ? std::min(SEEN_MAX_RATE, 1.0f + SEEN_RATE_PER_YD * behind)
                    : std::min(UNSEEN_MAX_RATE, 1.0f + UNSEEN_RATE_PER_YD * behind);
    }

    bool Tick(Player* bot, Unit const* leader, IdleState& s, bool following, bool catchingUp,
              FollowSpot::Offset const& current, FollowSpot::Offset& next)
    {
        uint32 const now = WorldTimer::getMSTime();
        if (!following || bot->IsInCombat() || leader->IsInCombat())
        {
            if (s.sat && bot->IsSittingDown())
                bot->SetStandState(UNIT_STAND_STATE_STAND);
            s = IdleState();
            return false;
        }

        // At a sealed room's door: close behind him, nothing else (CLOSE_*).
        {
            SealedRoom seal;
            if (NearSealedRoom(bot, leader, seal))
            {
                if (s.sat && bot->IsSittingDown())
                    bot->SetStandState(UNIT_STAND_STATE_STAND);
                bool const wasClose = s.close;
                FollowSpot::Offset const lastWant = s.closeWant;
                FollowSpot::Offset const want = ClosePlace(bot, leader, Heading(bot, leader), seal);
                s = IdleState();
                s.close = true;
                s.closeWant = want;
                if (wasClose && SpotGap(lastWant, want) < CLOSE_REISSUE_YD)
                    return false;
                next = want;
                return true;
            }
            if (s.close)
            {
                // Away from the door again: a place in the usual zone.
                s = IdleState();
                next = Reroll(bot, leader, Heading(bot, leader));
                return true;
            }
        }

        // What he is doing (a bot guide: nothing of the sort).
        PlayerActivity const act = leader->IsPlayer() ? PlayerActivities::Read(leader->ToPlayer()) : PlayerActivity();

        // Where the leader stands, and since when.
        bool const still = IsStill(leader) &&
            (!s.leaderStill || leader->GetDistance2d(s.stillX, s.stillY) <= STILL_YD);
        if (!still)
        {
            s.leaderStill = false;
            s.spread = false;
        }
        else if (!s.leaderStill)
        {
            s.leaderStill = true;
            s.stillSinceMs = now;
            s.stillX = leader->GetPositionX();
            s.stillY = leader->GetPositionY();
            s.nextActMs = 0;

            // A new place at each stop after a walk (not after a step on the spot; the first
            // stop of a follow only marks the spot: StartFollowing rerolled already).
            bool const walked = s.stopKnown &&
                leader->GetDistance2d(s.stopX, s.stopY) >= REROLL_MOVE_YD;
            bool const firstStop = !s.stopKnown;
            if (walked || firstStop)
            {
                s.stopKnown = true;
                s.stopX = s.stillX;
                s.stopY = s.stillY;
            }
            if (walked)
            {
                next = Reroll(bot, leader, Heading(bot, leader));
                return true;
            }
        }
        if (!bot->IsSittingDown())
        {
            s.sat = false;
            s.satWithLeader = false;
            s.standWithAtMs = 0;
        }

        // He sits: some sit with him, a moment later; nothing else meanwhile. He is away: most
        // sit, later; the others go on with their idle acts.
        bool const sits = leader->IsSittingDown();
        if (s.leaderStill && (sits || act.afk))
        {
            s.standWithAtMs = 0;
            if (!s.sitRolled)
            {
                s.sitRolled = true;
                s.sitsWith = urand(0, 99) < (sits ? SIT_WITH_PCT : AFK_SIT_PCT);
                s.sitWithAtMs = now + (sits ? urand(SIT_WITH_MIN_MS, SIT_WITH_MAX_MS) : urand(AFK_SIT_MIN_MS, AFK_SIT_MAX_MS));
            }
            if (s.sitsWith && !bot->IsSittingDown() && Due(now, s.sitWithAtMs) && IsStill(bot) &&
                !bot->IsNonMeleeSpellCasted(false))
            {
                bot->SetStandState(UNIT_STAND_STATE_SIT);
                s.sat = true;
                s.satWithLeader = true;
            }
            if (sits || s.sitsWith)
                return false;
        }
        else
            s.sitRolled = false;
        // He got up and stays: up after him.
        if (s.satWithLeader && bot->IsSittingDown())
        {
            if (!s.standWithAtMs)
                s.standWithAtMs = now + urand(STAND_WITH_MIN_MS, STAND_WITH_MAX_MS);
            if (Due(now, s.standWithAtMs))
            {
                bot->SetStandState(UNIT_STAND_STATE_STAND);
                s.sat = false;
                s.satWithLeader = false;
                s.standWithAtMs = 0;
            }
            return false;
        }

        // The lead moved behind him for safety: in front again once it is safe (FollowSpot
        // decides), a try every LEAD_RETRY_MS. (not spread out: the loose zone is its own)
        if (!s.spread && Leads(bot, leader) &&
            FollowSpot::AngleGap(current.angle, CenterOf(true)) > LEAD_ARC / 2.0f + 0.01f)
        {
            if (!s.leadRetryMs)
                s.leadRetryMs = now + LEAD_RETRY_MS;
            else if (Due(now, s.leadRetryMs))
            {
                s.leadRetryMs = 0;
                next = Reroll(bot, leader, Heading(bot, leader));
                return true;
            }
        }
        else
            s.leadRetryMs = 0;

        Personality const p = Of(bot);
        if (!s.leaderStill)
        {
            // (catching up: no wandering off its point meanwhile)
            if (catchingUp)
                return false;
            if (!s.nextActMs)
                s.nextActMs = now + urand(DRIFT_EVERY_MIN_MS, DRIFT_EVERY_MAX_MS);
            if (!Due(now, s.nextActMs))
                return false;
            s.nextActMs = 0;
            return Drifted(bot, leader, current, next, s);
        }

        uint32 const stood = WorldTimer::getMSTimeDiff(s.stillSinceMs, now);
        bool const waits = act.Waits();
        if (stood < (waits ? std::min(p.idleAfterMs, BUSY_IDLE_AFTER_MS) : p.idleAfterMs))
            return false;
        if (!s.nextActMs)
        {
            s.nextActMs = now + urand(IDLE_EVERY_MIN_MS, IDLE_EVERY_MAX_MS);
            return false;
        }
        if (!Due(now, s.nextActMs))
            return false;
        s.nextActMs = now + urand(IDLE_EVERY_MIN_MS, IDLE_EVERY_MAX_MS);

        // Only a bot standing on its own: not walking, casting or already sitting (eating).
        if (!IsStill(bot) || bot->IsNonMeleeSpellCasted(false) || bot->IsSittingDown())
            return false;

        // He stays: the first act spreads out.
        if (!s.spread && stood >= (waits ? BUSY_SPREAD_AFTER_MS : SPREAD_AFTER_MS))
        {
            next = Spread(bot, leader, act, s);
            return true;
        }

        uint32 const roll = urand(0, 99);
        if (roll < LOOK_CHANCE)
        {
            bot->SetFacingTo(bot->GetAngle(leader) + frand(-LOOK_TURN, LOOK_TURN));
            return false;
        }
        if (roll < LOOK_CHANCE + STEP_CHANCE || stood < SIT_AFTER_MS)
            return Drifted(bot, leader, current, next, s);
        bot->SetStandState(UNIT_STAND_STATE_SIT);
        s.sat = true;
        return false;
    }

    float Heading(Player const* bot, Unit const* leader)
    {
        if (FollowMovementGenerator<Player> const* follow = FollowOf(bot, leader))
            if (follow->HasStyle())
                return follow->GetHeading();
        return leader->GetOrientation();
    }

    FollowStyle StyleOf(Player const* bot, Unit const* leader, float heading)
    {
        Personality const p = Of(bot);
        FollowStyle s;
        s.heading = heading;
        s.reactionMs = p.reactionMs;
        s.startSlack = p.startSlack;
        s.stopSlack = p.stopSlack;
        if (Leads(bot, leader))
        {
            s.reactionMs = std::min(s.reactionMs, LEAD_REACTION_MS);
            s.startSlack = std::min(s.startSlack, LEAD_START_SLACK);
            s.stopSlack = std::min(s.stopSlack, s.startSlack - BAND_GAP);
        }
        SealedRoom seal;
        if (NearSealedRoom(bot, leader, seal))
        {
            s.reactionMs = std::min(s.reactionMs, CLOSE_REACTION_MS);
            s.startSlack = std::min(s.startSlack, CLOSE_START_SLACK);
            s.stopSlack = std::min(s.stopSlack, CLOSE_STOP_SLACK);
            s.startOnPoint = true;
        }
        s.faceArc = p.faceArc;
        s.turnDelayMs = p.turnDelayMs;
        return s;
    }
}
}
