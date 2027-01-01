// The match code without a game: bad packets, a bad connection, who may say what, and the drawing speed. Ends with 0 when all is well.
#include "../ghost.h"
#include "../pickups.h"
#include "../relics.h"
#include "../session.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <random>

using namespace tw::net;
static int bad = 0;
#define CHECK(x) do { if (!(x)) std::printf("FAIL %d: %s\n", __LINE__, #x), ++bad; } while (0)
static std::mt19937 rnd(7);
static unsigned r(unsigned n) { return static_cast<unsigned>(rnd() % n); }

struct Net // eight PCs, each with its own clock, packets that get lost, late, doubled
{
    unsigned loss, delay, jitter; uint64_t now = 0;
    std::multimap<uint64_t, std::tuple<int, int, std::vector<uint8_t>>> way;
    std::vector<std::unique_ptr<Session>> pc;
    std::function<bool(int, int)> cut = [](int, int) { return false; }; // from, to: nothing gets through
    uint64_t own(int i) const { return now + 1000000ull * static_cast<unsigned>(i + 1); }
    Net(int n, unsigned l, unsigned d, unsigned j) : loss(l), delay(d), jitter(j)
    {
        for (int i = 0; i < n; ++i)
            pc.push_back(std::make_unique<Session>(i, [this, i](int to, const uint8_t *b, size_t s)
            {
                for (int k = 0; k < (r(50) ? 1 : 2); ++k)
                    if (r(100) >= loss && !cut(i, to)) way.emplace(now + delay + r(jitter + 1), std::tuple{i, to, std::vector<uint8_t>(b, b + s)});
            }));
        for (int i = 0; i < n; ++i) { for (int k = 0; k < n; ++k) pc[i]->setPlayer(k, true, own(i)); pc[i]->setHost(0, own(i)); }
    }
    void run(uint64_t ms) { for (const uint64_t end = now + ms; now < end; ++now) while (!way.empty() && way.begin()->first <= now) { auto [f, t, b] = way.begin()->second; way.erase(way.begin()); if (t < static_cast<int>(pc.size())) pc[t]->receive(f, b.data(), b.size(), own(t)); } }
};

static CarState good() { CarState s; s.pos = {10, 20, 30}; s.health = 100; s.time = 5000; s.flags = CarState::Running | CarState::Visible; return s; }

static void wire()
{
    const auto b = pack(3, good()); const auto c = unpackCar(b.data(), b.size());
    CHECK(c && c->first == 3 && c->second.pos.y == 20 && c->second.time == 5000);
    CHECK(!unpackCar(b.data(), b.size() - 1)); auto l = b; l.push_back(0); CHECK(!unpackCar(l.data(), l.size()));
    CarState s = good(); s.pos.x = NAN; CHECK(pack(0, s).empty()); s = good(); s.health = INFINITY; CHECK(pack(0, s).empty()); s = good(); s.kind = 0x21; CHECK(pack(0, s).empty());
    CHECK(pack(8, good()).empty());
    CHECK(pack(CarEvent{0, PickupAsk{104}}).size() && pack(CarEvent{0, PickupAsk{105}}).empty() && pack(CarEvent{0, Shot{1, 0x24}}).empty() && pack(CarEvent{0, ObjectGone{1500}}).empty());
    CHECK(pack(CarEvent{0, SpecialHit{8, 1, 0, 5}}).empty() && pack(CarEvent{0, SpecialHit{1, 1, 0, -5}}).empty());
    // Every kind there and back.
    const std::vector<Event> all{Shot{7, 2}, ShotChange{7, 2}, ShotEnd{7}, SpecialHit{1, 1, 0, 5}, Died{2, {}, 9, {}}, Drain{3}, PickupAsk{4}, PickupTaken{4, 1}, PickupNo{4}, PickupBack{4}, FullHealth{1, 2, 3, 4}, ObjectGone{9}, WorldAsk{}, WorldPickups{}, WorldObjects{}, RespawnAsk{}, Respawn{1}, RelicAsk{2}, Relic{2, 1, 50, 6}, RelicDrop{1}, Say{"GG \xC3\xA4"}, GarageAsk{}, Garage{{0x20, 0x40, 0x60, 0x80, 0xA0, 0xC0, 0xE0, 0x1E0}, 0xC0}, Loaded{}, Go{77}, Tally{}, TallyLeft{}, Over{1, 2}};
    CHECK(all.size() == std::variant_size_v<Event>);
    for (const auto &e : all) { const auto p = pack(CarEvent{1, e}); const auto u = unpackEvent(p.data(), p.size()); CHECK(p.size() && u && u->event.index() == e.index() && pack(*u) == p); for (size_t n = 0; n < p.size(); ++n) CHECK(!unpackEvent(p.data(), n)); }
}

