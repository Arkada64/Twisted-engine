// The whole way a player goes, with the menu's buttons only: LAN, create or join, car, ready, start, play, leave. Two
// players on this PC, without the game. Takes about 25 s.
#include "../online.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>

using namespace tw::net;
static int bad = 0;
#define CHECK(x) do { if (!(x)) std::printf("FAIL %d: %s\n", __LINE__, #x), ++bad; } while (0)

struct Toy : Game
{
    std::array<bool, kCars> in{}; std::array<Vec, kCars> at{}; std::array<float, kCars> speed{}; std::array<uint16_t, kCars> kind{}; int starts = 0, ends = 0; bool loading = false, on = false; uint64_t ready = 0;
    unsigned slow = 300; std::atomic<bool> tame{false}; void tamed(bool b) override { tame = b; }
    bool start(const std::array<Car, kCars> &c, int, const std::string &, const std::string &) override { ++starts, loading = true; for (int i = 0; i < kCars; ++i) { CHECK(Match::isKind(c[i].kind)); in[i] = true, kind[i] = c[i].kind; } return true; }
    void hold(bool) override {}
    void end() override { ++ends, loading = on = false, in.fill(false); }
    void add(int i, uint16_t k, Owner) override { CHECK(!in[i] && kind[i] == k); in[i] = true; }
    void remove(int i) override { CHECK(in[i]); in[i] = false; }
    void owner(int, Owner) override {}
    CarState read(int i) override { CarState s; s.pos = at[i], s.speed = speed[i], s.health = 100, s.flags = CarState::Visible; return s; }
    Vec place(int i) override { return at[i]; }
    float heading(int) override { return 0; }
    void show(int, const CarState &) override {}
    void steer(int i, float, float s) override { speed[i] = s; }
    void move(int i, Vec to, float) override { at[i] = to; }
    void jump(int i, Vec to, float) override { at[i] = to; }
    void fresh(int i, Vec to, float) override { at[i] = to; }
    void drive() { for (int i = 0; i < kCars; ++i) at[i].y += speed[i]; }
    void blowUp(int) override {}
    void hurt(int, int, float) override {}
    void heal(int, float) override {}
    void fire(int, const Shot &, bool) override {}
    void change(int, const ShotChange &) override {}
    void pickup(int, bool, int) override {}
    void give(int, int) override {}
    void relic(int, int) override {}
    void relicAt(int, int, Vec, float) override {}
    void breakObject(int) override {}
};


template <class F> static bool soon(F f, int ms = 8000) { for (int i = 0; i < ms / 20; ++i) { if (f()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(20)); } return false; }

