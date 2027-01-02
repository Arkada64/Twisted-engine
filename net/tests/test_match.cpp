// Whole matches without the game: several PCs, each with a made-up game of its own, over a bad connection. Ends with 0 when all is well.
//   test_match [folder with the maps]     with it also the real map files
#include "../match.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>

using namespace tw::net;
static int bad = 0;
#define CHECK(x) do { if (!(x)) std::printf("FAIL %d: %s\n", __LINE__, #x), ++bad; } while (0)
static std::mt19937 rnd(5); // or the second argument
static unsigned r(unsigned n) { return static_cast<unsigned>(rnd() % n); }

struct Toy : Game // cars that drive where they look; no walls, no weapons that fly
{
    struct C { bool in = false; Vec at; float heading = 0, speed = 0, turn = 0, health = 100; bool dead = false; int relic = -1, blown = 0, fresh = 0, fired = 0, volleys = 0, added = 0, removed = 0, jumps = 0; uint16_t kind = 0; Owner own = Owner::Nobody; std::vector<int> got; };
    std::array<C, kCars> c; std::array<int, kPickups> shown; std::vector<int> objects; int changes = 0, drawn = 0;
    Toy() { shown.fill(-2); }
    bool start(const std::array<Car, kCars> &, int, const std::string &, const std::string &) override { return true; }
    void end() override {}
    bool held = false; void hold(bool on) override { held = on; }
    void load(const std::array<Car, kCars> &k) { for (int i = 0; i < kCars; ++i) c[i].in = true, c[i].kind = k[i].kind, c[i].own = k[i].owner; }
    void add(int i, uint16_t k, Owner o) override { CHECK(!c[i].in && c[i].kind == k); const int n = c[i].added + 1, m = c[i].removed; c[i] = C(); c[i].in = true, c[i].kind = k, c[i].own = o, c[i].added = n, c[i].removed = m; }
    void remove(int i) override { CHECK(c[i].in); c[i].in = false, ++c[i].removed; }
    void owner(int i, Owner o) override { CHECK(c[i].in); c[i].own = o; }
    CarState read(int i) override { CHECK(c[i].in); CarState s; s.pos = c[i].at, s.speed = c[i].speed, s.heading = c[i].heading, s.turn = c[i].turn, s.health = c[i].health, s.flags = CarState::Visible; return s; }
    Vec place(int i) override { return c[i].at; }
    float heading(int i) override { return c[i].heading; }
    void show(int i, const CarState &s) override { CHECK(c[i].in); c[i].health = s.health, c[i].turn = s.turn; }
    void steer(int i, float h, float s) override { c[i].heading = h, c[i].speed = s; }
    void move(int i, Vec to, float by) override { CHECK(c[i].in); c[i].at = to, c[i].heading += by; }
    void jump(int i, Vec to, float h) override { c[i].at = to, c[i].heading = h, ++c[i].jumps; }
    void fresh(int i, Vec to, float h) override { CHECK(c[i].in); c[i].at = to, c[i].heading = h, c[i].speed = 0, c[i].health = 100, c[i].dead = false, ++c[i].fresh; }
    void blowUp(int i) override { c[i].dead = true, ++c[i].blown; }
    void hurt(int i, int, float d) override { c[i].health -= d; }
    void heal(int i, float d) override { c[i].health = std::min(100.0f, c[i].health + d); }
    void fire(int i, const Shot &, bool v) override { ++c[i].fired, c[i].volleys += v; }
    void change(int, const ShotChange &) override { ++changes; }
    void pickup(int p, bool there, int kind) override { shown[p] = there ? kind : -1; }
    void give(int i, int kind) override { c[i].got.push_back(kind); }
    void relic(int i, int x) override { CHECK(c[i].in); c[i].relic = x; }
    void relicAt(int, int, Vec, float) override { ++drawn; }
    void breakObject(int o) override { objects.push_back(o); }
    void drive() { if (!held) for (C &x : c) if (x.in && !x.dead) x.heading += x.turn, x.at.x += std::sin(x.heading) * x.speed, x.at.y += std::cos(x.heading) * x.speed; }
};

