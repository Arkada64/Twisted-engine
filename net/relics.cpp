#include "relics.h"

#include <algorithm>
#include <cmath>

namespace tw::net
{
    namespace
    {
        constexpr uint64_t kAppears = 2000, kLeaving = 10000, kVanishes = 2000, kFlies = 3000;
        float apart(Vec a, Vec b) { return std::fabs(a.x - b.x) + std::fabs(a.y - b.y) + std::fabs(a.z - b.z); } // as the game measures it
        RelicRules fit(RelicRules r)
        {
            if (r.spots.size() > 100) r.spots.resize(100);
            if (r.spots.size() < static_cast<size_t>(kRelics)) r.in.fill(false); // there must be a free spot for each
            return r;
        }
        std::vector<RoadPoint> fit(std::vector<RoadPoint> p)
        {
            for (RoadPoint &s : p) std::erase_if(s.links, [&](uint16_t l) { return l >= p.size() || &p[l] == &s; });
            return p;
        }
        std::vector<uint16_t> fit(std::vector<uint16_t> s, size_t points) { std::erase_if(s, [&](uint16_t i) { return i >= points; }); return s; }
    }

    Relics::Relics(RelicRules rules, uint32_t seed) : rules_(fit(std::move(rules))), random_(seed) {}

    int Relics::of(int8_t car) const
    {
        if (car >= 0) for (int i = 0; i < kRelics; ++i) if (r_[i].state == Carried && r_[i].car == car) return i;
        return -1;
    }
    // A carried relic, and one that is away, needs no spot.
    bool Relics::taken(int spot, int but) const
    {
        for (int i = 0; i < kRelics; ++i) if (i != but && r_[i].spot == spot && r_[i].state != Gone && r_[i].state != Carried && r_[i].state != Away) return true;
        return false;
    }
    int Relics::freeSpot(int but)
    {
        const int n = static_cast<int>(rules_.spots.size()), first = static_cast<int>(random_() % static_cast<unsigned>(n));
        for (int k = 0; k < n; ++k) if (!taken((first + k) % n, but)) return (first + k) % n;
        return first; // cannot be: more spots than relics
    }
    int Relics::nearest(Vec from, int but) const
    {
        int best = 0; float d = 1e30f;
        for (int i = 0; i < static_cast<int>(rules_.spots.size()); ++i)
            if (const float a = apart(from, rules_.spots[i]); a < d && !taken(i, but)) best = i, d = a;
        return best;
    }

    void Relics::enter(One &o, State s, uint64_t now)
    {
        // TMBO: one clock from appearing or falling until it begins to leave.
        if (!(o.state == Appears && s == Lying) && !(o.state == Flies && s == Lying)) o.since = now;
        if (s == Appears || s == Flies)
            o.lies = std::uniform_int_distribution<uint64_t>(60, 180)(random_) * 1000, o.away = std::uniform_int_distribution<uint64_t>(10000, 30000)(random_);
        if (!o.lies) o.lies = 60000;                 // joined while it lay there
        if (!o.away) o.away = 10000;
        o.state = s;
        if (s != Carried) o.car = -1;
    }

    std::vector<Event> Relics::start(uint64_t now)
    {
        std::vector<Event> out;
        for (int i = 0; i < kRelics; ++i)
            if (rules_.in[i] && r_[i].state == Gone) r_[i].spot = static_cast<uint8_t>(freeSpot(i)), enter(r_[i], Appears, now), out.push_back(tell(i));
        return out;
    }

    std::vector<Event> Relics::step(uint64_t now, bool host)
    {
        std::vector<Event> out;
        for (int i = 0; i < kRelics; ++i)
        {
            One &o = r_[i];
            const uint64_t t = now > o.since ? now - o.since : 0;
            // Everybody sees these end by himself.
            if (o.state == Appears && t >= kAppears) enter(o, Lying, now);
            else if (o.state == Flies && t >= kFlies) enter(o, Lying, now);
            else if (o.state == Vanishes && t >= kVanishes) enter(o, Away, now);
            // These the host decides.
            else if (host)
            {
                if (o.state == Lying && t > o.lies) enter(o, Leaving, now);
                else if (o.state == Leaving && t > kLeaving) enter(o, Vanishes, now);
                else if (o.state == Away && t > o.away) o.spot = static_cast<uint8_t>(freeSpot(i)), enter(o, Appears, now);
                else continue;
                out.push_back(tell(i));
            }
        }
        return out;
    }

