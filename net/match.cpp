#include "match.h"

#include <algorithm>
#include <cmath>

namespace tw::net
{
    namespace
    {
        constexpr int kSettle = 91;                  // steps until a car's own physics may carry it (TMBO: 91 fields)
        constexpr uint64_t kCredit = 10000;          // who hit last in this time gets the kill
        constexpr uint64_t kAskAgain = 1000, kLongestWait = 60000, kRowEvery = 500;
        constexpr uint32_t kGoIn = 1000;             // ms from the host's word to the start: it has reached everybody by then
        constexpr float kRelicReach = 40;            // not read from the game yet: a guess, to be settled by trying
        constexpr float kPickupReach = 500;          // a host believes nobody who is further away; generous, for bad lines
        constexpr float kMostShock = 50, kMostBack = 200;
        constexpr int kSlayer = 0, kBacklash = 3, kBuster = 4, kParasite = 8;
        constexpr uint16_t kCrazy = 0xA0, kDarkside = 0x1A0;
        constexpr uint8_t kRoadkillSpecial = 0x11;

        float apart(Vec a, Vec b) { return std::fabs(a.x - b.x) + std::fabs(a.y - b.y) + std::fabs(a.z - b.z); }
        RelicRules relicRules(const MapData &m, bool on) { RelicRules r; r.spots = m.relicSpots; r.in.fill(on); return r; }
        uint32_t mix(uint32_t x) { x ^= x >> 16, x *= 0x45d9f3bu, x ^= x >> 16, x *= 0x45d9f3bu; return x ^ x >> 16; }
    }

    uint8_t Match::botSlots(const std::vector<int> &players, uint8_t botCars)
    {
        uint8_t in = 0, out = 0;
        for (const int p : players) if (good(p)) in |= static_cast<uint8_t>(1 << p);
        if (players.empty()) return 0;
        for (int left = 3 - static_cast<int>(players.size()), s = kCars - 1; left > 0 && s >= 0; --s)
            if (botCars >> s & 1 && !(in >> s & 1)) out |= static_cast<uint8_t>(1 << s), --left;
        return out;
    }
    uint16_t Match::spareKind(uint32_t seed, int slot) { return static_cast<uint16_t>((1 + mix(seed + static_cast<uint32_t>(slot) * 977) % 14) * 0x20); } // not Minion

    Match::Match(Session &session, Game &game, MapData map, Start start, const std::vector<int> &players, uint64_t now)
        : session_(session), game_(game), map_(std::move(map)), self_(start.self), seed_(start.seed), botCars_(start.botCars), late_(start.late), way_(start.way),
          pickups_(map_.pickups, static_cast<uint32_t>(now)), relics_(relicRules(map_, start.relics), static_cast<uint32_t>(now) * 31), starts_(map_.points, map_.starts, static_cast<uint32_t>(now) * 17),
          players_(players), scores_(start.rules), shown_(map_.pickups.kinds.size(), -2), askedPickup_(map_.pickups.kinds.size()), broken_(kObjects)
    {
        bots_ = botSlots(players_, botCars_);
        session_.setBots(bots_);
        term_ = session_.term(), host_ = session_.host();
        for (int c = 0; c < kCars; ++c)
        {
            Car &k = cars_[c];
            k.ghost = Ghost(way_), k.heard = now;
            k.kind = start.cars[c].kind, k.here = true, k.placed = !late_ || (bots_ >> c & 1);
        }
        for (int c = 0; c < kCars; ++c)
            if (const Owner o = owner(c); o == Owner::Nobody || o != start.cars[c].owner)
            {
                // Not in the match, or not as the game was told before it loaded. The others' cars come with their first word.
                gone(c, now), cars_[c].removed = 0;
                if (o == Owner::MyBot || o == Owner::Mine) game_.add(c, cars_[c].kind, o), cars_[c].here = true;
            }
        // Everybody starts somewhere else, and nobody has to ask for it: the same shuffled list on every PC.
        if (!late_ && !map_.starts.empty())
        {
            std::vector<uint16_t> s = map_.starts;
            uint32_t r = mix(seed_ ^ 0x5bd1e995u);
            for (size_t i = s.size(); i > 1; --i) r = mix(r + static_cast<uint32_t>(i)), std::swap(s[i - 1], s[r % i]);
            for (int c = 0; c < kCars; ++c)
                if (mine(c) && cars_[c].here)
                {
                    const RoadPoint &p = map_.points[s[static_cast<size_t>(c) % s.size()]];
                    Vec to{p.pos.x, p.pos.y + 1, 0};
                    for (const uint16_t l : p.links) if (l < map_.points.size()) { to = map_.points[l].pos; break; }
                    lives(c, p.pos, std::atan2(to.x - p.pos.x, to.y - p.pos.y == 0 ? 0.01f : to.y - p.pos.y));
                }
        }
        begun_ = now, loaded_ = static_cast<uint8_t>(1 << self_);
        game_.hold(holding_ = true);
        tell(Loaded{}, now);
        if (!session_.isHost()) tell(self_, WorldAsk{}, now, session_.host());
        showPickups();
    }