static void texts()
{
    for (const char *s : {"gg", "K\xC3\xA4se", "\xF0\x9F\x94\xA5 hot", "%s%n {\"a\":1} <b>"}) CHECK(sayable(s));
    for (const char *s : {"", "  ", "a\nb", "a\x1b[31m", "\xC3", "\xC0\x80", "\xED\xA0\x80", "\xF5\x80\x80\x80", "a\xE2\x80\xAE" "b", "a\xE2\x80\x8B", "e\xCC\x81"}) CHECK(!sayable(s));
    CHECK(sayable(std::string(160, 'a')) && !sayable(std::string(161, 'a')) && pack(CarEvent{0, Say{std::string(500, 'a')}}).empty() && pack(CarEvent{0, Say{"a\nb"}}).empty());
}

static void junk() // random and slightly broken packets: nothing may crash, nothing impossible may come through
{
    Session s(1, [](int, const uint8_t *, size_t) {}); for (int k = 0; k < 8; ++k) s.setPlayer(k, true, 1000); s.setHost(0, 1000);
    std::vector<std::vector<uint8_t>> seeds; auto a = pack(0, good()); a.insert(a.begin(), 1); seeds.push_back(a);
    for (uint32_t n = 1; n < 40; ++n) { auto e = pack(CarEvent{0, PickupTaken{static_cast<uint8_t>(n), 1}}); std::vector<uint8_t> p{2, static_cast<uint8_t>(n), 0, 0, 0, static_cast<uint8_t>(e.size()), 0}; p.insert(p.end(), e.begin(), e.end()); seeds.push_back(p); }
    seeds.push_back({3, 1, 0, 0, 0}); seeds.push_back(std::vector<uint8_t>(17, 5)); size_t through = 0;
    for (int i = 0; i < 2000000; ++i)
    {
        std::vector<uint8_t> p;
        if (r(3)) { p = seeds[r(static_cast<unsigned>(seeds.size()))]; for (unsigned k = r(5); k--;) p[r(static_cast<unsigned>(p.size()))] = static_cast<uint8_t>(rnd()); if (!r(6)) p.resize(r(static_cast<unsigned>(p.size() + 9))); }
        else { p.resize(r(1400)); for (auto &x : p) x = static_cast<uint8_t>(rnd()); if (p.size()) p[0] = static_cast<uint8_t>(r(7)); }
        // Exactly sized on the heap, so that reading one byte too many is seen.
        s.receive(static_cast<int>(r(9)), p.data(), p.size(), 2000 + static_cast<unsigned>(i) / 1000);
        if (i % 500 == 0) for (const auto &in : s.poll(2000 + static_cast<unsigned>(i) / 1000))
        {
            ++through;
            if (const auto *c = std::get_if<0>(&in.what)) { CHECK(c->first == in.from && std::isfinite(c->second.pos.x) && c->second.weapon < kWeapons); }
            else { const auto &e = std::get<1>(in.what); CHECK(e.car == in.from && !(fromHostOnly(e.event) && in.from != 0)); if (const auto *t = std::get_if<PickupTaken>(&e.event)) CHECK(t->pickup < kPickups && t->car < kCars); }
        }
    }
    std::printf("junk: %zu messages came through, %llu dropped\n", through, static_cast<unsigned long long>(s.counters().dropped)); CHECK(through > 0 && s.counters().dropped > 100000);
}

