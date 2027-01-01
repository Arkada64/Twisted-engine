// The pickups' rules and the online pages, without a game or a server. Ends with 0 when all is well.
#include "../chat.h"
#include "../pages.h"
#include "../pickups.h"
#include "../relics.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <set>
using namespace tw::net;
static int bad = 0;
#define CHECK(x) do { if (!(x)) std::printf("FAIL %d: %s\n", __LINE__, #x), ++bad; } while (0)

static PickupRules asylum(int full = 1)
{
    PickupRules r; for (int i = 0; i < 40; ++i) r.kinds.push_back(static_cast<uint8_t>(i % 10)); r.kinds.push_back(15);
    r.min.fill(15), r.max.fill(35), r.min[17] = r.max[17] = 70, r.fullHealth = full; return r;
}
static bool same(const Pickups &a, const Pickups &b) { for (int i = 0; i < a.size(); ++i) if (a.there(i) != b.there(i) || a.kind(i) != b.kind(i)) return false; return true; }

static void pickups()
{
    // Eight PCs, each stepping at its own speed; everybody always takes something. All agree; after 5 minutes the host leaves.
    std::vector<Pickups> pc; for (uint32_t i = 0; i < 8; ++i) pc.emplace_back(asylum(2), i + 1);
    const auto tell = [&](size_t host, const Event &e) { for (size_t i = 0; i < pc.size(); ++i) if (i != host) CHECK(pc[i].apply(e)); };
    for (const Event &e : pc[0].start()) tell(0, e);
    int full = 0; for (int i = 0; i < 41; ++i) full += pc[3].kind(i) == 17; CHECK(full == 2 && same(pc[0], pc[3]));
    std::mt19937 r(5); size_t host = 0; int back = 0, moved = 0;
    for (uint64_t t = 1000; t < 601000; ++t)
    {
        if (t == 300000) host = 3;
        for (size_t i = 0; i < 8; ++i) if (t % (i == 0 ? 33 : 2 + i) == 0) for (const Event &e : pc[i].step(t, i == host, 8)) { CHECK(i == host); tell(host, e); back += std::holds_alternative<PickupBack>(e), moved += std::holds_alternative<FullHealth>(e); }
        if (t % 700 == 0)
        {
            const auto p = static_cast<uint8_t>(r() % 41); const bool was = pc[host].there(p); const Event e = pc[host].ask(p, 2);
            CHECK(was == std::holds_alternative<PickupTaken>(e)); if (was) tell(host, e); CHECK(!pc[host].there(p)); CHECK(std::holds_alternative<PickupNo>(pc[host].ask(p, 1)));
        }
        if (t % 5000 == 0) for (size_t i = 1; i < 8; ++i) CHECK(same(pc[0], pc[i]));
    }
    // 10 kinds, 7.5-17.5 s with eight players: about 480 in ten minutes, less what was not missing.
    std::printf("pickups: %d came back, full health moved %d times\n", back, moved); CHECK(back > 330 && back < 560 && moved > 10);
    CHECK(!pc[0].there(40) && pc[0].kind(40) == 15); // a map's switch: never comes back by itself

    Pickups late(asylum(2), 99); for (const Event &e : pc[3].world()) CHECK(late.apply(e)); CHECK(same(late, pc[3])); // joins late
    CHECK(!late.apply(PickupTaken{41, 1}) && !late.apply(PickupBack{104}) && !late.apply(FullHealth{0, 40, 0, 0}) && !late.apply(FullHealth{1, 104, 0, 0}) && !late.apply(Died{}));

    // Nobody takes the full health: it fades for 8 s and moves after 70, and what it hid is back.
    Pickups one(asylum(), 4); one.start(); int at = 0; while (one.kind(at) != 17) ++at; one.step(0, true, 1);
    for (uint64_t t = 10; t <= 62000; t += 10) one.step(t, true, 1); CHECK(one.kind(at) == 17 && one.leaving(at) == 1);
    for (uint64_t t = 62010; t <= 66000; t += 10) one.step(t, true, 1); CHECK(one.leaving(at) > 0.45f && one.leaving(at) < 0.55f);
    for (uint64_t t = 66010; t <= 70100; t += 10) one.step(t, true, 1); CHECK(one.kind(at) == at % 10 && one.there(at));
    // Time, not frames: the same number of returns at 30 and at 500 steps a second (many matches together).
    int count[2]{}; for (int k = 0; k < 2; ++k) for (uint32_t seed = 0; seed < 20; ++seed) { Pickups p(asylum(0), seed); for (uint8_t i = 0; i < 40; ++i) p.ask(i, 0); for (uint64_t t = 0; t < 300000; t += k ? 2 : 33) for (const Event &e : p.step(t, true, 4)) { ++count[k]; p.ask(std::get<PickupBack>(e).pickup, 0); } }
    std::printf("pickups: %d back at 30 steps a second, %d at 500\n", count[0], count[1]); CHECK(count[0] > 2500 && std::abs(count[0] - count[1]) < count[0] / 25);
    Pickups none(PickupRules{}, 1); none.start(), none.step(1, true, 1), none.step(99999, true, 1); CHECK(none.size() == 0 && !none.there(0));
}