    Owner Match::owner(int car) const
    {
        if (!good(car)) return Owner::Nobody;
        if (bots_ >> car & 1) return session_.isHost() ? Owner::MyBot : Owner::HostBot;
        return car == self_ ? Owner::Mine : std::find(players_.begin(), players_.end(), car) != players_.end() ? Owner::Other : Owner::Nobody;
    }

    void Match::lives(int car, Vec at, float heading)
    {
        Car &k = cars_[car];
        k.dead = k.mayDie = false, k.placed = true, k.asked = 0, k.hitBy = -1, k.steps = 0, k.relic = -1, k.deadSeen = 0;
        k.ghost = Ghost(way_), life_[car] = {}, had_[car] = 0;
        game_.fresh(car, at, heading);
        k.was = at;
    }

    // ---- who is in

    void Match::players(const std::vector<int> &slots, uint64_t now)
    {
        if (slots == players_) return;
        const std::vector<int> old = players_;
        players_ = slots;
        for (const int p : old) if (p != self_ && std::find(slots.begin(), slots.end(), p) == slots.end()) gone(p, now), scores_.left(p), loaded_ &= static_cast<uint8_t>(~(1 << p));
        for (const int p : slots)
            if (good(p) && p != self_ && std::find(old.begin(), old.end(), p) == old.end())
                cars_[p].placed = false, scores_.joined(p), forget(p), cars_[p].heard = now; // his car appears with his first word
        bots(now);
        if (session_.isHost()) tell(scores_.base(), now);
    }

    void Match::gone(int car, uint64_t now)
    {
        if (!good(car)) return;
        Car &k = cars_[car];
        if (session_.isHost()) if (const auto r = relics_.drop(static_cast<int8_t>(car), k.was, now)) tell(*r, now);
        if (k.here) game_.remove(car);
        const uint16_t kind = k.kind;
        k = Car();
        k.kind = kind, k.ghost = Ghost(way_), k.removed = now, k.removedClock = session_.clock(now);
    }

    void Match::bots(uint64_t now)
    {
        const uint8_t want = botSlots(players_, botCars_), old = bots_;
        if (want == old) return;
        for (int c = 0; c < kCars; ++c) if (old >> c & 1 && !(want >> c & 1)) gone(c, now), cars_[c].removed = 0, scores_.left(c); // a player may take this slot at once
        bots_ = want;
        session_.setBots(bots_);
        for (int c = 0; c < kCars; ++c)
            if (want >> c & 1 && !(old >> c & 1))
            {
                if (cars_[c].here) gone(c, now);
                cars_[c].placed = false, cars_[c].heard = now, scores_.joined(c), forget(c);
                if (session_.isHost()) game_.add(c, cars_[c].kind, Owner::MyBot), cars_[c].here = true;
            }
    }