static MapData land() // a made-up map
{
    MapData m;
    for (int i = 0; i < 40; ++i) m.pickups.kinds.push_back(static_cast<uint8_t>(i % 10)), m.pickupAt.push_back({static_cast<float>(i) * 50, 0, 0});
    m.pickups.min.fill(20), m.pickups.max.fill(30);
    for (int i = 0; i < 20; ++i) m.points.push_back({{static_cast<float>(i) * 400, 1000, 0}, {static_cast<uint16_t>((i + 1) % 20)}});
    for (uint16_t i = 0; i < 12; ++i) m.starts.push_back(i);
    for (int i = 0; i < 100; ++i) m.relicSpots.push_back({static_cast<float>(i) * 300, 5000, 0});
    return m;
}

struct World
{
    struct Pc { std::unique_ptr<Session> s; Toy game; std::unique_ptr<Match> m; std::vector<Session::Input> early; };
    std::map<int, std::unique_ptr<Pc>> pc; std::vector<int> people; uint64_t now = 100000; unsigned loss, delay, jitter; bool bots; uint32_t seed = 77; ScoreRules rules;
    std::multimap<uint64_t, std::tuple<int, int, std::vector<uint8_t>>> way; std::function<bool(int, int)> cut = [](int, int) { return false; };
    World(std::vector<int> in, bool b, unsigned l, unsigned d, unsigned j, ScoreRules sr = {}, std::vector<int> slow = {}) : people(std::move(in)), loss(l), delay(d), jitter(j), bots(b), rules(sr)
    {
        for (const int i : people) connect(i);
        run(1500); // the clock
        for (const int i : people) if (std::find(slow.begin(), slow.end(), i) == slow.end()) begin(i, false);
    }
    uint64_t own(int i) const { return now + 1000000ull * static_cast<unsigned>(i + 1); }
    void connect(int i)
    {
        auto p = std::make_unique<Pc>();
        p->s = std::make_unique<Session>(i, [this, i](int to, const uint8_t *b, size_t n) { if (r(100) >= loss && !cut(i, to)) way.emplace(now + delay + r(jitter + 1), std::tuple{i, to, std::vector<uint8_t>(b, b + n)}); });
        pc[i] = std::move(p);
        for (auto &[k, q] : pc) q->s->setOrder(people);
        for (const int k : people) { pc[i]->s->setPlayer(k, true, own(i)); if (pc.count(k)) pc[k]->s->setPlayer(i, true, own(k)); }
        pc[i]->s->setHost(people[0], own(i));
        pc[i]->s->setBots(Match::botSlots(people, garage()));
    }
    uint8_t garage() const { return bots ? 0xC0 : 0; }
    void begin(int i, bool late)
    {
        Pc &p = *pc[i]; Match::Start s; s.self = i, s.seed = seed, s.late = late, s.botCars = garage(), s.rules = rules;
        for (int k = 0; k < kCars; ++k) s.cars[k] = {static_cast<uint16_t>(0x20 * (k + 1)), k == i ? Owner::Mine : Match::botSlots(people, garage()) >> k & 1 ? (p.s->isHost() ? Owner::MyBot : Owner::HostBot) : std::find(people.begin(), people.end(), k) != people.end() ? Owner::Other : Owner::Nobody};
        p.game.load(s.cars); p.m = std::make_unique<Match>(*p.s, p.game, land(), s, people, own(i));
        for (const auto &e : p.early) p.m->take(e, own(i));
        p.early.clear();
    }
    void leave(int i, bool told) { pc.erase(i); if (told) lobby(i); }
    void lobby(int i) { std::erase(people, i); for (auto &[k, q] : pc) q->s->setPlayer(i, false, own(k)), q->s->setOrder(people); } // the lobby has noticed it
    std::function<void()> each = [] {};
    void run(uint64_t ms)
    {
        for (const uint64_t end = now + ms; now < end; ++now)
        {
            while (!way.empty() && way.begin()->first <= now) { auto [f, t, b] = way.begin()->second; way.erase(way.begin()); if (pc.count(t)) pc[t]->s->receive(f, b.data(), b.size(), own(t)); }
            if (now % 5 == 0) for (auto &[i, p] : pc) for (const auto &e : p->s->poll(own(i))) if (p->m) p->m->take(e, own(i)); else p->early.push_back(e);
            if (now * 60 / 1000 != (now - 1) * 60 / 1000)
            {
                for (auto &[i, p] : pc) if (p->m) { p->m->players(people, own(i)); p->m->before(own(i)); p->game.drive(); p->m->after(own(i)); }
                each();
            }
        }
    }
    Toy &g(int i) { return pc[i]->game; }
    Match &m(int i) { return *pc[i]->m; }
    // The same everywhere: pickups, who is in, who is dead, the score.
    void agree(int line)
    {
        // Something may just be on its way: then a moment later.
        for (int k = 0; k < 5 && std::any_of(pc.begin(), pc.end(), [&](auto &p) { return p.second->game.shown != pc.begin()->second->game.shown; }); ++k) run(300);
        const Toy &a = pc.begin()->second->game; Match &x = *pc.begin()->second->m;
        for (auto &[i, p] : pc)
        {
            if (p->game.shown != a.shown) std::printf("FAIL %d: pickups differ on %d\n", line, i), ++bad;
            for (int k = 0; k < kCars; ++k)
            {
                if (p->game.c[k].in != a.c[k].in || p->game.c[k].relic != a.c[k].relic || p->game.c[k].dead != a.c[k].dead) std::printf("FAIL %d: car %d on %d: in %d/%d relic %d/%d dead %d/%d\n", line, k, i, p->game.c[k].in, a.c[k].in, p->game.c[k].relic, a.c[k].relic, p->game.c[k].dead, a.c[k].dead), ++bad;
                if (p->m->score(k).kills != x.score(k).kills || p->m->score(k).deaths != x.score(k).deaths) std::printf("FAIL %d: score of %d on %d: %d %d, %d %d\n", line, k, i, p->m->score(k).kills, p->m->score(k).deaths, x.score(k).kills, x.score(k).deaths), ++bad;
            }
        }
    }
    float off(int car) { float most = 0; const int o = pc.count(car) ? car : people[0]; for (auto &[i, p] : pc) if (p->game.c[car].in) { const Vec a = p->game.c[car].at, b = pc[o]->game.c[car].at; most = std::max(most, std::hypot(a.x - b.x, a.y - b.y)); } return most; }
};
#define AGREE(w) (w).agree(__LINE__)