static RelicRules ten() { RelicRules r; r.in.fill(true); r.in[9] = false; for (int i = 0; i < 100; ++i) r.spots.push_back({static_cast<float>(i % 10 * 200), static_cast<float>(i / 10 * 200), 0}); return r; }
static bool same(const Relics &a, const Relics &b) { for (int i = 0; i < kRelics; ++i) if (a.state(i) != b.state(i) || a.carrier(i) != b.carrier(i) || (a.state(i) != Relics::Carried && a.state(i) != Relics::Away && a.spot(i) != b.spot(i))) return false; return true; }

static void relics()
{
    using S = Relics; std::vector<Relics> pc; for (uint32_t i = 0; i < 8; ++i) pc.emplace_back(ten(), i + 1);
    size_t host = 0; uint64_t t = 1000; const auto tell = [&](const Event &e) { for (size_t i = 0; i < 8; ++i) if (i != host) CHECK(pc[i].apply(std::get<Relic>(e), t)); };
    for (const Event &e : pc[0].start(t)) { tell(e); }
    CHECK(pc[5].state(9) == S::Gone && pc[5].state(0) == S::Appears);
    std::mt19937 r(5); int took = 0, no = 0, dropped = 0, vanished = 0, wrong = 0, longest = 0; std::array<int, 8> since{};
    for (; t < 1801000; ++t) // half an hour
    {
        if (t == 900000) host = 4;
        for (size_t i = 0; i < 8; ++i) if (t % (i == host ? 16 : 5 + i) == 0) for (const Event &e : pc[i].step(t, i == host)) { CHECK(i == host); vanished += std::get<Relic>(e).state == S::Vanishes; tell(e); }
        if (t % 1500 == 0)
        {
            const auto k = static_cast<uint8_t>(r() % 12); const auto car = static_cast<int8_t>(r() % 8); const auto s = pc[host].state(k); const bool may = pc[host].of(car) < 0 && s >= 1 && s <= 3;
            const Relic e = pc[host].ask(k, car, t); const bool got = e.car == car && may; CHECK(got == may); if (got) ++took, tell(e); else ++no; if (!got && s != S::Gone) CHECK(pc[(host + 1) % 8].apply(e, t));
        }
        if (t % 11000 == 0) { const auto car = static_cast<int8_t>(r() % 8); const Vec at{static_cast<float>(r() % 1800), static_cast<float>(r() % 1800), 0}; const bool had = pc[host].of(car) >= 0; const auto e = pc[host].drop(car, at, t); CHECK(had == e.has_value()); if (e) { ++dropped; tell(*e); CHECK(pc[2].of(car) < 0); const Vec p = ten().spots[e->place]; CHECK(std::fabs(p.x - at.x) + std::fabs(p.y - at.y) <= 650); } }
        // Everybody's own clocks end within a step of each other (16 ms here); a difference may never last.
        for (size_t i = 0; i < 8; ++i) { since[i] = same(pc[host], pc[i]) ? 0 : since[i] + 1; wrong += since[i] == 1, longest = std::max(longest, since[i]); }
        if (t % 100 == 0)
        {
            std::set<int> spots, cars; for (int k = 0; k < kRelics; ++k) { const auto s = pc[1].state(k); if (s == S::Carried) CHECK(cars.insert(pc[1].carrier(k)).second); else if (s != S::Gone && s != S::Away) CHECK(spots.insert(pc[1].spot(k)).second); }
        }
    }
    std::printf("relics: %d taken, %d refused, %d dropped, %d vanished; books differed %d times, for %d ms at most\n", took, no, dropped, vanished, wrong, longest); CHECK(took > 60 && no > 60 && dropped > 40 && vanished > 20 && longest <= 16);
    Relics late(ten(), 77); for (const Event &e : pc[4].world()) CHECK(late.apply(std::get<Relic>(e), t)); CHECK(same(late, pc[4]));
    CHECK(!late.apply({9, 1, 0, 6}, t) && !late.apply({0, -1, 100, 2}, t) && !late.apply({0, -1, 0, 0}, t) && !late.apply({0, -1, 0, 6}, t) && !late.apply({0, 3, 0, 2}, t));
    // One relic's life without anybody: 2 s, 60-180 s, 10 s, 2 s, 10-30 s, again.
    RelicRules only = ten(); only.in.fill(false), only.in[3] = true; Relics a(only, 9); a.start(0); std::vector<std::pair<int, uint64_t>> life; for (uint64_t n = 0, last = 0; life.size() < 5; n += 10) { const int s = a.state(3); a.step(n, true); if (a.state(3) != s) life.push_back({s, n - last}), last = n; if (a.state(3) == S::Appears && n < 1000) CHECK(std::fabs(a.part(3, n) - n / 2000.0f) < 0.01f); }
    CHECK(life[0].first == 1 && life[0].second == 2000 && life[1].second >= 58000 && life[1].second <= 178100 && life[2].second <= 10020 && life[3].second == 2000 && life[4].first == 5 && life[4].second >= 10000 && life[4].second <= 30020);
    CHECK(a.mayTake(1, 1000)); a.struck(1000); CHECK(!a.mayTake(1, 46000) && a.mayTake(1, 46001));
    RelicRules bare; bare.in.fill(true); Relics nothing(bare, 1); CHECK(nothing.start(1).empty() && nothing.step(99999, true).empty() && !nothing.drop(1, {}, 1) && nothing.ask(200, 1, 1).state == 0);
}