    // The new host goes on with what he has; everybody then hears it from him, so that all the books agree.
    void Match::hostChanged(uint64_t now)
    {
        const int old = host_;
        term_ = session_.term(), host_ = session_.host();
        if (good(old) && old != host_ && old != self_) gone(old, now); // at once; if he is still there, his next words bring him back
        for (int c = 0; c < kCars; ++c) if (bots_ >> c & 1 && cars_[c].here) game_.owner(c, owner(c));
        if (session_.isHost())
        {
            // Carriers who are not in the match any more.
            for (int c = 0; c < kCars; ++c)
                if (owner(c) == Owner::Nobody || (c != self_ && !cars_[c].here))
                    if (const auto r = relics_.drop(static_cast<int8_t>(c), cars_[c].was, now)) tell(*r, now);
            world(now, -1);
            for (int c = 0; c < kCars; ++c) if (bots_ >> c & 1 && !cars_[c].here) game_.add(c, cars_[c].kind, Owner::MyBot), cars_[c].here = true;
        }
        if (held_ && !session_.isHost()) tell(self_, Loaded{}, now, host_);
        // What the old one did not answer.
        for (int c = 0; c < kCars; ++c) if (mine(c) && cars_[c].asked) cars_[c].asked = 1;
        std::fill(askedPickup_.begin(), askedPickup_.end(), 0), askedRelic_.fill(0);
    }

    void Match::world(uint64_t now, int to)
    {
        for (const Event &e : pickups_.world()) tell(self_, e, now, to);
        for (const Event &e : relics_.world()) tell(self_, e, now, to);
        WorldObjects o;
        for (int i = 0; i < kObjects; ++i) if (broken_[i]) o.gone[i / 8] |= static_cast<uint8_t>(1 << (7 - i % 8));
        tell(self_, o, now, to);
        tell(self_, scores_.base(), now, to);
        if (started_) tell(self_, Go{goAt_}, now, to);
        if (over_) tell(self_, *over_, now, to);
    }

    // ---- the start, the score and the end

    uint8_t Match::playing() const
    {
        uint8_t in = bots_;
        for (const int p : players_) if (good(p)) in |= static_cast<uint8_t>(1 << p);
        return in;
    }
    std::vector<int> Match::waiting() const
    {
        std::vector<int> r;
        if (!started_) for (const int p : players_) if (good(p) && !(loaded_ >> p & 1)) r.push_back(p);
        return r;
    }
    uint32_t Match::elapsed(uint64_t now) const
    {
        const int32_t t = started_ ? static_cast<int32_t>(session_.clock(now) - goAt_) : 0;
        return t > 0 ? static_cast<uint32_t>(t) : 0;
    }
    void Match::tellRow(int car, uint64_t now, int to) { tell(car, scores_.row(car), now, to); }
    void Match::wasHurt(int car, int by, float amount)
    {
        if (!good(car) || !mine(car) || held_ || over_) return;
        scores_.hurt(car, by, amount);
        // For the share of a kill: what others did, and not more than he had left. Healing does not take it back.
        if (good(by) && by != car && amount > 0) life_[car][by] += had_[car] > 0 ? std::min(amount, had_[car]) : amount;
        had_[car] = 0;
        rowNew_ |= static_cast<uint8_t>(1 << car);
    }