static void eight(unsigned loss, unsigned delay, unsigned jitter)
{
    World w({0, 1, 2, 3, 4, 5, 6, 7}, true, loss, delay, jitter);
    w.run(500);
    for (int i = 0; i < 8; ++i) { CHECK(w.g(i).c[i].fresh == 1); for (int k = 0; k < i; ++k) CHECK(std::hypot(w.g(0).c[i].at.x - w.g(0).c[k].at.x, w.g(0).c[i].at.y - w.g(0).c[k].at.y) > 100); }
    for (int i = 0; i < 8; ++i) w.g(i).c[i].speed = 3, w.g(i).c[i].turn = 0.01f * static_cast<float>(i % 3);
    w.run(4000);
    // Where the others show a car: behind by no more than the way made during the delay, and a little.
    for (int i = 0; i < 8; ++i) CHECK(w.off(i) < 3 * 60 * static_cast<float>(delay + jitter + 120) / 1000 + 20);
    // Everybody on the same pickup at once: one gets it.
    for (int i = 0; i < 8; ++i) w.g(i).c[i].speed = 0, w.g(i).c[i].turn = 0, w.g(i).c[i].at = {100, 0, 0};
    w.run(2000); for (int i = 0; i < 8; ++i) CHECK(!w.m(i).touch(i, 2, w.own(i)));
    w.run(3000); int got = 0; for (int i = 0; i < 8; ++i) { got += static_cast<int>(w.g(i).c[i].got.size()); for (int k = 0; k < 8; ++k) CHECK(k == i || w.g(i).c[k].got.empty()); } CHECK(got == 1); CHECK(w.g(3).shown[2] == -1); AGREE(w);
    // Nobody takes from far away, and nobody for another one.
    w.g(4).c[4].at = {9000, 9000, 0}; w.run(1500); w.m(4).touch(4, 5, w.own(4)); w.m(4).touch(3, 6, w.own(4)); w.run(1500); CHECK(w.g(4).shown[5] >= 0 && w.g(4).shown[6] >= 0);
    // A shot: everybody else flies it, the victim decides.
    Shot s; s.weapon = 2, s.target = 3, s.from = {1, 2, 3}; CHECK(w.m(1).shot(1, s, w.own(1)) && !w.m(2).shot(1, s, w.own(2))); Shot mg; CHECK(w.m(2).shot(1, mg, w.own(2)));
    w.run(1500); for (int i = 0; i < 8; ++i) CHECK(w.g(i).c[1].fired == (i != 1) && w.g(i).c[1].volleys == (i != 1));
    float d = 30; CHECK(!w.m(1).damage(3, 1, d, Cause::Ordinary, w.own(1)) && !w.m(5).damage(3, 1, d, Cause::Ordinary, w.own(5)) && w.m(3).damage(3, 1, d, Cause::Ordinary, w.own(3)));
    // Car 4 is a Crazy 8 (kind 0xA0): its shock is its PC's to decide. Car 1 cannot do that.
    w.g(4).c[4].at = {}; d = 16; CHECK(!w.m(4).damage(6, 4, d, Cause::Shock, w.own(4)) && !w.m(6).damage(6, 4, d, Cause::Shock, w.own(6)) && !w.m(1).damage(6, 1, d, Cause::Shock, w.own(1))); w.run(1500);
    CHECK(w.g(6).c[6].health == 84 && w.g(0).c[6].health == 84);
    // Three dies; the others may not decide that.
    CHECK(!w.m(5).death(3, w.own(5))); w.g(3).c[3].health = 0; CHECK(w.m(3).death(3, w.own(3)) && w.m(3).death(3, w.own(3))); w.g(3).c[3].dead = true; w.run(1500);
    for (int i = 0; i < 8; ++i) CHECK(w.g(i).c[3].blown == (i != 3) && w.m(i).score(1).kills == 1 && w.m(i).score(3).deaths == 1 && w.m(i).dead(3)); AGREE(w);
    w.run(4500); CHECK(w.m(3).dead(3)); w.run(5000); for (int i = 0; i < 8; ++i) CHECK(!w.m(i).dead(3) && w.g(i).c[3].fresh == 1 + (i == 3) && w.g(i).c[3].health == 100); AGREE(w); CHECK(w.off(3) < 5);
    // Things on the map break once, on every PC.
    w.m(2).broke(700, w.own(2)); w.m(5).broke(700, w.own(5)); w.run(1500); for (int i = 0; i < 8; ++i) CHECK(w.g(i).objects.size() == (i != 2 && i != 5));
    // Somebody is thrown out: his car vanishes, nothing explodes.
    w.leave(7, true); w.run(1000); for (int i = 0; i < 7; ++i) CHECK(w.g(i).c[7].own == (i == 0 ? Owner::MyBot : Owner::HostBot) && !w.g(i).c[7].blown); AGREE(w); // the host wanted bots: one takes his place
}