struct Pc // like the game: the page while the menu is there, steps while a match runs, nothing while it loads
{
    Toy game; std::unique_ptr<Online> online; Room *room = nullptr; int attached = 0; std::mutex m; std::string hud; Hud::Want wants; Page shown; bool open = false, busy = false; std::deque<std::pair<int, int>> todo; std::atomic<bool> stop{false}, playing{false}; std::atomic<int> cars{0}; std::thread t;
    Pc(const std::string &name, unsigned slow, const std::string &maps, uint16_t door, bool alone = false)
    {
        game.slow = slow; Online::Settings s; s.name = name, s.maps = maps, s.lanDoor = door, s.onlyThisPc = true, s.alone = alone;
        online = std::make_unique<Online>(s, game, [this](Room *r) { room = r, ++attached; }); t = std::thread([this] { run(); });
    }
    void run()
    {
        while (!stop)
        {
            if (game.loading) std::this_thread::sleep_for(std::chrono::milliseconds(game.slow)), game.loading = false, game.on = true;
            if (game.on) { Room *r = room; r->frame(Link::now()), r->before(Link::now()); if (game.on) { std::deque<std::pair<int, int>> now; { std::lock_guard l(m); now.swap(todo); } Hud &h = online->hud(); for (const auto &[what, key] : now) { if (what == 8) h.menu(); else if (what == 1) h.type(*r, static_cast<char32_t>(key), Link::now()); else if (what == 0) h.press(*r, static_cast<Press>(key)); } std::string all; for (const Hud::Text &x : h.draw(*r, Link::now())) { CHECK(x.text.size() <= 80 && x.y >= 0 && x.y < 470); all += x.text + "\n"; } { std::lock_guard l(m); hud = all, wants = h.wanted(*r); } int n = 0; for (const bool b : game.in) n += b; cars = n; r->after(Link::now()); } }
            else
            {
                std::deque<std::pair<int, int>> now; { std::lock_guard l(m); now.swap(todo); }
                for (const auto &[what, key] : now) { if (what == 9) { online->open(key), open = true; continue; } if (open) what ? online->type(static_cast<char32_t>(key)) : online->press(static_cast<Press>(key)); }
                Page p; if (open && !online->page(p)) open = false; std::lock_guard l(m); shown = p; if (open) shown.busy = false; busy = open;
            }
            playing = game.on; std::this_thread::sleep_for(std::chrono::milliseconds(8));
        }
    }
    void give(int what, int key) { { std::lock_guard l(m); todo.push_back({what, key}); } std::this_thread::sleep_for(std::chrono::milliseconds(60)); }
    bool says(const std::string &s) { std::lock_guard l(m); return hud.find(s) != std::string::npos; }
    Hud::Want want() { std::lock_guard l(m); return wants; }
    Page page() { std::lock_guard l(m); return shown; }
    void press(Press p) { { std::lock_guard l(m); todo.push_back({0, static_cast<int>(p)}); } std::this_thread::sleep_for(std::chrono::milliseconds(40)); }
    void choose(bool lan) { std::lock_guard l(m); todo.push_back({9, lan}); }
    bool to(const std::string &left) { for (int i = 0; i < 30; ++i) { for (const Row &r : page().rows) if (r.chosen && r.left.rfind(left, 0) == 0) return true; press(Press::Down); } std::printf("no row %s\n", left.c_str()); return false; }
    bool ok(const std::string &left) { const bool r = to(left); press(Press::Ok); return r; }
    bool has(const std::string &left) { const Page p = page(); return std::any_of(p.rows.begin(), p.rows.end(), [&](const Row &r) { return r.left.rfind(left, 0) == 0; }); }
    void end() { if (t.joinable()) stop = true, t.join(); online.reset(); }
    ~Pc() { end(); }
};

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const std::string maps = (std::filesystem::temp_directory_path() / "tw-test-maps").string(); std::filesystem::create_directories(maps);
    { std::ofstream f(maps + "/SUBURB.json"); f << "{\"online\":{\"pickups\":[{\"kind\":1,\"pos\":[0,0,0]},{\"kind\":8,\"pos\":[900,0,0]}],\"starts\":[0,1,2,3,4,5,6,7],\"drop_spots\":[],\"start_points\":["; for (int i = 0; i < 8; ++i) f << (i ? "," : "") << "{\"pos\":[" << i * 500 << ",100,0],\"links\":[" << (i + 1) % 8 << "]}"; f << "]}}"; }
    { std::ofstream f(maps + "/respawn_online.json"); std::string l; for (int i = 0; i < 18; ++i) l += i ? ",20" : "20"; f << "{\"SUBURB\":{\"min\":[" << l << "],\"max\":[" << l << "]}}"; }
    const auto door = static_cast<uint16_t>(20000 + Link::now() % 20000);
    {
        Pc a("Ann", 300, maps, door), b("Bob", 1500, maps, door);
        a.choose(false); CHECK(soon([&] { return a.page().notice == "THERE IS NO SERVER YET"; })); a.press(Press::Back); CHECK(soon([&] { std::lock_guard l(a.m); return !a.busy; }));
        a.choose(true), b.choose(true); CHECK(soon([&] { return a.has("HOST NEW GAME") && b.has("HOST NEW GAME"); }));
        CHECK(a.ok("HOST NEW GAME") && a.ok("CREATE GAME")); CHECK(soon([&] { return a.has("START"); })); CHECK(a.ok("GAME SETUP") && a.to("BALANCE")); a.press(Press::Right); CHECK(a.ok("DONE")); CHECK(soon([&] { return a.has("START") && a.page().info[5].second == "TAMED"; }));
        CHECK(soon([&] { b.press(Press::Refresh); return b.has("Ann's match"); })); CHECK(b.ok("Ann's match")); CHECK(soon([&] { return b.has("READY") && a.page().people.size() == 2; }));
        CHECK(b.to("SELECT CAR")); b.press(Press::Right); CHECK(b.page().rows[1].right == "YELLOW JACKET"); CHECK(a.to("SELECT CAR")); a.press(Press::Left); CHECK(a.page().rows[1].right == "MINION"); a.press(Press::Left); CHECK(a.page().rows[1].right == "MANSLAUGHTER");
        CHECK(a.page().look == Look::Lobby && a.page().info.size() == 7 && a.page().info[5].second == "TAMED"); CHECK(soon([&] { const auto p = a.page().people; return p.size() == 2 && p[1].cols.size() == 2 && !p[1].cols[1].empty() && p[1].cols[0] == "YELLOW JACKET"; }));
        for (const char c : std::string("hello")) b.give(1, c); CHECK(b.page().say == "hello"); b.press(Press::Ok); CHECK(b.page().say.empty() && !b.game.starts && soon([&] { for (const Spoken &s : a.page().chat) if (s.who == "Bob" && s.text == "hello" && !s.own) return true; return false; }));
        CHECK(a.ok("START")); CHECK(!a.game.starts); CHECK(b.ok("READY")); CHECK(soon([&] { for (const Row &r : a.page().people) if (r.right == "READY") return true; return false; }));
        CHECK(a.ok("START")); CHECK(soon([&] { return a.playing && b.playing; }, 12000)); std::this_thread::sleep_for(std::chrono::milliseconds(1200));
        CHECK(a.game.tame.load() && b.game.tame.load()); CHECK(a.cars == 3 && b.cars == 3 && a.game.starts == 1 && b.game.starts == 1); CHECK(a.game.kind[0] == 0x1C0 && b.game.kind[0] == 0x1C0 && a.game.kind[1] == 0x40);
        // Words on the picture, chat and the menu.
        CHECK(a.says("YOU 0") && a.says("Bob") && a.says("9:5") && a.want() == Hud::Want{}); b.give(1, 't'); CHECK(b.want() == (Hud::Want{false, true}) && b.says("SAY: _")); for (const char c : std::string("hi %s all")) b.give(1, c); CHECK(b.says("SAY: hi %s all_")); b.give(1, 13); CHECK(b.want() == Hud::Want{} && soon([&] { return a.says("Bob: hi %s all"); }));
        b.give(8, 0); CHECK(b.want() == (Hud::Want{true, true}) && b.says("LEAVE") && !b.says("END THE MATCH")); b.give(1, 27); CHECK(!b.says("LEAVE"));
        // The host ends it for all; both are in the lobby again and play once more. Then one leaves by the menu and comes back into the running match.
        a.give(8, 0); a.give(0, int(Press::Down)); a.give(0, int(Press::Down)); CHECK(a.says("END THE MATCH")); a.give(0, int(Press::Ok)); CHECK(soon([&] { return !a.playing && !b.playing && b.has("READY") && a.has("START"); }));
        CHECK(b.ok("READY")); CHECK(soon([&] { for (const Row &r : a.page().people) if (r.right == "READY") return true; return false; })); CHECK(a.ok("START")); CHECK(soon([&] { return a.playing && b.playing; }, 12000)); CHECK(a.game.starts == 2 && a.game.ends == 1);
        b.give(8, 0); b.give(0, int(Press::Down)); b.give(0, int(Press::Ok)); CHECK(soon([&] { return !b.playing && b.has("HOST NEW GAME"); })); CHECK(a.playing && soon([&] { return a.says("Bob left"); }));
        CHECK(soon([&] { b.press(Press::Refresh); return b.has("Ann's match"); })); CHECK(b.ok("Ann's match")); CHECK(soon([&] { return b.playing.load(); }, 12000)); std::this_thread::sleep_for(std::chrono::milliseconds(800));
        // The guest's program is closed in the middle of the match: the other one plays on.
        b.end(); CHECK(b.attached >= 2 && b.room == nullptr); std::this_thread::sleep_for(std::chrono::milliseconds(1500)); CHECK(a.playing);
    }
    {
        // Alone, for a test with one PC: two bots come along. Leaving the page closes everything.
        Pc c("Cat", 200, maps, static_cast<uint16_t>(door + 8), true); c.choose(true); CHECK(soon([&] { return c.has("HOST NEW GAME"); })); CHECK(c.ok("HOST NEW GAME") && c.ok("CREATE GAME")); CHECK(soon([&] { return c.has("START"); }));
        CHECK(c.ok("START")); CHECK(soon([&] { return c.playing && c.cars == 3; }));
    }
    {
        Pc d("Dan", 200, maps, static_cast<uint16_t>(door + 16)); for (int i = 0; i < 6; ++i) { d.choose(true); CHECK(soon([&] { return d.has("HOST NEW GAME"); })); if (i % 2) { CHECK(d.ok("HOST NEW GAME") && d.ok("CREATE GAME")); CHECK(soon([&] { return d.has("LEAVE"); })); CHECK(d.ok("LEAVE")); d.press(Press::Ok); CHECK(soon([&] { return d.has("HOST NEW GAME"); })); } d.press(Press::Back); CHECK(soon([&] { std::lock_guard l(d.m); return !d.busy; })); }
    }
    std::printf(bad ? "%d FAILED\n" : "all well\n", bad); return bad ? 1 : 0;
}