    void Match::startAndEnd(uint64_t now)
    {
        if (session_.isHost() && !started_ && session_.clockKnown() && (waiting().empty() || now > begun_ + kLongestWait))
        {
            started_ = true, goAt_ = session_.clock(now) + kGoIn;
            tell(Go{goAt_}, now);
        }
        if (held_ && started_ && static_cast<int32_t>(session_.clock(now) - goAt_) >= 0)
        {
            held_ = false;
            if (session_.isHost())
            {
                for (const Event &e : pickups_.start()) tell(e, now);
                for (const Event &e : relics_.start(now)) tell(e, now);
            }
        }
        for (int c = 0; c < kCars; ++c)
            if (rowNew_ >> c & 1 && mine(c) && now >= rowTold_[c] + kRowEvery) rowTold_[c] = now, rowNew_ &= static_cast<uint8_t>(~(1 << c)), tellRow(c, now);
        if (session_.isHost() && !held_ && !over_)
            if (const auto o = scores_.over(playing(), elapsed(now))) over_ = o, tell(*o, now);
        if (const bool hold = held_ || over_.has_value(); hold != holding_) game_.hold(holding_ = hold);
    }

    // ---- every step

    void Match::before(uint64_t now)
    {
        if (session_.term() != term_ || session_.host() != host_) hostChanged(now);
        for (int c = 0; c < kCars; ++c) if (cars_[c].here) cars_[c].was = game_.place(c);
    }

    void Match::after(uint64_t now)
    {
        for (int c = 0; c < kCars; ++c)
        {
            Car &k = cars_[c];
            if (!k.here) continue;
            ++k.steps;
            if (mine(c)) { place(c, now), sendCar(c, now); continue; }
            if (k.dead || !k.ghost.known()) continue;
            if (!k.still && now > k.heard + 1000)
            {
                // Without a word his copy would drive on with the last buttons for ever.
                CarState s = k.ghost.last();
                s.input.fill(0), s.speed = 0, k.still = true;
                game_.show(c, s), game_.steer(c, game_.heading(c), 0);
            }
            const Vec at = game_.place(c), to = k.ghost.step(at, {at.x - k.was.x, at.y - k.was.y, at.z - k.was.z});
            if (k.ghost.jumped()) game_.jump(c, to, k.ghost.heading());
            else if (to.x != at.x || to.y != at.y || k.ghost.turnBy() != 0) game_.move(c, to, k.ghost.turnBy());
        }
        startAndEnd(now);
        if (held_ || over_) { showPickups(), showRelics(now); return; }
        for (const Event &e : pickups_.step(now, session_.isHost(), static_cast<int>(players_.size()))) tell(e, now);
        for (const Event &e : relics_.step(now, session_.isHost())) tell(e, now);
        showPickups(), showRelics(now);
        // Our car drives over a relic.
        if (const Car &k = cars_[self_]; k.here && !k.dead && relics_.mayTake(static_cast<int8_t>(self_), now))
            for (int r = 0; r < kRelics; ++r)
            {
                const auto s = relics_.state(r);
                if ((s != Relics::Appears && s != Relics::Lying && s != Relics::Leaving) || (askedRelic_[r] && now < askedRelic_[r] + kAskAgain)) continue;
                if (apart(game_.place(self_), map_.relicSpots[relics_.spot(r)]) < kRelicReach) { askedRelic_[r] = now, tell(self_, RelicAsk{static_cast<uint8_t>(r)}, now, session_.host()); break; }
            }
    }

    // Dead long enough, or here for the first time: a place from the host.
    void Match::place(int car, uint64_t now)
    {
        Car &k = cars_[car];
        if ((!k.dead && k.placed) || (k.dead && now < k.diedAt + Starts::kWait) || (k.asked && now < k.asked + Starts::kAgain)) return;
        k.asked = now;
        tell(car, RespawnAsk{}, now, session_.host());
    }

    void Match::sendCar(int car, uint64_t now)
    {
        if (!session_.clockKnown()) return;
        Car &k = cars_[car];
        CarState s = game_.read(car);
        const Vec at = game_.place(car);
        s.time = session_.clock(now), s.kind = k.kind, s.type = bots_ >> car & 1 ? 2 : 1;
        s.moveX = at.x - k.was.x, s.moveY = at.y - k.was.y;
        if (std::fabs(s.moveX) + std::fabs(s.moveY) > 100) s.moveX = s.moveY = 0; // put somewhere else: that is no speed
        s.flags = static_cast<uint8_t>((s.flags & ~(CarState::Dead | CarState::Running)) | (k.dead ? CarState::Dead : 0) | (k.steps > kSettle ? CarState::Running : 0));
        if (!k.placed) s.type = 0;
        session_.car(static_cast<uint8_t>(car), s, now);
    }

