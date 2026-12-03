/*
 * Companions, travel: the player takes a flight path next to the party, and every party bot
 * there takes the same flight after him, paying its own fare (user 2026-12-03). No "shall we
 * wait?" (Departure asks for the hearthstone and teleports only) and no simulated journey
 * after him (Life/Errands/Travel): they land where he lands.
 *
 *  - Who: alive, out of combat, not told to wait, within FROM_YD of the node he took off from,
 *    once per take-off. His route is read as he takes off (PlayerTaxi::GetTaxiDestinations) and
 *    flown as it is, the nodes unchecked against the bot's own (he knows them; bots never
 *    learn flight paths).
 *  - Fare: what the route costs (no reputation discount: the take-off is not at the flight
 *    master's window, Player::ActivateTaxiPathTo without an npc). Short of it, it asks him for
 *    the rest (Requests intent Fare): "yes" takes the missing copper from his money and it
 *    flies; "no" or no answer: it waits at the node (Stay). He cannot cover it either (or he
 *    is no longer on its map): it says so and waits at once.
 *  - Boarding: BOARD_MIN_MS..BOARD_MAX_MS after him (a person clicking the map), walking to the
 *    node first when farther than BOARD_YD (ActivateTaxiPathTo refuses beyond ~31 yd). A fight
 *    holds the boarding until it is over; a stay order cancels it; a walk longer than
 *    WALK_GIVE_UP_MS or a refused take-off leaves the bot to follow as before (Travel).
 *  - In the air: nothing else of the bot runs (Update returns true) until it lands.
 *  - He lands early (Player::TaxiLandEarly: his flight now ends at the next flight point): it
 *    lands early too, once that point is its own next stop (it flies a little behind him and
 *    may still be on the hop before).
 *
 * Map thread of the bot (he took off on its map: his money is touched only while he is there).
 */

#ifndef MANGOS_COMPANIONS_TRAVEL_FLY_ALONG_H
#define MANGOS_COMPANIONS_TRAVEL_FLY_ALONG_H

#include "Common.h"
#include <string>
#include <vector>

class Player;

namespace Companions
{
namespace FlyAlong
{
    struct State
    {
        enum class Phase : uint8
        {
            None,
            Asking,     // short of the fare, the loan asked
            Boarding,   // walking to the node / waiting its moment
            Flying,
        };
        Phase phase = Phase::None;
        std::vector<uint32> route;  // his taxi nodes, the first the one he took off from
        uint32 requestId = 0;
        uint32 boardAtMs = 0;
        uint32 walkSinceMs = 0;     // 0: not walking to the node
        bool handled = false;       // this take-off of his is dealt with (cleared once he lands)
        uint32 leaderEnd = 0;       // the node his flight ends at, as last seen in the air
    };

    float constexpr FROM_YD = 60.0f;
    float constexpr BOARD_YD = 25.0f;
    uint32 constexpr BOARD_MIN_MS = 400;
    uint32 constexpr BOARD_MAX_MS = 1800;
    uint32 constexpr WALK_GIVE_UP_MS = 15 * IN_MILLISECONDS;

    // Every bot update with its leader in the world, out of combat or not. True: the bot is
    // taken (in the air, asking, boarding): nothing else of its life runs.
    // `staying`: it waits somewhere (it never flies along).
    bool Update(Player* me, Player* leader, State& state, bool staying, std::vector<std::string> const& tags);
}
}

#endif
