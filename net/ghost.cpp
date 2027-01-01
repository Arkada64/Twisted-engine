#include "ghost.h"

#include <algorithm>
#include <cmath>

namespace tw::net
{
    namespace // the original's numbers
    {
        constexpr float kAhead = 0.5f, kHigh = 70;            // half of a record's age is driven ahead
        constexpr int kMostSteps = 35, kHighRecords = 7;
        constexpr float kFar = 300, kPull = 0.62f, kPullLeast = 0.6f, kNear = 0.5f;
        constexpr int kFarSteps = 13;                         // 13 / 60 s
        constexpr float kTurn = 6.2831855f;

        // Smooth, tuned with tests/test_session.cpp.
        constexpr int kSmoothSteps = 12;                      // 0.2 s ahead at most: further is a guess
        constexpr float kStraighten = 0.97f;                  // nobody turns for ever: the curve opens by 3 % a step
        constexpr float kMelt = 0.88f;                        // of the difference stays after a step: half is gone after 90 ms
        constexpr float kSmoothFar = 120;                     // further off: put there at once, a slide would look worse
    }

    bool Ghost::record(const CarState &s, uint32_t now, Vec car, float heading)
    {
        if (known_ && static_cast<int32_t>(s.time - last_.time) < 0)
            return false; // an older one overtaken on the way
        const float age = static_cast<float>(std::clamp(static_cast<int32_t>(now - s.time), 0, 60000)) * 0.06f;
        const bool leap = s.moveX + s.moveY > 100; // he was put somewhere else
        target_ = s.pos;
        if (way_ == Way::Classic)
        {
            const int steps = std::clamp(static_cast<int>(age * kAhead), 0, kMostSteps);
            if (!leap)
                target_.x += s.moveX * static_cast<float>(steps), target_.y += s.moveY * static_cast<float>(steps);
            heading_ = s.heading + s.turn * static_cast<float>(steps);
        }
        else
        {
            heading_ = s.heading;
            float x = leap ? 0 : s.moveX, y = leap ? 0 : s.moveY, turn = s.turn;
            for (int steps = std::min(static_cast<int>(age + 0.5f), kSmoothSteps); steps > 0; --steps)
            {
                // The way he moves turns with him, also when he slides and looks elsewhere.
                const float c = std::cos(turn), d = std::sin(turn), nx = x * c - y * d;
                y = x * d + y * c, x = nx;
                target_.x += x, target_.y += y, heading_ += turn, turn *= kStraighten;
            }
        }
        if (heading_ > kTurn) heading_ -= kTurn;
        else if (heading_ < -kTurn) heading_ += kTurn;
        speed_ = s.speed;
        place_ = s.pos;
        last_ = s;
        turnBy_ = offTurn_ = 0;
        if (!known_ || !(s.flags & CarState::Running))
        {
            known_ = true, high_ = far_ = stuck_ = 0;
            target_ = s.pos, off_ = {};
            return true;
        }
        if (height(s, car)) { target_ = s.pos, off_ = {}; return true; }
        if (way_ == Way::Smooth)
        {
            off_ = {car.x - target_.x, car.y - target_.y, 0};
            if (leap || off_.x * off_.x + off_.y * off_.y > kSmoothFar * kSmoothFar)
            {
                off_ = {}, place_ = {target_.x, target_.y, s.pos.z};
                return true;
            }
            // Keep what we show; it turns to his heading in the next steps.
            offTurn_ = std::remainder(heading - heading_, kTurn);
            heading_ = heading;
        }
        return false;
    }

    // The height is not pulled: when it stays wrong, the car is put right.
    bool Ghost::height(const CarState &s, Vec car)
    {
        const float off = std::fabs(car.z - s.pos.z);
        const bool air = s.flags & CarState::Air;
        bool jump = false;
        if (std::fabs(s.speed) < 0.1f)
        {
            ++high_;
            jump = air ? off > kHigh : high_ >= kHighRecords && off > kHigh * 0.4f;
        }
        else if (off > kHigh || (!air && off > (std::fabs(s.speed * 1.5f) + 100) / 200 * kHigh))
            jump = ++high_ >= kHighRecords;
        else
            high_ = 0;
        if (jump)
            high_ = far_ = stuck_ = 0;
        return jump;
    }

    Vec Ghost::step(Vec car, Vec moved)
    {
        jumped_ = false;
        if (!known_)
            return car;
        target_.x += moved.x, target_.y += moved.y;
        if (way_ == Way::Smooth)
        {
            off_.x *= kMelt, off_.y *= kMelt;
            turnBy_ = offTurn_ * (kMelt - 1), offTurn_ *= kMelt;
            return {target_.x + off_.x, target_.y + off_.y, car.z};
        }
        const float dx = target_.x - car.x, dy = target_.y - car.y, d = std::sqrt(dx * dx + dy * dy);
        far_ = d > kFar ? far_ + 1 : 0;
        // Standing still, away from the place and not getting nearer: something holds it.
        stuck_ = std::fabs(speed_) < 0.25f && d > kPullLeast && before_ < d + kPullLeast / 3 ? stuck_ + 1 : 0;
        before_ = d;
        if (d <= kNear)
            return car;
        if (far_ >= kFarSteps || stuck_ >= kFarSteps)
        {
            far_ = stuck_ = 0, jumped_ = true;
            return {target_.x, target_.y, last_.pos.z};
        }
        const float pull = std::min(d, std::fabs(speed_ * kPull) + kPullLeast);
        return {car.x + dx / d * pull, car.y + dy / d * pull, car.z};
    }
}