    void Match::showPickups()
    {
        for (int p = 0; p < pickups_.size(); ++p)
            if (const int now = pickups_.there(p) ? pickups_.kind(p) : -1; shown_[p] != now) shown_[p] = now, game_.pickup(p, now >= 0, pickups_.kind(p));
    }
    void Match::showRelics(uint64_t now)
    {
        for (int c = 0; c < kCars; ++c)
            if (const int r = cars_[c].dead ? -1 : relics_.of(static_cast<int8_t>(c)); cars_[c].here && cars_[c].relic != r) cars_[c].relic = r, game_.relic(c, r);
        for (int r = 0; r < kRelics; ++r)
            if (const int s = relics_.spot(r); relics_.state(r) != Relics::Gone && s >= 0 && s < static_cast<int>(map_.relicSpots.size()))
                game_.relicAt(r, relics_.state(r), map_.relicSpots[s], relics_.part(r, now));
    }

    // ---- what the others say

    void Match::take(const Session::Input &in, uint64_t now)
    {
        // Session has checked that he may speak for this car.
        if (const auto *c = std::get_if<0>(&in.what)) record(c->first, c->second, now);
        else { const CarEvent &e = std::get<1>(in.what); event(in.from, e.car, e.event, now); }
    }

    void Match::record(int car, const CarState &s, uint64_t now)
    {
        if (!good(car) || mine(car) || s.kind != cars_[car].kind || owner(car) == Owner::Nobody) return; // another car than the loaded one cannot be
        Car &k = cars_[car];
        // Older than his leaving: he is gone.
        if (k.removed && (static_cast<int32_t>(s.time - k.removedClock) <= 0 || now < k.removed + 500)) return;
        if (s.type == 0) return; // he still loads or has no place yet
        if (!k.here)
        {
            k.here = true, k.removed = 0;
            game_.add(car, k.kind, owner(car));
            lives(car, s.pos, s.heading);
        }
        k.heard = now, k.still = false;
        const bool dead = s.flags & CarState::Dead;
        if (k.dead)
        {
            // A state from before his death may come after the news of it.
            if (dead || static_cast<int32_t>(s.time - k.diedClock) <= 0) return;
            lives(car, s.pos, s.heading);
        }
        else if (dead)
        {
            // The news of it comes for sure. If not, we came after it happened.
            if (!k.deadSeen) k.deadSeen = now;
            else if (now > k.deadSeen + 1000) k.dead = k.mayDie = true, k.diedAt = now, k.diedClock = s.time, game_.blowUp(car);
            return;
        }
        k.deadSeen = 0;
        game_.show(car, s);
        if (k.ghost.record(s, session_.clock(now), game_.place(car), game_.heading(car))) game_.jump(car, k.ghost.place(), k.ghost.heading()), k.was = k.ghost.place();
        game_.steer(car, k.ghost.heading(), k.ghost.speed());
    }

    void Match::score(int car, int killer, const std::array<uint8_t, kCars> &grade, uint64_t now)
    {
        scores_.died(car, killer, grade);
        if (scores_.rules().scoring == Scoring::DogEatDog && car != self_ && grade[self_] && grade[self_] < kWorth.size() && rewards_.size() < 16)
            rewards_.push_back({grade[self_], kWorth[grade[self_]], car, now});
    }
    void Match::dies(int car, int killer, uint32_t at, const std::array<uint8_t, kCars> &grade, uint64_t now)
    {
        Car &k = cars_[car];
        k.dead = k.mayDie = true, k.diedAt = now, k.diedClock = at, k.asked = 0;
        score(car, killer, grade, now);
        if (mine(car)) rowNew_ |= static_cast<uint8_t>(1 << car), rowTold_[car] = 0;
        if (session_.isHost()) if (const auto r = relics_.drop(static_cast<int8_t>(car), k.here ? game_.place(car) : k.was, now)) tell(*r, now);
    }