static void badLine() // 8 players, 20 % lost, 60-140 ms late: every event once, in order; the clocks agree
{
    Net n(8, 20, 60, 80); std::vector<std::map<int, int>> got(8); int cars = 0;
    for (int t = 0; t < 20000; t += 16)
    {
        for (int i = 0; i < 8; ++i)
        {
            Session &s = *n.pc[i]; const uint64_t now = n.own(i);
            if (t < 10000 && t % 64 == 0) CHECK(s.event({static_cast<uint8_t>(i), ObjectGone{static_cast<uint16_t>(t / 64)}}, now));
            CarState c = good(); c.time = s.clock(now); if (s.clockKnown()) s.car(static_cast<uint8_t>(i), c, now);
            for (const auto &in : s.poll(now)) if (const auto *e = std::get_if<1>(&in.what)) { CHECK(std::get<ObjectGone>(e->event).object == got[i][in.from]); ++got[i][in.from]; } else ++cars;
        }
        n.run(16);
    }
    int off = 0; for (int i = 0; i < 8; ++i) { for (int k = 0; k < 8; ++k) if (k != i) CHECK(got[i][k] == 157); off = std::max(off, std::abs(static_cast<int>(n.pc[i]->clock(n.own(i)) - n.pc[0]->clock(n.own(0))))); }
    std::printf("bad line: all events in order, clocks within %d ms, %d car states (%.1f a second each way)\n", off, cars, cars / 20.0 / 56); CHECK(off <= 45 && cars / 20.0 / 56 > 3);
}

static void rights()
{
    Net n(4, 0, 10, 0); const auto say = [&](int i, CarEvent e) { return n.pc[i]->event(e, n.own(i)); };
    CHECK(!say(1, {2, ObjectGone{1}}) && !say(1, {1, PickupTaken{1, 1}}) && say(0, {0, PickupTaken{1, 1}}));
    for (int i = 0; i < 4; ++i) n.pc[i]->setBots(1 << 6);
    CHECK(say(0, {6, Died{1}}) && !say(1, {6, Died{1}}));
    for (int i = 0; i < 4; ++i) n.pc[i]->setHost(1, n.own(i)); // the host left: player 1 takes over
    CHECK(say(1, {6, Died{0}}) && say(1, {1, PickupBack{3}}) && !say(0, {0, PickupBack{3}}));
}