static void relics()
{
    World w({0, 1, 2}, false, 5, 30, 20); w.run(3000);
    const auto carry = [&](int i, int most = 100) { for (int k = 0; k < most && w.g(i).c[i].relic < 0; ++k) w.g(i).c[i].at = land().relicSpots[static_cast<size_t>(k)], w.run(700); return w.g(i).c[i].relic; };
    const int a = carry(1); CHECK(a >= 0); w.run(1500); AGREE(w);
    w.g(1).c[1].at = {}; w.run(300); w.m(1).dropRelic(w.own(1)); w.run(1500); CHECK(w.g(0).c[1].relic == -1); AGREE(w);
    // Parasite's life goes to the one who carries it, and only to him.
    const int b = carry(2); CHECK(b >= 0); w.g(2).c[2].health = 50; w.g(2).c[2].at = {}; w.run(300); w.m(1).relicDid(8, 2, 1, 10, w.own(1)); w.run(1000); CHECK(w.g(2).c[2].health == (b == 8 ? 60 : 50));
    // Relic Buster: the victim's PC says it; then none for 45 s.
    w.m(0).relicDid(4, 1, 2, 0, w.own(0)); w.run(1000); CHECK(w.g(2).c[2].relic == b); w.m(2).relicDid(4, 1, 2, 0, w.own(2)); w.run(1500); CHECK(w.g(1).c[2].relic == -1); CHECK(carry(2, 55) == -1); CHECK(carry(2) >= 0); AGREE(w); // 55 * 0.7 s: not yet
    // Dying and leaving let go of it too.
    const int c = carry(0); CHECK(c >= 0); w.run(1000); w.m(0).death(0, w.own(0)); w.g(0).c[0].dead = true; w.run(1500); CHECK(w.g(1).c[0].relic == -1); AGREE(w);
}

