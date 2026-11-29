/*
 * PartyBot Commander layer 1 (eyes): a boss room whose door shuts the moment the boss starts
 * its fight and stays shut until he is dead or the party wiped (the instance script; Baron
 * Rivendare's gate in Stratholme). Whoever is outside then cannot come in: closed doors block
 * movement, spells and, since 2026-11-28, swings (Unit::CanAutoAttackTarget).
 *
 * The door and where the fight starts come from the boss module (BossPrep::seal): a door shut by
 * a script is not in the map data, and the pull distance may be the boss's aura, not his aggro
 * range (Rivendare's Unholy Aura hits everyone within 30 yd every 2 s; the door is 28 yd from
 * him; a pulse on someone in reach usually starts him, rivendare-20261129-190529, though
 * -164407 had two bots 22 yd from him for 5 s without it).
 *
 * Geometry only: the room is the boss's side of a line through the door, square to the wall's
 * normal (`inX`, `inY`, given by the module) or else to the way from the door to the boss.
 * The doorway is `depthYd` deep on each side of that line: inside it nobody can tell (the room
 * may reach past the line beside the door), so there are sure answers (SurelyInside,
 * SurelyOutside) next to the plain one.
 */

#ifndef MANGOS_COMMANDER_SEALED_ROOM_H
#define MANGOS_COMMANDER_SEALED_ROOM_H

#include "Common.h"
#include "Commander/Perception/WorldModel.h"
#include <cmath>

namespace Commander
{
    struct SealedRoom
    {
        bool active = false;
        Position3 door;         // middle of the doorway
        Position3 boss;         // where the boss stands
        float pullYd = 0.0f;    // within this of the boss the fight starts
        // Into the room, square to the wall (2D, unit length); 0, 0 = the door-to-boss way.
        float inX = 0.0f;
        float inY = 0.0f;
        // Half the doorway's depth: within this of the door line a point may be on either side.
        float depthYd = 0.0f;
        // The room reaches past the door line beside the door (its corners): outside is only the
        // way out, within this of the door's line across; 0 = everything before the line.
        float outsideHalfWidthYd = 0.0f;

        // Everyone stands within this of the door, outside and out of pullYd, before the boss
        // is asked about and pulled: from there all cross within the first 2 s.
        static constexpr float GATHER_YD = 10.0f;
        // Out of pullYd by this much at least to count as safely outside.
        static constexpr float SAFE_MARGIN_YD = 1.0f;
        // The leader within this of the door, the boss not started: the bots follow close
        // beside him (HumanFollow CLOSE_*), so they come through with him if he goes in.
        static constexpr float CLOSE_FOLLOW_YD = 30.0f;
        // Where the others walk to behind the tank: this far past the door.
        static constexpr float ENTER_YD = 6.0f;
        // Close followers stay within this of the doorway's middle, across it (a guess on the
        // safe side, not the door's measured width: a place by the wall would walk round it).
        static constexpr float HALF_WIDTH_YD = 3.0f;
        // The leader this far past the doorway (depthYd) went in: he wants the boss
        // (SealedPull.h), and the gate shutting then leaves him inside.
        static constexpr float ENTERED_YD = 2.0f;

        // How far `p` is past the door towards the boss; > 0 inside the room.
        float PastDoor(Position3 const& p) const
        {
            float ax = 0.0f, ay = 0.0f;
            if (!Axis(ax, ay))
                return 0.0f;
            return (p.x - door.x) * ax + (p.y - door.y) * ay;
        }
        bool Inside(Position3 const& p) const { return PastDoor(p) > 0.0f; }
        // Past the doorway: inside whatever the room's shape beside the door.
        bool SurelyInside(Position3 const& p) const { return PastDoor(p) > depthYd; }
        // Before the doorway, and in the way out when the room is wider than it (outsideHalfWidthYd):
        // outside whatever the room's shape beside the door.
        bool SurelyOutside(Position3 const& p) const
        {
            return PastDoor(p) < -depthYd && (outsideHalfWidthYd <= 0.0f || std::fabs(Across(p)) <= outsideHalfWidthYd);
        }
        // The leader went in (ENTERED_YD past the doorway).
        bool Entered(Position3 const& p) const { return PastDoor(p) > depthYd + ENTERED_YD; }

        // How far `p` is off the line from the door to the boss, sideways (signed: left > 0).
        float Across(Position3 const& p) const
        {
            float ax = 0.0f, ay = 0.0f;
            if (!Axis(ax, ay))
                return 0.0f;
            return -(p.x - door.x) * ay + (p.y - door.y) * ax;
        }

        // Within pullYd of the boss: standing there starts him (his first pulse within 2 s).
        bool InReach(Position3 const& p) const
        {
            float const dx = p.x - boss.x;
            float const dy = p.y - boss.y;
            return dx * dx + dy * dy <= pullYd * pullYd;
        }

        // Outside the room and out of pullYd of the boss (+ SAFE_MARGIN_YD): standing there starts nothing.
        bool SafeOutside(Position3 const& p) const
        {
            float const dx = p.x - boss.x;
            float const dy = p.y - boss.y;
            float const safe = pullYd + SAFE_MARGIN_YD;
            return !Inside(p) && dx * dx + dy * dy > safe * safe;
        }

        float DoorDistance(Position3 const& p) const
        {
            float const dx = p.x - door.x;
            float const dy = p.y - door.y;
            return std::sqrt(dx * dx + dy * dy);
        }

        // The point `yd` past the door on the way to the boss (the door's height).
        Position3 PointPast(float yd) const
        {
            return PointAt(yd, 0.0f);
        }

        // The point `past` yd past the door and `across` yd off its line (PastDoor, Across).
        Position3 PointAt(float past, float across) const
        {
            Position3 out = door;
            float ax = 0.0f, ay = 0.0f;
            if (Axis(ax, ay))
            {
                out.x += ax * past - ay * across;
                out.y += ay * past + ax * across;
            }
            return out;
        }

        // Direction from the door to the boss, as an angle (atan2).
        float Bearing() const
        {
            return std::atan2(boss.y - door.y, boss.x - door.x);
        }

    private:
        bool Axis(float& ax, float& ay) const
        {
            float const in = std::sqrt(inX * inX + inY * inY);
            if (in > 0.1f)
            {
                ax = inX / in;
                ay = inY / in;
                return true;
            }
            float const dx = boss.x - door.x;
            float const dy = boss.y - door.y;
            float const len = std::sqrt(dx * dx + dy * dy);
            if (len < 0.1f)
                return false;
            ax = dx / len;
            ay = dy / len;
            return true;
        }
    };
}

#endif