// A whole match's referee on eight PCs: cars, pickups, relics. What happens when the host is gone?
struct Match
{
    Net n; std::vector<Pickups> pick; std::vector<Relics> rel; std::vector<uint32_t> term; std::vector<bool> dead; int taken = 0;
    static PickupRules pr() { PickupRules p; for (int i = 0; i < 60; ++i) p.kinds.push_back(static_cast<uint8_t>(i % 10)); p.min.fill(10), p.max.fill(20), p.min[17] = p.max[17] = 70; return p; }
    static RelicRules rr() { RelicRules q; q.in.fill(true); for (int i = 0; i < 100; ++i) q.spots.push_back({i * 50.0f, 0, 0}); return q; }
    Match(unsigned loss, unsigned delay, unsigned jitter) : n(8, loss, delay, jitter), term(8), dead(8)
    {
        for (uint32_t i = 0; i < 8; ++i) { pick.emplace_back(pr(), i + 1), rel.emplace_back(rr(), i + 1); n.pc[i]->setOrder({0, 1, 2, 3, 4, 5, 6, 7}); }
        run(1500);
    }
    void all(int i, const Event &e) { CHECK(n.pc[i]->event({static_cast<uint8_t>(i), e}, n.own(i))); }
    void run(uint64_t ms, const std::function<bool()> &until = [] { return false; })
    {
        for (uint64_t t = 0; t < ms && !until(); t += 10)
        {
            for (int i = 0; i < 8; ++i) if (!dead[i])
            {
                Session &s = *n.pc[i]; const uint64_t now = n.own(i);
                for (const auto &in : s.poll(now)) if (const auto *c = std::get_if<1>(&in.what))
                {
                    const Event &e = c->event;
                    if (const auto *a = std::get_if<PickupAsk>(&e); a && s.isHost()) { const Event x = pick[i].ask(a->pickup, static_cast<int8_t>(in.from)); if (std::holds_alternative<PickupTaken>(x)) all(i, x), ++taken; else s.event({static_cast<uint8_t>(i), x}, now, in.from); }
                    else if (const auto *q = std::get_if<RelicAsk>(&e); q && s.isHost()) { const Relic x = rel[i].ask(q->relic, static_cast<int8_t>(in.from), now); if (x.car == in.from) all(i, x); else s.event({static_cast<uint8_t>(i), x}, now, in.from); }
                    else if (const auto *x = std::get_if<Relic>(&e)) rel[i].apply(*x, now); else pick[i].apply(e);
                }
                if (s.isHost() && s.term() != term[i]) { if (s.term() == 1) { for (const auto &e : pick[i].start()) all(i, e); for (const auto &e : rel[i].start(now)) all(i, e); } else { for (const auto &e : pick[i].world()) all(i, e); for (const auto &e : rel[i].world()) all(i, e); } }
                term[i] = s.term();
                for (const auto &e : pick[i].step(now, s.isHost(), 8)) all(i, e);
                for (const auto &e : rel[i].step(now, s.isHost())) all(i, e);
                if (r(60) == 0) s.event({static_cast<uint8_t>(i), PickupAsk{static_cast<uint8_t>(r(60))}}, now, s.host());
                if (r(400) == 0) s.event({static_cast<uint8_t>(i), RelicAsk{static_cast<uint8_t>(r(12))}}, now, s.host());
                CarState c = good(); c.time = s.clock(now); if (s.clockKnown()) s.car(static_cast<uint8_t>(i), c, now);
            }
            n.run(10);
        }
    }
    bool agree(int host) const { for (int i = 0; i < 8; ++i) if (!dead[i] && n.pc[i]->host() != host) return false; return true; }
    int differ() const { int first = -1, d = 0; for (int i = 0; i < 8; ++i) if (!dead[i]) { if (first < 0) { first = i; continue; } for (int k = 0; k < 60; ++k) d += pick[i].there(k) != pick[first].there(k) || pick[i].kind(k) != pick[first].kind(k); for (int k = 0; k < 12; ++k) d += rel[i].carrier(k) != rel[first].carrier(k); } return d; }
    // Packets on their way make books differ for a moment; do they come together again?
    bool together(uint64_t ms = 3000) { bool ok = false; run(ms, [&] { return ok = differ() == 0; }); return ok; }
    void die(int i) { dead[i] = true; const auto old = n.cut; n.cut = [old, i](int a, int b) { return a == i || b == i || old(a, b); }; }
};
static void migration()
{
    uint64_t worst = 0, sum = 0; int runs = 0;
    for (const auto &[loss, delay, jitter] : {std::tuple{0u, 20u, 5u}, {5u, 60u, 40u}, {20u, 80u, 60u}}) for (int k = 0; k < 6; ++k)
    {
        Match m(loss, delay, jitter); CHECK(m.agree(0)); m.run(3000 + r(500)); m.die(0); const uint64_t t = m.n.now; m.run(6000, [&] { return m.agree(1); }); CHECK(m.agree(1));
        worst = std::max(worst, m.n.now - t), sum += m.n.now - t, ++runs; CHECK(m.together()); const int had = m.taken; m.run(3000); CHECK(m.taken > had && m.agree(1) && m.together(5000));
    }
    std::printf("host gone: a new one after %.1f s on average, %.1f s at most (up to 20 %% lost, 140 ms late)\n", sum / 1000.0 / runs, worst / 1000.0); CHECK(worst <= 1800);
    { Match m(5, 60, 40); m.run(2000); for (int i = 1; i < 8; ++i) m.n.pc[i]->setPlayer(0, false, m.n.own(i)); m.dead[0] = true; m.run(10); CHECK(m.agree(1)); std::printf("host leaves properly: at once\n"); }
    { Match m(5, 60, 40); m.run(2000); m.die(0), m.die(1); const uint64_t t = m.n.now; m.run(8000, [&] { return m.agree(2); }); CHECK(m.agree(2) && m.together()); std::printf("two gone together: %.1f s\n", (m.n.now - t) / 1000.0); }
    // These must change nothing: one player's line to the host, a short break of the host's.
    { Match m(5, 60, 40); m.run(2000); m.n.cut = [](int a, int b) { return a + b == 5 && a * b == 0; }; m.run(6000); CHECK(m.agree(0) && m.n.pc[5]->term() == 1); m.n.cut = [](int, int) { return false; }; CHECK((m.run(1000), m.together())); }
    { Match m(5, 60, 40); m.run(2000); m.n.cut = [](int a, int b) { return a == 0 || b == 0; }; m.run(700); m.n.cut = [](int, int) { return false; }; m.run(3000); CHECK(m.agree(0) && m.n.pc[3]->term() == 1); }
    // One player loses everybody: he does not make himself host, the others do not care.
    { Match m(5, 60, 40); m.run(2000); m.n.cut = [](int a, int b) { return a == 4 || b == 4; }; m.run(5000); CHECK(m.agree(0) && m.n.pc[4]->alone(m.n.own(4)) > 4000 && m.n.pc[3]->alone(m.n.own(3)) == 0); m.n.cut = [](int, int) { return false; }; m.run(1500); CHECK(m.together() && m.n.pc[4]->alone(m.n.own(4)) == 0); }
    // The link's thread stamps packets a little later than the game reads its clock. Two players, no third to ask.
    { Session a(0, [](int, const uint8_t *, size_t) {}), b(1, [](int, const uint8_t *, size_t) {}); a.setPlayer(1, true, 1000), b.setPlayer(0, true, 1000), a.setHost(0, 1000), b.setHost(0, 1000); std::vector<uint8_t> w{6, 1, 0, 1, 0, 0, 0};
      for (uint64_t x = 1000; x < 5000; x += 5) { if (x % 200 == 0) b.receive(0, w.data(), w.size(), x + 4); b.poll(x); CHECK(b.host() == 0 && b.alone(x) == 0); } for (uint64_t x = 5000; x < 6100; x += 5) b.poll(x); CHECK(b.isHost()); }
    // The host is away for 5 s and comes back: an ordinary player, with the right books.
    { Match m(5, 60, 40); m.run(2000); m.n.cut = [](int a, int b) { return a == 0 || b == 0; }; m.run(5000); CHECK(m.n.pc[0]->host() == 0 && m.n.pc[7]->host() == 1); m.n.cut = [](int, int) { return false; }; m.run(1500); CHECK(m.agree(1)); const bool ok = m.together(4000); std::printf("host comes back after 5 s: %s, %d entries differ\n", ok ? "all books agree" : "BOOKS DIFFER", m.differ()); CHECK(ok); }
    // The net falls in two halves for 6 s, both go on, then they meet.
    { Match m(5, 60, 40); m.run(2000); m.n.cut = [](int a, int b) { return a / 4 != b / 4; }; m.run(6000); CHECK(m.n.pc[2]->host() == 0 && m.n.pc[6]->host() == 4); m.n.cut = [](int, int) { return false; }; m.run(2500); int h = m.n.pc[0]->host(); CHECK(m.agree(h)); const bool ok = m.together(6000); std::printf("two halves for 6 s: one host again, %d entries differ\n", m.differ()); CHECK(ok); }
}