    void Match::event(int from, int car, const Event &e, uint64_t now)
    {
        const bool host = session_.isHost(), other = !mine(car);
        Car &k = cars_[car];
        if (const auto *x = std::get_if<Shot>(&e))
        {
            if (!other || !k.here || k.dead) return;
            Shot s = *x;
            if (s.target >= 0 && !cars_[s.target].here) s.target = -1;
            const bool volley = s.weapon != k.lastWeapon || now > k.lastShot + 1000;
            k.lastWeapon = s.weapon, k.lastShot = now;
            game_.fire(car, s, volley);
        }
        else if (const auto *c = std::get_if<ShotChange>(&e)) { if (other && k.here) game_.change(car, *c); }
        else if (const auto *h = std::get_if<SpecialHit>(&e))
        {
            if (!other || !mine(h->target) || !cars_[h->target].here || cars_[h->target].dead) return;
            // Only from those who can do it, and not more than it can be.
            const bool back = relics_.of(static_cast<int8_t>(car)) == kBacklash;
            const float most = (k.kind == kCrazy || k.kind == kDarkside ? kMostShock * (relics_.of(static_cast<int8_t>(car)) == kSlayer ? 2 : 1) : 0);
            const float damage = std::min(h->damage, back ? std::max(most, kMostBack) : most);
            if (damage <= 0) return;
            cars_[h->target].hitBy = car, cars_[h->target].hitAt = now;
            had_[h->target] = game_.read(h->target).health;
            game_.hurt(h->target, car, damage);
        }
        else if (const auto *d = std::get_if<Died>(&e))
        {
            // Every death counts, also one we had seen already from his state. But nobody dies twice in five seconds.
            if (!other || (k.saidDead && now < k.saidDead + 5000)) return;
            k.saidDead = now;
            const uint32_t clock = session_.clock(now), at = static_cast<int32_t>(clock - d->time) < 0 ? clock : d->time;
            const bool over = k.ghost.known() && !k.dead && static_cast<int32_t>(k.ghost.last().time - at) > 0, blow = k.here && !k.dead;
            if (over) { score(car, d->killer, d->grade, now); return; } // he is back already
            dies(car, d->killer, at, d->grade, now);
            if (blow) game_.blowUp(car);
        }
        else if (const auto *d2 = std::get_if<Drain>(&e))
        {
            if (from != self_ && relics_.of(static_cast<int8_t>(self_)) == kParasite && !cars_[self_].dead) game_.heal(self_, std::min(d2->amount, kMostBack));
        }
        else if (const auto *a = std::get_if<PickupAsk>(&e))
        {
            if (!host) return;
            const bool may = k.here && !k.dead && a->pickup < map_.pickupAt.size() && apart(game_.place(car), map_.pickupAt[a->pickup]) < kPickupReach;
            const int kind = pickups_.kind(a->pickup);
            const Event answer = may ? pickups_.ask(a->pickup, static_cast<int8_t>(car)) : Event(PickupNo{a->pickup});
            if (!std::holds_alternative<PickupTaken>(answer)) { if (from != self_) tell(self_, answer, now, from); return; }
            tell(answer, now);
            if (mine(car)) game_.give(car, kind);
        }
        else if (const auto *t = std::get_if<PickupTaken>(&e))
        {
            const int kind = pickups_.kind(t->pickup);
            if (pickups_.apply(e) && good(t->car) && mine(t->car) && !cars_[t->car].dead) game_.give(t->car, kind);
        }
        else if (std::holds_alternative<PickupBack>(e) || std::holds_alternative<FullHealth>(e) || std::holds_alternative<WorldPickups>(e)) pickups_.apply(e);
        else if (const auto *o = std::get_if<ObjectGone>(&e)) { if (!broken_[o->object]) broken_[o->object] = 1, game_.breakObject(o->object); }
        else if (const auto *w = std::get_if<WorldObjects>(&e))
        {
            for (int i = 0; i < kObjects; ++i) if (w->gone[i / 8] >> (7 - i % 8) & 1 && !broken_[i]) broken_[i] = 1, game_.breakObject(i);
        }
        else if (std::holds_alternative<WorldAsk>(e)) { if (host && from != self_) world(now, from); }
        else if (std::holds_alternative<Loaded>(e))
        {
            if (from != car || !good(from)) return;
            loaded_ |= static_cast<uint8_t>(1 << from);
            for (int c = 0; c < kCars; ++c) if (mine(c)) tellRow(c, now, from);
            if (host && started_) tell(self_, Go{goAt_}, now, from);
        }
        else if (const auto *g = std::get_if<Go>(&e)) { if (!started_) started_ = true, goAt_ = g->at; }
        else if (const auto *row = std::get_if<Tally>(&e)) { if (other) scores_.take(car, *row); }
        else if (const auto *ba = std::get_if<TallyLeft>(&e)) { if (!host) scores_.take(*ba); }
        else if (const auto *ov = std::get_if<Over>(&e)) { if (!over_) over_ = *ov; }
        else if (std::holds_alternative<RespawnAsk>(e))
        {
            // A little less than the eight seconds: his news of it took its time to come.
            if (!host || !(k.dead ? now + 2000 >= k.diedAt + Starts::kWait : !k.placed)) return;
            std::vector<Vec> others;
            for (int c = 0; c < kCars; ++c) if (c != car && cars_[c].here && !cars_[c].dead) others.push_back(game_.place(c));
            if (const auto r = starts_.choose(static_cast<int8_t>(car), others))
            {
                tell(*r, now);
                if (mine(car)) lives(car, r->pos, r->angle.z);
            }
        }
        else if (const auto *r = std::get_if<Respawn>(&e))
        {
            // Only when we wait for it. The others' cars come back with their own word.
            if (mine(r->car) && cars_[r->car].here && (cars_[r->car].dead || !cars_[r->car].placed)) lives(r->car, r->pos, r->angle.z);
        }
        else if (const auto *ra = std::get_if<RelicAsk>(&e))
        {
            if (!host || !k.here || k.dead) return;
            const int spot = relics_.spot(ra->relic);
            if (spot < 0 || spot >= static_cast<int>(map_.relicSpots.size()) || apart(game_.place(car), map_.relicSpots[spot]) > kPickupReach) return;
            const Relic answer = relics_.ask(ra->relic, static_cast<int8_t>(car), now);
            if (answer.state == Relics::Gone) return;
            if (answer.car == car) tell(answer, now);
            else if (from != self_) tell(self_, answer, now, from);
        }
        else if (const auto *rr = std::get_if<Relic>(&e)) relics_.apply(*rr, now);
        else if (std::holds_alternative<RelicDrop>(e))
        {
            if (host) if (const auto x2 = relics_.drop(static_cast<int8_t>(car), k.here ? game_.place(car) : k.was, now)) tell(*x2, now);
        }
    }