static void migration(bool back)
{
    World w({0, 1}, true, 2, 25, 15); w.run(3000);
    const uint8_t bots = Match::botSlots({0, 1}, 0xC0); int bot = 0; while (!(bots >> bot & 1)) ++bot;
    CHECK(w.g(0).c[bot].own == Owner::MyBot && w.g(1).c[bot].own == Owner::HostBot && w.g(1).c[bot].in);
    w.g(0).c[bot].speed = 2, w.g(0).c[bot].health = 63; w.g(0).c[0].at = {500, 0, 0}; w.run(1500); w.m(0).touch(0, 10, w.own(0)); w.run(1000); CHECK(w.g(1).shown[10] == -1 && w.g(1).c[bot].health == 63);
    const auto shown = w.g(1).shown; const Vec was = w.g(1).c[bot].at;
    std::unique_ptr<World::Pc> old; if (back) w.cut = [](int, int) { return true; }; else w.leave(0, false);
    w.run(1800);
    CHECK(w.pc[1]->s->isHost() && w.g(1).c[bot].own == Owner::MyBot && w.g(1).c[bot].in && w.g(1).c[bot].health == 63 && !w.g(1).c[0].in);
    CHECK(std::hypot(w.g(1).c[bot].at.x - was.x, w.g(1).c[bot].at.y - was.y) > 100); // it drove on
    int same = 0; for (int p = 0; p < 40; ++p) same += w.g(1).shown[p] == shown[p]; CHECK(same >= 38);
    w.m(1).death(bot, w.own(1)); w.g(1).c[bot].dead = true; w.run(9000); CHECK(!w.m(1).dead(bot)); // the new host brings it back
    if (!back) { w.lobby(0); w.run(1000); CHECK(Match::botSlots({1}, 0xC0) == bots && Match::botSlots({1, 7}, 0xC0) == 0x40 && !Match::botSlots({0}, 0)); for (int k = 0; k < kCars; ++k) CHECK(w.g(1).c[k].in == (k == 1 || (Match::botSlots({1}, 0xC0) >> k & 1))); return; }
    w.cut = [](int, int) { return false; }; w.run(3000);
    CHECK(w.pc[1]->s->isHost() && !w.pc[0]->s->isHost() && w.g(1).c[0].in && w.g(0).c[bot].own == Owner::HostBot); AGREE(w);
}

static void late()
{
    World w({0, 1, 2}, true, 3, 30, 20); w.run(2000);
    w.g(1).c[1].at = {200, 0, 0}; w.run(1000); w.m(1).touch(1, 4, w.own(1)); w.m(2).broke(9, w.own(2)); w.run(1000);
    w.people.push_back(3); w.connect(3); w.run(1500); w.begin(3, true); w.run(2500);
    CHECK(w.g(3).c[3].fresh == 1 && w.g(3).objects.size() == 1 && w.g(3).shown[4] == -1); for (int i = 0; i < 3; ++i) CHECK(w.g(i).c[3].in && w.g(i).c[3].added == 1 && w.g(3).c[i].in);
    for (auto &[i, p] : w.pc) CHECK(p->game.shown == w.g(0).shown);
    CHECK(w.off(3) < 5);
}

