// The attack test: made-up and twisted input for everything that reads what comes from outside. Needs clang with libFuzzer (Linux); `sh net/tests/fuzz.sh <seconds>`.
// WHAT: 1 texts and messages, 2 a player of our match who cheats, 3 packets with a right signature, 4 a PC in our own network.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <variant>
#include <vector>
#define private public
#if WHAT == 1
#include "../upnp.cpp"
#include "../json.h"
#include "../lobby.h"
#include "../wire.h"
#elif WHAT == 2
#define main other_main
#include "test_match.cpp"
#undef main
#elif WHAT == 3
#include "../link.h"
#else
#include "../lan.h"
#include "../json.h"
#endif
#undef private
#include "../wire.h"
#include <cstdio>
#include <cstdlib>
using namespace tw::net;
#define MUST(x) do { if (!(x)) { std::fprintf(stderr, "BROKEN %d: %s\n", __LINE__, #x); std::abort(); } } while (0)

struct Feed // the made-up bytes, taken piece by piece
{
    const uint8_t *p, *end;
    bool any() const { return p < end; }
    uint8_t one() { return any() ? *p++ : 0; }
    uint32_t four() { uint32_t v = 0; for (int i = 0; i < 4; ++i) v = v << 8 | one(); return v; }
    std::vector<uint8_t> some(size_t n) { n = std::min<size_t>(n, static_cast<size_t>(end - p)); std::vector<uint8_t> r(p, p + n); p += n; return r; }
};
[[maybe_unused]] static bool real(Vec v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::fabs(v.x) < 1e7f && std::fabs(v.y) < 1e7f && std::fabs(v.z) < 1e7f; }