static void starts()
{
    // A ring of 48 road points 60 apart; cars start at every fourth one.
    std::vector<RoadPoint> road; std::vector<uint16_t> at; for (int i = 0; i < 48; ++i) { road.push_back({{i * 60.0f, 0, 5}, {static_cast<uint16_t>((i + 1) % 48), static_cast<uint16_t>((i + 47) % 48), 900}}); if (i % 4 == 0) at.push_back(static_cast<uint16_t>(i)); }
    at.push_back(700); // not on this map
    Starts s(road, at, 3); std::set<float> seen;
    for (int i = 0; i < 12; ++i) { const auto r = s.choose(static_cast<int8_t>(i % 8), {}); CHECK(r && r->pos.z == 5 && static_cast<int>(r->pos.x) % 240 == 0); seen.insert(r->pos.x); CHECK(std::fabs(std::fabs(r->angle.z) - 1.5708f) < 0.01f); }
    CHECK(seen.size() >= 8);
    int near = 0, off = 0; for (int i = 0; i < 2000; ++i) { const auto r = s.choose(static_cast<int8_t>(i % 8), {{0, 0, 5}, {960, 0, 5}}); near += r->pos.x < 95 || std::fabs(r->pos.x - 960) < 95; off += static_cast<int>(r->pos.x) % 240 != 0; }
    std::printf("starts: %d of 2000 beside a car, %d moved along the road\n", near, off); CHECK(near < 40 && off > 100);
    CHECK(!s.choose(8, {}) && !s.choose(-1, {})); Starts none({}, {0, 1}, 1); CHECK(!none.choose(0, {})); Starts empty(road, {}, 1); CHECK(!empty.choose(0, {}));
    Starts lone({{{1, 2, 3}, {}}}, {0}, 1); for (int i = 0; i < 9; ++i) CHECK(lone.choose(static_cast<int8_t>(i % 8), {{1, 2, 3}})->pos.y == 2);
}

