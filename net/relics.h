// TMB Online's relics and the places where cars come back (reference/online/PICKUPS.md, RESPAWN.md). As with the pickups: the
// host decides, every PC keeps the same books and clocks, a new host goes on. What a relic does to a car is the game's work.
#pragma once
#include "wire.h"

#include <random>

namespace tw::net
{
    struct RelicRules
    {
        std::vector<Vec> spots;                      // the map's landing spots (100); none: a map without relics
        std::array<bool, kRelics> in{};              // which relics this match has
    };

    class Relics
    {
    public:
        // Gone 0: not in this match. Lying, Leaving can be taken, and so can one that still appears.
        enum State : uint8_t { Gone = 0, Appears = 1, Lying = 2, Leaving = 3, Vanishes = 4, Away = 5, Carried = 6, Flies = 7 };
        Relics(RelicRules rules, uint32_t seed);

        std::vector<Event> start(uint64_t now);      // the host, as with Pickups::start
        std::vector<Event> step(uint64_t now, bool host);
        // The host: `car` touches a relic. The answer goes to everybody when he got it (car == e.car), else only to him.
        Relic ask(uint8_t relic, int8_t car, uint64_t now);
        // The host: a car lets go of its relic, dies, or leaves. Nothing, if it has none.
        std::optional<Relic> drop(int8_t car, Vec from, uint64_t now);
        bool apply(const Relic &e, uint64_t now);    // from the host
        std::vector<Event> world() const;            // for somebody who joins

        // Our own car, on its PC: no new relic for 45 s after Relic Buster knocked one off.
        void struck(uint64_t now) { struck_ = now ? now : 1; }
        bool mayTake(int8_t car, uint64_t now) const { return of(car) < 0 && (!struck_ || now - struck_ > 45000); }

        State state(int relic) const { return known(relic) ? r_[relic].state : Gone; }
        int carrier(int relic) const { return known(relic) ? r_[relic].car : -1; }
        int spot(int relic) const { return known(relic) ? r_[relic].spot : -1; }
        int of(int8_t car) const;                    // the car's relic, -1: none
        float part(int relic, uint64_t now) const;   // how much of appearing, vanishing or flying is done: 0 to 1

    private:
        struct One { State state = Gone; int8_t car = -1; uint8_t spot = 0; uint64_t since = 0, lies = 0, away = 0; };
        static bool known(int relic) { return relic >= 0 && relic < kRelics; }
        bool taken(int spot, int but) const;
        int freeSpot(int but);
        int nearest(Vec from, int but) const;
        void enter(One &o, State s, uint64_t now);
        Relic tell(int relic) const { return {static_cast<uint8_t>(relic), r_[relic].car, r_[relic].spot, r_[relic].state}; }

        const RelicRules rules_;
        std::mt19937 random_;
        std::array<One, kRelics> r_{};
        uint64_t struck_ = 0;
    };

    // Where a car starts and comes back. A map has many road points and a short list of those where cars start (maps/<MAP>.json:
    // start_points and starts; on Prison without the boat's four).
    struct RoadPoint { Vec pos; std::vector<uint16_t> links; }; // links: other points in the same list
    class Starts
    {
    public:
        static constexpr uint64_t kWait = 8000;      // ms from death until the player's PC asks the host (RespawnAsk)
        static constexpr uint64_t kAgain = 10000;    // no answer for so long: ask again
        Starts(std::vector<RoadPoint> points, std::vector<uint16_t> starts, uint32_t seed);
        // The host: a random start no car is near, else a road point close by. `others`: where the cars in the match are.
        std::optional<Respawn> choose(int8_t car, const std::vector<Vec> &others);

    private:
        const std::vector<RoadPoint> points_;
        const std::vector<uint16_t> starts_;
        std::mt19937 random_;
        std::vector<int8_t> used_;                   // for each start: which car came back here last, -1: free
    };
}