#if WHAT == 1
extern "C" int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
    if (!n) return 0;
    const int what = d[0] % 5; ++d, --n;
    const std::string s(reinterpret_cast<const char *>(d), n);
    if (what == 0)
    {
        Json j;
        if (Json::parse(s, j))
        {
            j.words(20); j["a"]["b"].whole(0, 9, 1);
            const Setup u = readSetup(j); Json k; MUST(Json::parse(writeSetup(u), k)); MUST(u.players >= 0 && u.players <= kMaxPlayers);
            MUST(writeSetup(readSetup(k)) == writeSetup(u));
        }
    }
    else if (what == 1)
    {
        ServerAddress a; if (ServerAddress::parse(s, a)) MUST(a.port && a.host.size() < 254);
        const Endpoint e = Endpoint::parse(s); if (e.valid()) MUST(Endpoint::parse(e.text()) == e);
    }
    else if (what == 2)
    {
        size_t end = 0; for (size_t at = 0, i = 0; i < 20; ++i) { const std::string t = between(s, "serviceType", at, &end); MUST(t.size() <= 300); if (t.empty()) break; MUST(end > at); at = end; }
        uint32_t ip; uint16_t port; std::string path; if (place(s, ip, port, path)) MUST(homeNetwork(ip) && port && path.find_first_of("\r\n ") == std::string::npos);
    }
    else if (what == 3) { if (const auto c = unpackCar(d, n)) { MUST(c->first < kCars && real(c->second.pos)); MUST(!pack(c->first, c->second).empty()); } }
    else if (const auto e = unpackEvent(d, n)) { MUST(e->car < kCars); MUST(!pack(*e).empty()); if (const auto *t = std::get_if<Say>(&e->event)) MUST(sayable(t->text)); }
    return 0;
}
#elif WHAT == 2
struct Strict : Toy // the game's side: nothing that no game could have may get here
{
    static void car(int i) { MUST(i >= 0 && i < kCars); }
    void show(int i, const CarState &s) override { car(i); MUST(real(s.pos) && std::isfinite(s.health) && std::isfinite(s.turn) && std::isfinite(s.speed)); Toy::show(i, s); }
    void steer(int i, float h, float s) override { car(i); MUST(std::isfinite(h) && std::isfinite(s)); Toy::steer(i, h, s); }
    void move(int i, Vec to, float by) override { car(i); MUST(real(to) && std::isfinite(by)); Toy::move(i, to, by); }
    void jump(int i, Vec to, float h) override { car(i); MUST(real(to) && std::isfinite(h)); Toy::jump(i, to, h); }
    void fresh(int i, Vec to, float h) override { car(i); MUST(real(to) && std::isfinite(h)); Toy::fresh(i, to, h); }
    void hurt(int i, int by, float d) override { car(i); MUST(by >= -1 && by < kCars && std::isfinite(d)); Toy::hurt(i, by, d); }
    void heal(int i, float d) override { car(i); MUST(std::isfinite(d) && d >= 0 && d <= 100); Toy::heal(i, d); }
    void fire(int i, const Shot &s, bool v) override { car(i); MUST(real(s.from) && real(s.angle) && std::isfinite(s.speed) && s.weapon < kWeapons && s.target < kCars && s.object < kObjects); Toy::fire(i, s, v); }
    void pickup(int p, bool t, int k) override { MUST(p >= 0 && p < kPickups && k >= -1 && k < 0x24); Toy::pickup(p, t, k); }
    void give(int i, int k) override { car(i); MUST(k >= 0 && k < 0x24); Toy::give(i, k); }
    void relic(int i, int x) override { car(i); MUST(x >= -1 && x < kRelics); Toy::relic(i, x); }
    void relicAt(int x, int s, Vec v, float f) override { MUST(x >= 0 && x < kRelics && real(v)); Toy::relicAt(x, s, v, f); }
    void breakObject(int o) override { MUST(o >= 0 && o < kObjects); }
};
extern "C" int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
    Feed f{d, d + n};
    const uint8_t mode = f.one();
    const int host = mode & 1 ? 0 : 1;
    uint64_t now = 100000; size_t sent = 0;
    Session s(0, [&](int, const uint8_t *, size_t k) { ++sent; MUST(k <= 1300); });
    s.setHost(host, now), s.setOrder({0, 1, 2}), s.setPlayer(1, true, now), s.setPlayer(2, true, now);
    Strict game; std::unique_ptr<Match> m; std::vector<int> people{0, 1, 2};
    const uint8_t garage = mode & 2 ? 0xC0 : 0;
    if (garage) s.setBots(Match::botSlots(people, garage));
    Match::Start st; st.self = 0, st.seed = 77, st.late = mode & 4, st.botCars = garage;
    if (mode & 8) st.rules.scoring = Scoring::DogEatDog;
    for (int k = 0; k < kCars; ++k) st.cars[k] = {static_cast<uint16_t>(0x20 * (k + 1)), !k ? Owner::Mine : Match::botSlots(people, garage) >> k & 1 ? (host ? Owner::HostBot : Owner::MyBot) : k < 3 ? Owner::Other : Owner::Nobody};
    game.load(st.cars); m = std::make_unique<Match>(s, game, land(), st, people, now);
    std::array<uint32_t, 3> number{0, 1, 1};
    const auto run = [&](uint64_t ms) { for (const uint64_t end = now + ms; now < end; now += 16) { for (const auto &e : s.poll(now)) m->take(e, now); m->before(now), game.drive(), m->after(now); } };
    for (int i = 0; f.any() && i < 60; ++i)
    {
        const uint8_t op = f.one(); const int who = 1 + (op >> 7);
        switch (op & 7)
        {
        case 0: { const auto b = f.some(f.one() * 5u); s.receive(who, b.data(), b.size(), now); break; }           // anything
        case 2: case 3:                                                                                             // a real event with a few bytes turned
        {
            static const std::vector<Event> all = [] { std::vector<Event> v; [&]<size_t... I>(std::index_sequence<I...>) { (v.push_back(std::variant_alternative_t<I, Event>{}), ...); }(std::make_index_sequence<std::variant_size_v<Event>>());
                for (Event &e : v) { if (auto *g = std::get_if<Garage>(&e)) for (int k = 0; k < kCars; ++k) g->kinds[k] = static_cast<uint16_t>(0x20 * (k + 1)); if (auto *y = std::get_if<Say>(&e)) y->text = "hello there"; if (auto *h = std::get_if<SpecialHit>(&e)) h->weapon = 1, h->damage = 9; if (auto *h = std::get_if<Shot>(&e)) h->weapon = 2; if (auto *h = std::get_if<ShotChange>(&e)) h->what = 1; if (auto *h = std::get_if<Drain>(&e)) h->amount = 5; }
                return v; }();
            auto b = pack({static_cast<uint8_t>(op & 64 ? 6 : who), all[f.one() % all.size()]}); MUST(!b.empty());
            for (int k = op >> 3 & 7; k > 0; --k) { const size_t x = f.one(); b[2 + x % std::max<size_t>(1, b.size() - 2) < b.size() ? 2 + x % std::max<size_t>(1, b.size() - 2) : 0] = f.one(); }
            std::vector<uint8_t> q{2}; const uint32_t k = number[who]++; for (int x = 0; x < 4; ++x) q.push_back(static_cast<uint8_t>(k >> (8 * x)));
            q.push_back(static_cast<uint8_t>(b.size())), q.push_back(static_cast<uint8_t>(b.size() >> 8)), q.insert(q.end(), b.begin(), b.end()); s.receive(who, q.data(), q.size(), now);
            if (op & 32) run(16);
            break;
        }
        case 1:                                                                                     // an event that counts
        {
            auto b = f.some(f.one()); if (b.size() > 1 && op & 8) b[1] = static_cast<uint8_t>(who);
            std::vector<uint8_t> p{2}; const uint32_t k = number[who]++; for (int x = 0; x < 4; ++x) p.push_back(static_cast<uint8_t>(k >> (8 * x)));
            p.push_back(static_cast<uint8_t>(b.size())), p.push_back(0), p.insert(p.end(), b.begin(), b.end()); s.receive(who, p.data(), p.size(), now); break;
        }
        case 4:                                                                                                     // a car's state
        {
            auto raw = f.some(sizeof(CarState)); CarState c; static_assert(std::is_trivially_copyable_v<CarState>); raw.resize(sizeof c); std::memcpy(static_cast<void *>(&c), raw.data(), sizeof c);
            if (op & 8) c.time = s.clock(now), c.kind = static_cast<uint16_t>(0x20 * (who + 1));
            auto b = pack(static_cast<uint8_t>(who), c); if (b.empty()) break; b.insert(b.begin(), 1); s.receive(who, b.data(), b.size(), now); break;
        }
        case 5: { std::vector<uint8_t> b{6, f.one(), f.one()}; for (int x = 0; x < 4; ++x) b.push_back(f.one()); s.receive(who, b.data(), b.size(), now); break; } // who is the host
        case 6: run(op & 8 ? 3000 : 64); break;
        case 7:
            if (op & 8) { if (people.size() == 3) people.pop_back(); else people.push_back(2); s.setPlayer(2, people.size() == 3, now), s.setOrder(people), m->players(people, now); number[2] = 1; }
            else { float a = f.one(); m->damage(0, who, a, Cause::Ordinary, now), m->touch(0, f.one() % kPickups, now); Shot x; x.weapon = f.one() % kWeapons; m->shot(0, x, now); }
            break;
        }
    }
    run(200);
    MUST(!bad);
    return 0;
}
#elif WHAT == 3
extern "C" int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
    Feed f{d, d + n};
    static Link l; l.peers_.clear(), l.late_.clear();
    Ticket t; t.match = 7, t.slot = 0, t.relay = {0x01020304, 7780}, t.relayKey.fill(1), t.matchKey.fill(2); l.ticket_ = t, l.socket_ = -1, l.port_ = 5000, l.session_ = 9, l.relayNumber_ = l.relayNewest_ = 0, l.relayWindow_ = 0;
    size_t got = 0; l.handler_.receive = [&](int slot, const uint8_t *b, size_t k) { MUST(slot > 0 && slot < 4 && k && k <= kMaxPayload); got += b[k - 1]; };
    for (int i = 1; i < 4; ++i) l.setPlayer(i, {0x05060700u + static_cast<uint32_t>(i), 4000});
    uint64_t now = 1000; uint32_t number = 0;
    for (int i = 0; f.any() && i < 200; ++i)
    {
        const uint8_t op = f.one(); now += op >> 3;
        if (op == 255) { const uint8_t x[3] = {1, 2, 3}; l.send(1 + f.one() % 3, x, 3); continue; }
        if (op % 3 == 0) { const auto b = f.some(f.one()); l.receive(b.data(), b.size(), op & 4 ? t.relay : Endpoint{9, 9}, now); continue; }
        const bool relay = op % 3 == 1; const size_t head = relay ? 24 : 18; const uint8_t slot = f.one() & 7; const auto body = f.some(f.one() * 6u);
        std::vector<uint8_t> b(head); std::memcpy(b.data(), relay ? "TWR1" : "TWD1", 4);
        if (relay) { b[4] = f.one() & 7, b[5] = 0, b[9] = 7, b[10] = slot; ++number; b[14] = static_cast<uint8_t>(number >> 8), b[15] = static_cast<uint8_t>(number); }
        else b[4] = 0, b[5] = slot, b[9] = 7;
        b.insert(b.end(), body.begin(), body.end());
        if (op & 8 && body.size() >= 13) { ++number; const uint8_t inner[8] = {0, 0, 0, static_cast<uint8_t>(op & 16 ? body[3] : 1), 0, 0, static_cast<uint8_t>(number >> 8), static_cast<uint8_t>(number)}; std::memcpy(&b[head], inner, 8); } // a session that goes on
        const auto h = hmac(relay ? t.relayKey : t.matchKey, b.data(), relay ? 16 : 10, b.data() + head, body.size()); std::memcpy(&b[relay ? 16 : 10], h.data(), 8);
        l.receive(b.data(), b.size(), relay ? t.relay : Endpoint{0x05060700u + slot, 4000}, now);
    }
    for (const auto &[slot, p] : l.peers_) { MUST(p.old.size() <= 64); l.state(slot); }
    return 0;
}
#else
extern "C" int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
    Feed f{d, d + n};
    static Lan *l = [] { auto *x = new Lan("b"); { std::lock_guard g(x->m_); x->stop_ = true; } x->worker_.join(); x->name_ = "Ark"; x->main_ = 1000, x->door_ = 1001; x->nets_ = {{0xC0A80102, 0xFFFFFF00}}; x->looked_ = 1ull << 60; return x; }();
    l->room_.reset(), l->joining_.reset(), l->found_.clear(), l->thrown_.clear(), l->linked_.clear(), l->wrong_ = 0;
    uint64_t now = 100000; const uint8_t mode = f.one(); Key pass; pass.fill(3);
    if (mode & 1)
    {
        Lan::Room r; r.id = 5, r.key.fill(4), r.password = pass, r.setup.players = 8, r.slot = mode & 2 ? 0 : 1, r.host = 0, r.playing = mode & 4, r.setup.lateJoin = true;
        r.people.push_back({"Host", 0, false, {0xC0A80103, 1000}, "", "", "", now}), r.people.push_back({"Me", 1, false, {}, "", "", "", now}); l->room_ = r;
    }
    else l->joining_ = Lan::Joining{5, {0xC0A80103, 7781}, pass, std::string(32, 'a'), "", now, 0};
    const Endpoint from{0xC0A80103, 7781};
    for (int i = 0; f.any() && i < 50; ++i)
    {
        const uint8_t op = f.one(); now += op; l->looked_ = now, l->nets_ = {{0xC0A80102, 0xFFFFFF00}}; auto text = f.some(f.one() * 5u); std::string s(text.begin(), text.end());
        if (op % 4 == 1)
        {
            const Json none; (void)none; const std::string a = from.text() + "/" + std::string(32, 'a'); const auto h = hmac(l->secret_, "c", 1, a.data(), a.size()); static const char *x = "0123456789abcdef"; std::string c; for (int k = 0; k < 16; ++k) c += x[h[k] >> 4], c += x[h[k] & 15];
            s = "{\"t\":\"join\",\"id\":5,\"r\":\"" + std::string(32, 'a') + "\",\"n\":\"" + c + "\",\"build\":\"b\",\"name\":" + Json::quote(s) + "}"; // the right cookie, any name
        }
        else if (op & 32) // what a real one says, with some of it turned
        {
            static const std::string a(32, 'a'), setup = "{\"title\":\"Yard\",\"mode\":\"deathmatch\",\"map\":\"junkyard\",\"max_players\":4}", people = "[[\"Host\",0,true,\"192.168.1.3:1000\"],[\"Me\",1,false,\"\"],[\"Six\",2,true,\":900\"]]";
            static const std::vector<std::string> said = {"{\"t\":\"find\"}", "{\"t\":\"hello\",\"id\":5,\"r\":\"" + a + "\"}", "{\"t\":\"match\",\"id\":6,\"setup\":" + setup + ",\"host\":\"X\",\"players\":2,\"playing\":false,\"locked\":true,\"build\":\"b\"}",
                "{\"t\":\"cookie\",\"r\":\"" + a + "\",\"n\":\"" + a + "\"}", "{\"t\":\"in\",\"r\":\"" + a + "\",\"slot\":1,\"host\":0,\"port\":900,\"locked\":true,\"key\":\"" + a + "\"}", "{\"t\":\"no\",\"r\":\"" + a + "\",\"why\":\"no\"}",
                "{\"t\":\"state\",\"term\":3,\"version\":4,\"round\":2,\"host\":0,\"playing\":true,\"setup\":" + setup + ",\"people\":" + people + "}", "{\"t\":\"state\",\"term\":4,\"version\":9,\"round\":2,\"host\":1,\"playing\":false,\"setup\":" + setup + ",\"people\":" + people + "}", "{\"t\":\"here\",\"term\":1,\"round\":1,\"ready\":true}", "{\"t\":\"bye\"}", "{\"t\":\"out\"}"};
            const auto turns = text; s = said[f.one() % said.size()];
            for (size_t k = 0; k + 1 < turns.size() && k < 12; k += 2) s[turns[k] * 3u % s.size()] = static_cast<char>(turns[k + 1]);
        }
        if (op % 4 == 2) { l->inside(f.one() % 3, s, now); continue; }
        if (op % 4 == 3) { for (const char c : s) (void)c; now += 3000, l->looked_ = now, l->rounds(now); l->publish(); continue; }
        std::vector<uint8_t> b(21); std::memcpy(b.data(), "TWL1", 4), b[4] = 1; const auto h = hmac(pass, "join", 4, s.data(), s.size()); std::memcpy(&b[5], h.data(), 16); b.insert(b.end(), s.begin(), s.end());
        l->outside(op & 64 ? l->main_ : l->door_, b.data(), b.size(), from, now);
        if (l->main_ == -1) l->main_ = 1000;
        if (l->door_ == -1) l->door_ = 1001;
    }
    l->publish();
    const auto s = l->state(); for (const auto &p : s.match.members) MUST(p.slot >= 0 && p.slot < kMaxPlayers && p.name.size() <= 24);
    MUST(s.match.members.size() <= static_cast<size_t>(kMaxPlayers) && s.list.size() <= 100);
    return 0;
}
#endif