static void chat()
{
    Chat c; std::vector<Member> m{{"Ann", 0, false, {}}, {"Bob", 1, false, {}}, {"Me", 2, false, {}}}; uint64_t t = 1000;
    const auto last = [&] { const auto l = c.lines(100, true, t); return l.empty() ? std::string() : (l.back().news ? "* " : l.back().name + ": ") + l.back().text; };
    const auto count = [&] { return c.lines(100, true, t).size(); };
    c.follow(m, 2, -1, 0, t); c.follow(m, 2, 0, 0, t); CHECK(count() == 0); // who was there before us is no news
    m.push_back({"Cat", 3, false, {}}); c.follow(m, 2, 0, 0, t); CHECK(last() == "* Cat joined the game");
    c.heard(1, {"hi"}, t); CHECK(last() == "Bob: hi"); c.heard(6, {"ghost"}, t); CHECK(last() == "Bob: hi"); c.heard(1, {"Host migrating"}, t); CHECK(last() == "Bob: Host migrating" && !c.lines(1, true, t)[0].news);
    for (int i = 0; i < 50; ++i) c.heard(1, {"spam"}, t + 10); CHECK(count() == 6); c.heard(1, {"later"}, t += 6000); CHECK(last() == "Bob: later");
    c.mute(1, true); c.heard(1, {"x"}, t += 6000); CHECK(last() == "Bob: later"); c.mute(1, false);
    // The host is lost: the match knows first, the lobby ten seconds later. Each thing is said once.
    size_t n = count(); c.follow(m, 2, 1, 0, t); CHECK(count() == n + 2 && last() == "* Host migrating: Bob is the new host" && c.lines(2, true, t)[0].text == "Ann left the game");
    m.erase(m.begin()); c.follow(m, 2, 1, 0, t += 10000); CHECK(count() == n + 2); m.insert(m.begin(), {"Ann", 0, false, {}}); c.follow(m, 2, 1, 0, t); CHECK(last() == "* Ann joined the game");
    // He leaves by the menu: the lobby is first.
    m.erase(m.begin() + 1); c.follow(m, 2, 2, 0, t); CHECK(last() == "* Host migrating: you are the new host" && c.lines(2, true, t)[0].text == "Bob left the game");
    c.follow(m, 2, 2, 4000, t); CHECK(last() == "* Connection lost, trying to come back"); c.follow(m, 2, 2, 0, t); CHECK(last() == "* Connection is back");
    // Another player gets the slot.
    m.back() = {"Dan", 3, false, {}}; c.follow(m, 2, 2, 0, t); CHECK(last() == "* Dan joined the game" && c.lines(2, true, t)[0].text == "Cat left the game");
    // Writing.
    CHECK(!c.key('a', t)); c.open(true); for (char32_t k : {U' ', U'g', U'ä', U'\n', char32_t{0x202E}, U'🔥', U'!'}) CHECK(c.key(k, t)); CHECK(c.text() == "g\xC3\xA4\xF0\x9F\x94\xA5!"); c.key(8, t), c.key(8, t); CHECK(c.text() == "g\xC3\xA4"); c.key(8, t); CHECK(c.text() == "g"); c.key('g', t), c.key(13, t); CHECK(last() == "Me: gg" && c.text().empty()); const auto o = c.out(); CHECK(o.size() == 1 && o[0].text == "gg" && c.out().empty()); CHECK(!c.key(13, t));
    for (int i = 0; i < 300; ++i) c.key('w', t); CHECK(c.text().size() == 160); c.key(27, t); CHECK(!c.isOpen() && c.text().empty());
    c.open(true); for (int i = 0; i < 9; ++i) c.key('a', t), c.key(13, t); CHECK(c.out().size() == 4 && last() == "* Not so fast"); c.open(false);
    CHECK(c.lines(5, false, t).size() == 5 && c.lines(5, false, t + 9000).empty() && c.lines(5, true, t + 9000).size() == 5); for (int i = 0; i < 300; ++i) c.heard(3, {"y"}, t += 2000); CHECK(count() == 100);
}

