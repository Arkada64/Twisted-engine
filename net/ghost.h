// Another player's car on our PC. The car drives by itself with the owner's buttons and the game's physics; this pulls it toward
// where the owner says it is. Two ways, switched by Way:
//   Classic   as TMB Online does it (MATCH.md 4): drives half of a record's age ahead, pulls by a fixed amount, sets the heading at once
//   Smooth    drives the whole age ahead, along the curve he is in, and lets the difference to what we show melt away
// All in 1/60 s steps: call step() as often as the elapsed time needs,
// whatever the drawing does.
#pragma once

#include "wire.h"

namespace tw::net
{
    class Ghost
    {
    public:
        enum class Way { Classic, Smooth };
        explicit Ghost(Way way = Way::Smooth) : way_(way) {}
        // A record came in. `car`, `heading`: where our copy is. Afterwards the game sets heading() and speed() on it; when the
        // answer is true it also puts it at place() at once and clears its movement.
        bool record(const CarState &s, uint32_t now, Vec car, float heading);
        // One 1/60 s step, after the game moved the car by `moved` to `car`. The answer: where it goes (jumped(): at once,
        // with its movement cleared and set on the ground).
        Vec step(Vec car, Vec moved);
        float turnBy() const { return turnBy_; } // after step(): to add to the car's heading

        bool known() const { return known_; }
        bool jumped() const { return jumped_; }
        Vec place() const { return place_; }
        float heading() const { return heading_; }
        float speed() const { return speed_; }
        const CarState &last() const { return last_; }
        bool stale(uint32_t now) const { return known_ && static_cast<int32_t>(now - last_.time) > 3000; } // nothing for 3 s

    private:
        bool height(const CarState &s, Vec car);
        Way way_;
        Vec off_;                       // Smooth: what we show less where he is
        float offTurn_ = 0, turnBy_ = 0;
        CarState last_;
        Vec target_, place_;
        float heading_ = 0, speed_ = 0, before_ = 0;
        int high_ = 0, far_ = 0, stuck_ = 0;
        bool known_ = false, jumped_ = false;
    };
}
