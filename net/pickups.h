// The pickups of a match as TMB Online runs them (reference/online/PICKUPS.md): the host decides who gets one and when one comes
// back; every PC keeps the same books and the same clocks, so that a new host simply goes on. Times are real time, never frames.
// Says what is where; showing it and giving its contents is the game's work.
#pragma once
#include "wire.h"

#include <random>

namespace tw::net
{
    constexpr uint8_t kFullHealth = 17;

    struct PickupRules
    {
        std::vector<uint8_t> kinds;                  // of every pickup on the map, in the map file's order
        std::array<float, 18> min{}, max{};          // seconds until one of a kind comes back
        int fullHealth = 1;                          // how many wander about: 1, or 2 on the big maps
    };

    class Pickups
    {
    public:
        Pickups(PickupRules rules, uint32_t seed);

        // The host at the start of a match: places the full healths. Everything returned here is done already on this PC and
        // has to be told to all the others.
        std::vector<Event> start();
        // Every PC, as often as it likes. `now`: any clock in ms that does not jump. `players`: who is in, watchers and bots not
        // counted. Returns something on the host only.
        std::vector<Event> step(uint64_t now, bool host, int players);
        // The host: `car` touches a pickup. PickupTaken goes to everybody, PickupNo to the one who asked.
        Event ask(uint8_t pickup, int8_t car);
        // From the host. False: it does not fit this map, nothing is done.
        bool apply(const Event &e);
        // For somebody who joins, and after a change of host.
        std::vector<Event> world() const;

        int size() const { return static_cast<int>(there_.size()); }
        bool there(int pickup) const { return pickup >= 0 && pickup < size() && there_[pickup]; }
        int kind(int pickup) const;                  // now: 17 where a full health stands in, -1: no such pickup
        float leaving(int pickup) const;             // a full health in its last 8 s: 1 down to 0; otherwise 1

    private:
        struct Wander { int at = -1; uint64_t stood = 0; };
        int wander(int pickup) const;
        int elsewhere(int from);
        uint64_t stay(int place) const { return place ? 80000 : 70000; }
        Event move(int place);

        const PickupRules rules_;
        std::mt19937 random_;
        std::vector<char> there_;
        std::array<Wander, 2> full_{};
        std::array<uint64_t, 18> waited_{}, wait_{};
        uint64_t last_ = 0;
        bool running_ = false;
    };
}