struct Fake // a server that does at once what is asked
{
    Lobby::State s; int connects = 0, joins = 0, creates = 0, starts = 0; std::string password; Setup made;
    Desk desk() { return {[this] { return s; }, [this] { ++connects; }, [] {}, [this] { s.where = Lobby::Where::Online; }, [this] { ++starts; }, [this] { s.notice.clear(); }, [this](const Setup &m, const std::string &p) { ++creates, made = m, password = p, lobby(m, 0); }, [this](uint32_t, const std::string &p) { ++joins, password = p; }, [this](bool on) { for (auto &m : s.match.members) if (m.slot == s.match.slot) m.ready = on; }, [this](const Setup &m) { s.match.setup = m; for (auto &p : s.match.members) p.ready = false; }, [](const std::string &) {}}; }
    void lobby(const Setup &m, int slot) { s.where = Lobby::Where::InMatch, s.match = {}, s.match.setup = m, s.match.slot = slot; s.match.members = {{"Ann", 0, false, {}}}; if (slot) s.match.members.push_back({"Me", slot, false, {}}); }
};
static const Row *chosen(const Page &p) { for (const Row &r : p.rows) if (r.chosen) return &r; return nullptr; }
static void to(Pages &p, const std::string &left) { for (int i = 0; i < 40; ++i) { const Page g = p.page(); if (chosen(g) && chosen(g)->left == left) return; p.press(Press::Down); } CHECK(!"no such row"); }