    // ---- what the game asks

    bool Match::damage(int victim, int by, float &amount, Cause cause, uint64_t now)
    {
        if (!good(victim)) return true;
        const bool shooters = cause != Cause::Ordinary && good(by) && by != victim;
        if (!mine(victim))
        {
            if (shooters && mine(by) && !cars_[victim].dead && amount > 0)
                tell(by, SpecialHit{static_cast<int8_t>(victim), static_cast<uint8_t>(cause), 0, amount}, now, ownerSlot(victim));
            return false;
        }
        if (held_ || over_ || cars_[victim].dead || (shooters && !mine(by))) return false; // his PC tells us
        had_[victim] = game_.read(victim).health;
        if (amount > 0 && good(by) && by != victim) cars_[victim].hitBy = by, cars_[victim].hitAt = now;
        return true;
    }

    bool Match::death(int car, uint64_t now)
    {
        if (!good(car)) return true;
        Car &k = cars_[car];
        if (!mine(car)) return k.mayDie;
        if (k.dead) return true;
        const int killer = k.hitBy >= 0 && now <= k.hitAt + kCredit ? k.hitBy : -1;
        const uint32_t at = session_.clock(now);
        const auto grade = grades(life_[car], car, killer);
        life_[car] = {};
        tell(car, Died{static_cast<int8_t>(killer), game_.place(car), at, grade}, now);
        dies(car, killer, at, grade, now);
        return true;
    }