    Relic Relics::ask(uint8_t relic, int8_t car, uint64_t now)
    {
        if (!known(relic)) return {0, -1, 0, Gone};
        One &o = r_[relic];
        if (car >= 0 && car < kCars && of(car) < 0 && (o.state == Appears || o.state == Lying || o.state == Leaving)) enter(o, Carried, now), o.car = car;
        return tell(relic);
    }

    std::optional<Relic> Relics::drop(int8_t car, Vec from, uint64_t now)
    {
        const int i = of(car);
        if (i < 0) return {};
        r_[i].spot = static_cast<uint8_t>(nearest(from, i));
        enter(r_[i], Flies, now);
        return tell(i);
    }

    bool Relics::apply(const Relic &e, uint64_t now)
    {
        if (!known(e.relic) || !rules_.in[e.relic] || e.place >= rules_.spots.size() || e.state == Gone || e.state > Flies) return false;
        if (e.state == Carried ? e.car < 0 || e.car >= kCars : e.car >= 0) return false;
        // After a change of host the books may differ for a moment: he is right, and says what became of the other one too.
        if (e.state == Carried) if (const int other = of(e.car); other >= 0 && other != e.relic) enter(r_[other], Away, now);
        One &o = r_[e.relic];
        // An answer "you did not get it" repeats what is known already: the clocks go on. It may even be a moment behind what this
        // PC has seen end by itself.
        if (o.spot == e.place && ((o.state == Lying && (e.state == Appears || e.state == Flies)) || (o.state == Away && e.state == Vanishes))) return true;
        if (o.state != e.state || o.spot != e.place) enter(o, static_cast<State>(e.state), now);
        o.spot = e.place, o.car = e.car;
        return true;
    }

    std::vector<Event> Relics::world() const
    {
        std::vector<Event> out;
        for (int i = 0; i < kRelics; ++i) if (r_[i].state != Gone) out.push_back(tell(i));
        return out;
    }

    float Relics::part(int relic, uint64_t now) const
    {
        if (!known(relic)) return 1;
        const One &o = r_[relic];
        const uint64_t whole = o.state == Appears ? kAppears : o.state == Vanishes ? kVanishes : o.state == Flies ? kFlies : 0;
        return !whole || now >= o.since + whole ? 1.0f : now <= o.since ? 0.0f : static_cast<float>(now - o.since) / static_cast<float>(whole);
    }

    Starts::Starts(std::vector<RoadPoint> points, std::vector<uint16_t> starts, uint32_t seed)
        : points_(fit(std::move(points))), starts_(fit(std::move(starts), points_.size())), random_(seed), used_(starts_.size(), -1) {}

    std::optional<Respawn> Starts::choose(int8_t car, const std::vector<Vec> &others)
    {
        const int n = static_cast<int>(starts_.size());
        if (!n || car < 0 || car >= kCars) return {};
        // Each start once before any is used again; a car that comes back frees its last one.
        for (int8_t &u : used_) if (u == car) u = -1;
        if (std::none_of(used_.begin(), used_.end(), [](int8_t u) { return u < 0; })) std::fill(used_.begin(), used_.end(), static_cast<int8_t>(-1));
        int s = static_cast<int>(random_() % static_cast<unsigned>(n));
        while (used_[s] >= 0) s = (s + 1) % n;
        used_[s] = car;
        int p = starts_[s];
        const auto clear = [&](int i) { return std::none_of(others.begin(), others.end(), [&](Vec o) { return apart(o, points_[i].pos) < 100; }); };
        // A car stands there: along the road to the next point, ten times at most. Then it has to do.
        for (int tries = 0; tries < 10 && !clear(p) && !points_[p].links.empty(); ++tries) p = points_[p].links[random_() % points_[p].links.size()];
        Respawn r;
        r.car = car, r.pos = points_[p].pos;
        if (!points_[p].links.empty())               // facing a neighbour
        {
            const Vec to = points_[points_[p].links[random_() % points_[p].links.size()]].pos;
            const float dx = to.x - r.pos.x, dy = to.y - r.pos.y;
            r.angle.z = std::atan2(dx, dy == 0 ? 0.01f : dy);
        }
        return r;
    }
}
