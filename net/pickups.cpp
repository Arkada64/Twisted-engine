#include "pickups.h"

#include <algorithm>

namespace tw::net
{
    namespace
    {
        PickupRules fit(PickupRules r)
        {
            if (r.kinds.size() > static_cast<size_t>(kPickups)) r.kinds.resize(kPickups);
            r.fullHealth = std::clamp(r.fullHealth, 0, 2);
            return r;
        }
    }

    Pickups::Pickups(PickupRules rules, uint32_t seed) : rules_(fit(std::move(rules))), random_(seed), there_(rules_.kinds.size(), 1) {}

    int Pickups::wander(int pickup) const { for (int i = 0; i < 2; ++i) if (full_[i].at == pickup) return i; return -1; }
    int Pickups::kind(int pickup) const { return pickup < 0 || pickup >= size() ? -1 : wander(pickup) >= 0 ? kFullHealth : rules_.kinds[pickup]; }
    float Pickups::leaving(int pickup) const
    {
        const int i = pickup < 0 ? -1 : wander(pickup);
        if (i < 0 || !there(pickup)) return 1;
        const uint64_t left = stay(i) > full_[i].stood ? stay(i) - full_[i].stood : 0;
        return left >= 8000 ? 1.0f : static_cast<float>(left) / 8000.0f;
    }

    // TMBO: start at a random pickup and take the first that is an ordinary one and no full health already.
    int Pickups::elsewhere(int from)
    {
        if (!size()) return -1;
        const int first = static_cast<int>(random_() % static_cast<unsigned>(size()));
        for (int k = 0; k < size(); ++k)
            if (const int p = (first + k) % size(); p != from && wander(p) < 0 && rules_.kinds[p] < 10) return p;
        return -1;
    }

    Event Pickups::move(int place)
    {
        const int before = full_[place].at, to = elsewhere(before);
        FullHealth e;
        e.place = static_cast<uint8_t>(place);
        e.pickup = static_cast<uint8_t>(to < 0 ? before : to);
        // Nothing stood anywhere before: `before` names the same pickup.
        e.before = static_cast<uint8_t>(before < 0 ? e.pickup : before);
        e.kind = std::min<uint8_t>(rules_.kinds[e.before], 17);
        apply(e);
        return e;
    }

    std::vector<Event> Pickups::start()
    {
        std::vector<Event> out;
        for (int i = 0; i < rules_.fullHealth; ++i) if (full_[i].at < 0 && elsewhere(-1) >= 0) out.push_back(move(i));
        return out;
    }

    std::vector<Event> Pickups::step(uint64_t now, bool host, int players)
    {
        std::vector<Event> out;
        if (!running_) { running_ = true, last_ = now; }
        const uint64_t passed = now > last_ ? std::min<uint64_t>(now - last_, 60000) : 0;
        last_ = now;
        // One clock for each kind. It never stops, whether something is missing or not.
        for (uint8_t kind = 0; kind < 18; ++kind)
        {
            if (kind >= 10 && (kind != kFullHealth || !rules_.fullHealth)) continue;
            waited_[kind] += passed;
            if (wait_[kind] && waited_[kind] <= wait_[kind]) continue;
            if (wait_[kind] && host)
            {
                std::vector<int> missing;
                for (int p = 0; p < size(); ++p) if (!there_[p] && this->kind(p) == kind) missing.push_back(p);
                if (!missing.empty())
                {
                    const int p = missing[random_() % missing.size()];
                    if (kind == kFullHealth) out.push_back(move(wander(p)));
                    else { const PickupBack e{static_cast<uint8_t>(p)}; apply(e), out.push_back(e); }
                }
            }
            const double part = std::uniform_real_distribution<double>(0, 1)(random_), lo = rules_.min[kind], hi = std::max(rules_.max[kind], rules_.min[kind]);
            const double fewer = 1.0714 - 0.0714 * std::clamp(players, 1, kCars);
            wait_[kind] = static_cast<uint64_t>(std::clamp((lo + part * (hi - lo)) * fewer, 1.0, 3600.0) * 1000), waited_[kind] = 0;
        }
        // A full health that nobody takes goes somewhere else.
        for (int i = 0; i < rules_.fullHealth; ++i)
        {
            Wander &w = full_[i];
            if (w.at < 0 || !there_[w.at]) continue;
            w.stood += passed;
            if (host && w.stood >= stay(i)) out.push_back(move(i));
        }
        return out;
    }

    Event Pickups::ask(uint8_t pickup, int8_t car)
    {
        if (!there(pickup) || car < 0 || car >= kCars) return PickupNo{pickup};
        const PickupTaken e{pickup, car};
        apply(e);
        return e;
    }

    bool Pickups::apply(const Event &event)
    {
        if (const auto *t = std::get_if<PickupTaken>(&event))
        {
            if (t->pickup >= size()) return false;
            there_[t->pickup] = 0;
            return true;
        }
        if (const auto *b = std::get_if<PickupBack>(&event))
        {
            if (b->pickup >= size()) return false;
            there_[b->pickup] = 1;
            return true;
        }
        if (const auto *f = std::get_if<FullHealth>(&event))
        {
            // What stood there before is known from the map; the other side's word for it is not needed.
            if (f->place >= rules_.fullHealth || f->pickup >= size() || rules_.kinds[f->pickup] >= 10) return false;
            if (const int other = wander(f->pickup); other >= 0 && other != f->place) return false;
            Wander &w = full_[f->place];
            if (w.at >= 0) there_[w.at] = 1;
            w = {f->pickup, 0}, there_[f->pickup] = 1;
            return true;
        }
        if (const auto *w = std::get_if<WorldPickups>(&event))
        {
            for (int p = 0; p < size(); ++p) there_[p] = w->there[p / 8] >> (7 - p % 8) & 1;
            return true;
        }
        return false;
    }

    std::vector<Event> Pickups::world() const
    {
        std::vector<Event> out;
        for (int i = 0; i < rules_.fullHealth; ++i)
            if (full_[i].at >= 0) { const auto p = static_cast<uint8_t>(full_[i].at); out.push_back(FullHealth{static_cast<uint8_t>(i), p, p, rules_.kinds[p]}); }
        WorldPickups w;
        for (int p = 0; p < size(); ++p) if (there_[p]) w.there[p / 8] |= static_cast<uint8_t>(1 << (7 - p % 8));
        out.push_back(w); // last: it also says whether a full health is there
        return out;
    }
}