static void liar() // a changed game: what he may not do has no effect
{
    World w({0, 1, 2}, false, 0, 20, 5); w.run(2000); auto &s = *w.pc[1]->s; const uint64_t t = w.own(1);
    for (int k = 0; k < 50; ++k) s.event({1, SpecialHit{2, 1, 0, 1000}}, t), s.event({1, RespawnAsk{}}, t), s.event({1, Drain{1000}}, t);
    s.event({1, PickupTaken{3, 1}}, t); s.event({1, Respawn{2, {0, 0, 0}, {}}}, t); s.event({2, Died{1, {}, 0, {}}}, t);
    w.run(2000); CHECK(w.g(2).c[2].health == 100 && w.g(2).c[2].fresh == 1 && w.g(0).shown[3] >= 0 && !w.m(0).dead(2) && w.g(1).c[1].fresh == 1); AGREE(w);
}

static void chance()
{
    // Everything by chance for a while, then a moment of quiet: all the books agree.
    for (unsigned k = 0; k < 6; ++k)
    {
        World w({0, 1, 2, 3, 4}, false, 8, 40, 60); w.run(1000); int deaths = 0;
        w.each = [&] { for (auto &[i, p] : w.pc) { Toy::C &c = p->game.c[i]; if (c.dead) continue; if (!r(60)) c.speed = static_cast<float>(r(8)) - 2, c.turn = (static_cast<float>(r(9)) - 4) * 0.01f; if (!r(30)) { const int q = static_cast<int>(r(40)); c.at = land().pickupAt[static_cast<size_t>(q)]; w.m(i).touch(i, q, w.own(i)); } if (!r(900)) c.at = land().relicSpots[r(100)]; if (!r(900)) { float d = 20; w.m(i).damage(i, static_cast<int>(r(5)), d, Cause::Ordinary, w.own(i)); w.m(i).death(i, w.own(i)); c.dead = true, ++deaths; } if (!r(200)) w.m(i).broke(static_cast<int>(r(kObjects)), w.own(i)); } };
        w.run(40000); w.each = [] {}; for (auto &[i, p] : w.pc) p->game.c[i].speed = p->game.c[i].turn = 0;
        w.run(14000); AGREE(w); CHECK(deaths > 0); int sum = 0; for (int c = 0; c < 5; ++c) { sum += w.m(0).score(c).deaths; CHECK(w.off(c) < 5); } CHECK(sum == deaths);
    }
}

static void start_() // everybody begins at the same moment, the slowest PC too; but nobody waits for ever
{
    World w({0, 1, 2}, true, 5, 30, 20, {}, {2}); w.run(7000);
    CHECK(w.m(0).held() && w.m(1).held() && w.g(0).held && w.m(0).waiting() == std::vector<int>{2}); float d = 9; CHECK(!w.m(1).damage(1, 0, d, Cause::Ordinary, w.own(1)) && !w.m(1).touch(1, 3, w.own(1)));
    w.g(0).c[0].speed = 4; const Vec at = w.g(0).c[0].at; w.begin(2, false); std::map<int, uint64_t> went; w.each = [&] { for (auto &[i, p] : w.pc) if (!p->m->held() && !went.count(i)) went[i] = w.now; }; w.run(3000);
    CHECK(went.size() == 3); uint64_t a = ~0ull, b = 0; for (auto &[i, t] : went) a = std::min(a, t), b = std::max(b, t); CHECK(b - a <= 50); CHECK(w.g(0).c[0].at.y != at.y || w.g(0).c[0].at.x != at.x); CHECK(!w.g(2).held);
    World x({0, 1, 2}, false, 0, 20, 5, {}, {2}); x.run(58000); CHECK(x.m(0).held()); x.run(5000); CHECK(!x.m(0).held() && !x.m(1).held()); x.begin(2, false); x.run(500); CHECK(!x.m(2).held() && x.m(2).elapsed(x.own(2)) > 2000); // he was too slow: straight in
    World y({0, 1, 2}, false, 0, 20, 5, {}, {2}); y.run(3000); y.leave(0, false); y.run(3000); CHECK(y.m(1).held()); y.begin(2, false); y.lobby(0); y.run(4000); CHECK(!y.m(1).held() && !y.m(2).held()); // the host goes while all wait
}