// A drives as one does in a fight: straights, hard turns, turbo, braking, crashes. B's copy gets A's records and drives with the
// same speed and steering. Different ways, drawing speeds and lines.
struct Seen { double average = 0, most = 0, slip = 0; };
static Seen chase(Ghost::Way way, uint32_t every, unsigned fps, unsigned delay, unsigned loss)
{
    std::mt19937 wheel(11); const unsigned before = rnd(); rnd.seed(5);
    Net n(2, loss, delay, delay / 2); for (auto &p : n.pc) (void)p; n.pc.clear();
    for (int i = 0; i < 2; ++i) n.pc.push_back(std::make_unique<Session>(i, [&n, i](int to, const uint8_t *b, size_t s) { if (r(100) >= n.loss) n.way.emplace(n.now + n.delay + r(n.jitter + 1), std::tuple{i, to, std::vector<uint8_t>(b, b + s)}); }, Session::Rates{every, 100}));
    for (int i = 0; i < 2; ++i) n.pc[i]->setPlayer(1 - i, true, n.own(i)), n.pc[i]->setHost(0, n.own(i));
    for (int t = 0; t < 3000; t += 10) { n.pc[0]->poll(n.own(0)), n.pc[1]->poll(n.own(1)), n.run(10); }
    Ghost g(way); Vec a{}, b{}; double ha = 0, hb = 0, v = 0, turn = 0, wantV = 2.4, wantT = 0, owed = 0, shown = 0; int left = 0, steps = 0, count = 0; Seen s; std::vector<double> slips; const uint64_t start = n.now;
    while (n.now - start < 120000)
    {
        shown += 1000.0 / fps; const uint64_t dt = start + static_cast<uint64_t>(shown) - n.now; n.run(dt); owed += static_cast<double>(dt) * 0.06;
        for (; owed >= 1; owed -= 1, ++steps)
        {
            if (--left < 0) { left = 20 + static_cast<int>(wheel() % 70); const unsigned k = wheel() % 10; wantT = k < 4 ? 0 : (k % 2 ? 1 : -1) * (0.015 + 0.001 * (wheel() % 35)); wantV = k == 9 ? -1.2 : k == 8 ? 4.2 : 1.6 + 0.1 * (wheel() % 12); if (wheel() % 14 == 0) v *= -0.3, ha += wheel() % 2 ? 0.6 : -0.6; }
            turn += (wantT - turn) * 0.2, v += std::clamp(wantV - v, -0.09, 0.05), ha += turn; const Vec last = a; a.x += static_cast<float>(v * std::cos(ha)), a.y += static_cast<float>(v * std::sin(ha));
            CarState c = good(); c.pos = a, c.speed = static_cast<float>(v), c.heading = static_cast<float>(std::remainder(ha, 6.2831853)), c.turn = static_cast<float>(turn), c.moveX = a.x - last.x, c.moveY = a.y - last.y, c.time = n.pc[0]->clock(n.own(0));
            n.pc[0]->car(0, c, n.own(0)); n.pc[0]->poll(n.own(0));
            for (const auto &in : n.pc[1]->poll(n.own(1))) if (const auto *x = std::get_if<0>(&in.what)) { if (g.record(x->second, n.pc[1]->clock(n.own(1)), b, static_cast<float>(hb))) b = g.place(); hb = g.heading(); }
            if (!g.known()) continue;
            hb += g.last().turn; const Vec moved{static_cast<float>(g.speed() * std::cos(hb)), static_cast<float>(g.speed() * std::sin(hb)), 0}; b.x += moved.x, b.y += moved.y; const Vec to = g.step(b, moved); slips.push_back(std::hypot(to.x - b.x, to.y - b.y)); b = to, hb += g.turnBy();
            if (steps > 120) { const double d = std::hypot(a.x - b.x, a.y - b.y); s.most = std::max(s.most, d), s.average += d, ++count; }
        }
    }
    std::sort(slips.begin(), slips.end()); s.average /= count, s.slip = slips[slips.size() * 99 / 100]; rnd.seed(before); return s;
}
static void chases()
{
    const auto show = [](const char *what, const Seen &s) { std::printf("  %-26s off by %4.1f on average, %5.1f at most; pulled %.1f a step at most (99 %%)\n", what, s.average, s.most, s.slip); return s; };
    for (const auto &[delay, loss] : {std::pair{30u, 0u}, {70u, 2u}, {130u, 5u}})
    {
        std::printf("other cars, %u-%u ms one way, %u %% lost\n", delay, delay * 3 / 2, loss);
        const Seen tmbo = show("as TMBO", chase(Ghost::Way::Classic, 200, 60, delay, loss)), often = show("TMBO's way, 20 a second", chase(Ghost::Way::Classic, 50, 60, delay, loss)), ours = show("smooth, 20 a second", chase(Ghost::Way::Smooth, 50, 60, delay, loss));
        CHECK(ours.average < tmbo.average * 0.75 && ours.most < tmbo.most && ours.slip < tmbo.slip && often.most < tmbo.most);
        for (const unsigned fps : {30u, 144u, 360u}) { const Seen x = chase(Ghost::Way::Smooth, 50, fps, delay, loss); CHECK(x.average < ours.average * 1.5 + 1); }
    }
}

static void ghostRules()
{
    Ghost g(Ghost::Way::Classic); CarState s = good(); s.flags = CarState::Running; s.speed = 0; CHECK(g.record(s, 5000, {0, 0, 0}, 0) && g.place().x == 10); // the first one: at once
    s.time = 5200, s.pos.x = 1000; CHECK(!g.record(s, 5200, {10, 20, 30}, 0)); Vec c{10, 20, 30}; int k = 0; while (k < 50 && !g.jumped()) c = g.step(c, {}), ++k; CHECK(k == 13 && c.x == 1000); // far away for 13/60 s
    s.time = 5100; g.record(s, 5300, c, 0); CHECK(g.last().time == 5200); // older than what we have
    CHECK(!g.stale(8200) && g.stale(8201));
}

int main()
{
    wire(), texts(), junk(), badLine(), rights(), migration(), ghostRules(), chases();
    std::printf(bad ? "%d FAILED\n" : "all well\n", bad); return bad ? 1 : 0;
}