    bool Match::touch(int car, int pickup, uint64_t now)
    {
        if (!good(car) || pickup < 0 || pickup >= pickups_.size()) return false;
        const int kind = pickups_.kind(pickup);
        if (kind >= 10 && kind != kFullHealth) return mine(car); // what these do is not known; the game does it, for its own car
        if (!mine(car) || held_ || over_ || cars_[car].dead || !pickups_.there(pickup) || (askedPickup_[pickup] && now < askedPickup_[pickup] + kAskAgain)) return false;
        askedPickup_[pickup] = now;
        tell(car, PickupAsk{static_cast<uint8_t>(pickup)}, now, session_.host());
        return false; // when the host says so
    }

    bool Match::shot(int car, Shot &s, uint64_t now)
    {
        if (good(car) && (held_ || over_)) return false;
        if (!good(car) || s.weapon == 0) return true; // machine guns: every PC from the buttons
        if (!mine(car)) return false;                 // his PC announces it
        s.id = ++cars_[car].shotId, s.kind = cars_[car].kind;
        if (s.target >= 0 && (!good(s.target) || !cars_[s.target].here)) s.target = -1;
        tell(car, s, now);
        return true;
    }
    void Match::shotChanged(int car, const ShotChange &c, uint64_t now) { if (good(car) && mine(car)) tell(car, c, now); }

    void Match::relicDid(int relic, int from, int to, float amount, uint64_t now)
    {
        if (!good(from) || !good(to) || from == to) return;
        if (relic == kBuster)                         // `from` hit `to`, and only to's PC knows for sure
        {
            if (!mine(to) || relics_.of(static_cast<int8_t>(to)) < 0) return;
            if (to == self_) relics_.struck(now);
            tell(to, RelicDrop{1, game_.place(to)}, now, session_.host());
        }
        else if (relic == kParasite)                  // `from` did damage to `to` and gets life for it
        {
            if (!mine(to) || amount <= 0) return;
            if (mine(from)) game_.heal(from, amount);
            else if (!(bots_ >> from & 1)) tell(to, Drain{amount}, now, from);
        }
        else if (relic == kBacklash)                  // from's shield throws it back to `to`
        {
            if (!mine(from) || amount <= 0) return;
            if (mine(to)) game_.hurt(to, from, amount);
            else tell(from, SpecialHit{static_cast<int8_t>(to), 0, 0, amount}, now, ownerSlot(to));
        }
    }

    void Match::broke(int object, uint64_t now)
    {
        if (object < 0 || object >= kObjects || broken_[object]) return;
        broken_[object] = 1;
        tell(ObjectGone{static_cast<uint16_t>(object)}, now);
    }

    void Match::dropRelic(uint64_t now)
    {
        if (relics_.of(static_cast<int8_t>(self_)) >= 0) tell(self_, RelicDrop{0, game_.place(self_)}, now, session_.host());
    }
}