static void scoring()
{
    const auto make = [](Scoring k) { ScoreRules r; r.scoring = k; Scores s(r); s.died(1, 0), s.died(1, 0), s.died(2, 0), s.died(0, 1), s.died(0, 0), s.died(0, -1); s.hurt(1, 0, 50), s.hurt(0, 1, 20.5f); return s; };
    // 0: three kills, one death by another and two of his own fault
    CHECK(make(Scoring::Kills).of(0).points == 1 && make(Scoring::NetKills).of(0).points == -2 && make(Scoring::Damage).of(0).points == 50 && make(Scoring::NetDamage).of(0).points == 30 && make(Scoring::Carnage).of(0).points == 80);
    const Score z = make(Scoring::Kills).of(0); CHECK(z.kills == 3 && z.deaths == 3 && z.suicides == 2); CHECK(make(Scoring::Kills).ranking(7) == (std::vector<int>{0, 1, 2}));
    { // The limits and points of Twisted Metal (2012): a kill by the killer's share, an assist by the helper's.
        const auto g = [](float killer, float other, float third = 0) { return grades({0, killer, other, third}, 0, 1); };
        CHECK(g(100, 0)[1] == SuperKill && g(99.6f, 0.4f)[1] == SuperKill && g(99, 1)[1] == StrongKill && g(75, 25)[1] == StrongKill && g(74, 26)[1] == Kill && g(50, 50)[1] == Kill && g(49, 51)[1] == SoftKill && g(20, 80)[1] == SoftKill && g(19, 81)[1] == PoachKill && g(0, 100)[1] == PoachKill);
        CHECK(g(25, 75)[2] == StrongAssist && g(50, 50)[2] == Assist && g(70, 30)[2] == SoftAssist && g(81, 19)[2] == None && g(40, 30, 30)[3] == SoftAssist && g(5, 5)[0] == None);
        for (const uint8_t x : grades({0, 50, 50}, 0, -1)) CHECK(x == None); for (const uint8_t x : grades({0, 50, 50}, 0, 0)) CHECK(x == None); CHECK(grades({}, 0, 1)[1] == PoachKill);
        ScoreRules q; q.scoring = Scoring::DogEatDog; Scores s(q); s.died(0, 1, g(25, 75)); CHECK(s.of(1).points == 50 && s.of(2).points == 75 && s.of(2).assists == 1 && s.of(2).kills == 0); s.died(1, 1); CHECK(s.of(1).points == -75); s.left(0); CHECK(s.of(2).points == 75 && s.of(2).assists == 1); s.joined(2); CHECK(s.of(2).points == 0);
    }
    { Scores s = make(Scoring::Kills); s.left(1); CHECK(s.of(0).kills == 3 && s.of(1).kills == 1 - 0 && s.row(1).killedBy[0] == 0); s.joined(1); CHECK(s.of(1).kills == 0 && s.of(0).kills == 3); }
    const ScoreRules o = ScoreRules::of({{"scoring", "dogeatdog"}, {"kills", "10"}, {"minutes", "5"}, {"points", "-4"}}); CHECK(o.scoring == Scoring::DogEatDog && o.kills == 10 && o.time == 300000 && o.points == 0); CHECK(ScoreRules::of({{"kills", "99999999999"}}).kills == 0);
    // In a match: the limit ends it on every PC, a kill stays when the victim has left, and who comes late knows it all.
    ScoreRules r; r.scoring = Scoring::Kills, r.kills = 3; World w({0, 1, 2}, false, 5, 30, 20, r); w.run(3000);
    const auto kill = [&](int who, int by) { float d = 30; w.m(who).damage(who, by, d, Cause::Ordinary, w.own(who)); w.m(who).wasHurt(who, by, 30); w.m(who).death(who, w.own(who)); w.g(who).c[who].dead = true; w.run(11000); };
    kill(2, 1); kill(2, 2); for (auto &[i, p] : w.pc) CHECK(p->m->score(1).kills == 1 && p->m->score(1).points == 1 && p->m->score(2).suicides == (i >= 0) && p->m->score(1).damage == 30);
    w.leave(2, true); w.run(2000); for (auto &[i, p] : w.pc) CHECK(p->m->score(1).kills == 1); kill(0, 1);
    w.people.push_back(3); w.connect(3); w.run(1500); w.begin(3, true); w.run(2500); CHECK(!w.m(3).held() && w.m(3).score(1).kills == 2 && w.m(3).score(0).deaths == 1 && w.m(3).score(1).damage == 60); CHECK(!w.m(0).over());
    kill(3, 1); for (auto &[i, p] : w.pc) CHECK(p->m->over() && p->m->over()->why == Over::Kills && p->m->over()->winner == 1 && p->game.held && p->m->ranking()[0] == 1);
    { // Dog Eat Dog in a match: two did the damage, one of them the last shot. Healing and his own damage change nothing; more than he had left does not count.
        ScoreRules q; q.scoring = Scoring::DogEatDog, q.points = 400; World z({0, 1, 2}, false, 5, 30, 20, q); z.run(3000); Toy::C &v = z.g(0).c[0];
        const auto hit = [&](int by, float d) { float x = d; z.m(0).damage(0, by, x, Cause::Ordinary, z.own(0)); z.m(0).wasHurt(0, by, d); v.health -= d; };
        hit(1, 60); v.health = 100; hit(0, 30); hit(1, 60); hit(2, 500); z.m(0).death(0, z.own(0)); v.dead = true; z.run(1500); // 1: 120 of 130, 2: 10 and the kill
        for (auto &[i, p] : z.pc) CHECK(p->m->score(1).points == 75 && p->m->score(1).assists == 1 && p->m->score(1).kills == 0 && p->m->score(2).points == 25 && p->m->score(2).kills == 1);
        const auto a = z.m(1).reward(), b = z.m(2).reward(); CHECK(a && a->grade == StrongAssist && a->points == 75 && a->victim == 0 && !z.m(1).reward() && b && b->grade == PoachKill && !z.m(0).reward());
        z.run(9500); CHECK(!z.m(0).dead(0)); hit(2, 100); z.m(0).death(0, z.own(0)); v.dead = true; z.run(1500); CHECK(z.m(1).score(2).points == 150 && z.m(2).reward()->grade == SuperKill); // the old life is forgotten
        z.m(1).death(1, z.own(1)); z.g(1).c[1].dead = true; z.run(1500); for (auto &[i, p] : z.pc) CHECK(p->m->score(1).points == -50); CHECK(!z.m(0).over());
    }
    ScoreRules t; t.time = 8000; World v({0, 1}, false, 0, 20, 5, t); v.run(12000); CHECK(v.m(0).over() && v.m(1).over() && v.m(1).over()->why == Over::Time && v.m(1).over()->winner == -1);
}

static void maps(const std::string &folder)
{
    std::string e; CHECK(!loadMap(folder, "../SUBURB", e) && !loadMap(folder, "", e) && !e.empty());
    for (const char *n : {"suburb", "JUNKYARD", "freeway", "prison", "rooftop", "city", "loop", "death1", "death2", "death3", "death4", "death5", "death6", "rooftop2", "stadium", "ship", "asylum", "minicity", "miniburb", "junk2", "roofboss"})
    { const auto m = loadMap(folder, n, e); if (!m) { std::printf("FAIL %s: %s\n", n, e.c_str()), ++bad; continue; } CHECK(m->starts.size() >= 8 && m->pickupAt.size() == m->pickups.kinds.size() && m->pickups.min[1] >= 10 && (m->relicSpots.size() == 100 || m->relicSpots.empty())); }
}

int main(int argc, char **argv)
{
    if (argc > 2) rnd.seed(static_cast<unsigned>(std::atoi(argv[2])));
    eight(0, 15, 5); eight(5, 60, 40); relics(); migration(false); migration(true); late(); liar(); start_(); scoring(); chance();
    if (argc > 1 && *argv[1]) maps(argv[1]);
    std::puts(bad ? "something is wrong" : "all well");
    return bad != 0;
}