static void pages()
{
    Fake f; f.s.name = "Me"; Pages p(f.desk(), {{{"dm", "DEATHMATCH"}, {"lms", "LAST MAN STANDING"}}, {{"SUBURB", "SUBURBS"}, {"FREEWAY", "FREEWAY"}}});
    using At = Pages::At; using W = Lobby::Where;
    CHECK(p.at() == At::Closed); p.open(); CHECK(p.at() == At::Connecting && f.connects == 1);
    f.s.notice = "No answer."; CHECK(p.page().notice == "No answer."); to(p, "TRY AGAIN"); p.press(Press::Ok); CHECK(f.connects == 2 && p.page().notice.empty());
    f.s.where = W::Online; CHECK(p.page().help == "NO MATCHES RIGHT NOW" && p.at() == At::List);
    Setup s; s.title = "A", s.mode = "dm", s.map = "SUBURB", s.players = 4;
    const auto add = [&](uint32_t id, const char *t, int in, bool playing, bool locked, bool build, bool late) { Setup x = s; x.title = t, x.lateJoin = late; f.s.list.push_back({id, x, "Ann", in, playing, locked, build}); };
    add(1, "open", 2, false, false, true, true), add(2, "full", 4, false, false, true, true), add(3, "old", 1, false, false, false, true), add(4, "runs", 2, true, false, true, false), add(5, "runs2", 2, true, false, true, true), add(6, "secret", 2, false, true, true, true);
    for (const char *t : {"full", "old", "runs"}) { to(p, t); CHECK(!chosen(p.page())->usable); p.press(Press::Ok); CHECK(f.joins == 0); }
    to(p, "open"); CHECK((chosen(p.page())->cols == std::vector<std::string>{"DM", "SUBURBS", "2/4"}) && chosen(p.page())->right == "OPEN"); p.press(Press::Ok); CHECK(f.joins == 1); to(p, "secret"); CHECK(chosen(p.page())->right == "LOCKED"); to(p, "runs2"); p.press(Press::Ok); CHECK(f.joins == 2);
    to(p, "secret"); p.press(Press::Ok); CHECK(p.at() == At::Password && f.joins == 2); p.press(Press::Ok); CHECK(f.joins == 2);
    for (char c : std::string("ab c")) p.type(static_cast<unsigned char>(c)); p.type(8); p.type(0x1F600); CHECK(p.page().rows[0].right == "**"); p.press(Press::Ok); CHECK(f.joins == 3 && f.password == "ab"); p.press(Press::Back); CHECK(p.at() == At::List);
    // The list gets shorter while the last row is chosen.
    f.s.list.clear(); CHECK(chosen(p.page()));
    // A match of our own.
    to(p, "HOST NEW GAME"); p.press(Press::Ok); CHECK(p.at() == At::Create); CHECK(p.page().rows.size() == 3 && p.page().rows[2].left == "CREATE GAME" && p.page().rows[0].chosen && p.page().rows[0].right == "Me's match_" && p.page().rows[1].right == "NONE"); for (char c : std::string("! x\n%s")) p.type(static_cast<unsigned char>(c)); CHECK(p.page().rows[0].right == "Me's match! x%s_");
    to(p, "PASSWORD"); p.type('q'); CHECK(chosen(p.page())->right == "*"); p.press(Press::Ok); // X goes on from anywhere
    CHECK(f.creates == 1 && f.made.title == "Me's match! x%s" && f.password == "q" && p.page().people.size() == 1 && p.at() == At::Lobby);
    // The level and everything else: in the lobby.
    to(p, "SELECT LEVEL"); p.press(Press::Right); CHECK(f.s.match.setup.map == "FREEWAY" && chosen(p.page())->right == "FREEWAY"); p.map("SUBURB"); CHECK(f.s.match.setup.map == "SUBURB"); p.map("NOWHERE"); CHECK(f.s.match.setup.map == "SUBURB");
    to(p, "GAME SETUP"); p.press(Press::Ok); to(p, "MODE"); p.press(Press::Left); to(p, "LEVEL"); p.press(Press::Right); to(p, "PLAYERS"); p.press(Press::Right); CHECK(p.setup().players == 2); {
        // Scoring and limits: only in a deathmatch, and a score limit only where damage counts.
        Fake f2; f2.s.name = "Me", f2.s.where = W::Online; Pages q(f2.desk(), {{{"deathmatch", "DEATHMATCH"}, {"lms", "LMS"}}, {{"SUBURB", "S"}}}); q.open(); to(q, "HOST NEW GAME"); q.press(Press::Ok); for (int i = 0; i < 40; ++i) q.type(8); q.press(Press::Ok); CHECK(f2.made.title == "Me's match"); to(q, "GAME SETUP"); q.press(Press::Ok);
        const auto has = [&](const std::string &n) { const Page g = q.page(); return std::any_of(g.rows.begin(), g.rows.end(), [&](const Row &r) { return r.left == n; }); };
        to(q, "SCORING"); q.press(Press::Right); CHECK(chosen(q.page())->right == "DOG EAT DOG" && q.setup().options.at("scoring") == "dogeatdog" && has("SCORE LIMIT") && !has("KILL LIMIT") && q.setup().options.at("points") == "1000"); q.press(Press::Right); CHECK(!has("SCORE LIMIT") && has("KILL LIMIT") && q.setup().options.at("kills") == "10"); q.press(Press::Right); CHECK(has("SCORE LIMIT"));
        to(q, "KILL LIMIT"); q.press(Press::Left); q.press(Press::Left); CHECK(chosen(q.page())->right == "NONE"); to(q, "TIME LIMIT"); q.press(Press::Right); CHECK(chosen(q.page())->right == "15 MINUTES"); to(q, "MODE"); q.press(Press::Right); CHECK(!has("SCORING") && has("KILL LIMIT")); } p.press(Press::Left); CHECK(p.setup().players == 8);
    to(p, "BALANCE"); CHECK(chosen(p.page())->right == "TMB ONLINE"); p.press(Press::Right); CHECK(chosen(p.page())->right == "TAMED" && p.setup().options.at("balance") == "tamed");
    to(p, "DONE"); p.press(Press::Ok); { const Setup &m = f.s.match.setup; CHECK(m.mode == "lms" && m.map == "FREEWAY" && m.players == 8 && m.title == "Me's match! x%s" && m.options.at("balance") == "tamed" && p.at() == At::Lobby); }
    to(p, "START GAME"); CHECK(p.page().help == "WAITING FOR PLAYERS"); p.press(Press::Ok); CHECK(!f.starts); f.s.match.members.push_back({"B", 1, false, {}}); p.press(Press::Ok); CHECK(!f.starts); f.s.match.members[1].ready = true; p.press(Press::Ok); CHECK(f.starts == 1);
    f.s.match.members.push_back({"C", 2, true, {}}); to(p, "GAME SETUP"); p.press(Press::Ok); to(p, "PLAYERS"); p.press(Press::Right); CHECK(p.setup().players == 3); to(p, "DONE"); p.press(Press::Ok); CHECK(f.s.match.setup.players == 3 && p.at() == At::Lobby);
    // Changing the settings while the host is taken away, the match starts, or it ends.
    to(p, "GAME SETUP"); p.press(Press::Ok); f.s.match.host = 1; CHECK((p.page(), p.at() == At::Lobby)); CHECK(p.page().rows[0].left == "READY"); p.press(Press::Ok); CHECK(p.page().rows[0].right == "YES");
    f.s.match.playing = true; CHECK((p.page(), p.at() == At::Playing)); f.s.match.playing = false; CHECK((p.page(), p.at() == At::Lobby));
    // Leaving asks once.
    p.press(Press::Back); CHECK(chosen(p.page())->left == "REALLY LEAVE?" && f.s.where == W::InMatch); p.press(Press::Up); p.press(Press::Down); CHECK(chosen(p.page())->left != "REALLY LEAVE?"); to(p, "LEAVE GAME"); p.press(Press::Ok); p.press(Press::Ok); CHECK(f.s.where == W::Online && (p.page(), p.at() == At::List));
    f.s.where = W::Offline, f.s.notice = "The connection to the server is lost."; CHECK((p.page(), p.at() == At::Connecting) && !p.page().notice.empty()); p.press(Press::Back); CHECK(p.at() == At::Closed);

    // Any buttons in any order with any news from the server: no crash, always a page that can be left.
    std::mt19937 r(3); for (int i = 0; i < 300000; ++i)
    {
        if (r() % 8 == 0) { f.s.where = static_cast<W>(r() % 4), f.s.busy = r() % 2; f.s.list.clear(); for (unsigned k = r() % 5; k--;) add(k + 1, "m", static_cast<int>(r() % 5), r() % 2, r() % 2, r() % 2, r() % 2); if (f.s.where == W::InMatch) f.lobby(s, static_cast<int>(r() % 3)), f.s.match.host = static_cast<int>(r() % 3), f.s.match.playing = r() % 3 == 0; }
        p.press(static_cast<Press>(r() % 8)); p.type(r() % 200); const Page g = p.page(); if (p.at() == At::Closed) p.open();
        if (!g.rows.empty()) CHECK(chosen(g)); CHECK(p.setup().players >= 2 && p.setup().players <= 8);
    }
}
int main() { pickups(), relics(), starts(), chat(), pages(); std::printf(bad ? "%d FAILED\n" : "all well\n", bad); return bad ? 1 : 0; }
