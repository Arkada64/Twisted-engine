// From the lobby into the match and back with real connections on this PC (Lan), without the game. Takes about 25 s.
#include "../lan.h"
#include "../room.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>

using namespace tw::net;
static int bad = 0;
#define CHECK(x) do { if (!(x)) std::printf("FAIL %d: %s\n", __LINE__, #x), ++bad; } while (0)

struct Toy : Game
{
    std::array<bool, kCars> in{}; std::array<Vec, kCars> at{}; std::array<float, kCars> speed{}; std::array<uint16_t, kCars> kind{}; int starts = 0, ends = 0; bool loading = false, on = false; uint64_t ready = 0;
    unsigned slow = 300;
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

struct Pc
{
    Lan lan; Toy game; std::unique_ptr<Room> room; std::atomic<bool> stop{false}, ready{false}, host{false}; std::atomic<int> cars{0}, stage{0}, people{0}, drives{0}; std::atomic<bool> isHost{false}; std::thread t; std::mutex m; std::string chat;
    Pc(const std::string &name, uint16_t kind, unsigned slow, const std::string &maps, uint16_t door) : lan("test", [&] { Lan::Options o; o.onlyThisPc = true, o.door = door; return o; }())
    {
        game.slow = slow; Room::Options o; o.maps = maps; room = Room::of(lan, game, o); room->car(kind); lan.connect(name);
        t = std::thread([this] { run(); });
    }
    void run()
    {
        while (!stop)
        {
            const uint64_t now = Link::now(); room->frame(now);
            if (game.loading) { std::this_thread::sleep_for(std::chrono::milliseconds(game.slow)); game.loading = false, game.on = true; } // the game draws nothing meanwhile
            if (game.on) { room->before(Link::now()); if (room->match()) game.speed[static_cast<size_t>(room->lobby().match.slot)] = 2; game.drive(); room->after(Link::now()); }
            stage = static_cast<int>(room->stage()); int n = 0; for (const bool b : game.in) n += b; cars = n; people = static_cast<int>(room->lobby().match.members.size()); drives = room->driving(); isHost = room->match() && (room->match()->owner(7) == Owner::MyBot);
            { std::lock_guard l(m); chat.clear(); for (const auto &x : room->chat().lines(50, true, now)) chat += x.text + "\n"; }
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
    }
    void end() { if (t.joinable()) stop = true, t.join(); }
    ~Pc() { end(); lan.leave(); }
    bool is(Room::Stage s) const { return stage == static_cast<int>(s); }
};
template <class F> static bool soon(F f, int ms = 8000) { for (int i = 0; i < ms / 20; ++i) { if (f()) return true; std::this_thread::sleep_for(std::chrono::milliseconds(20)); } return false; }

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const std::string maps = (std::filesystem::temp_directory_path() / "tw-test-maps").string(); std::filesystem::create_directories(maps);
    { std::ofstream f(maps + "/SUBURB.json"); f << "{\"online\":{\"pickups\":[{\"kind\":1,\"pos\":[0,0,0]},{\"kind\":8,\"pos\":[900,0,0]}],\"starts\":[0,1,2,3,4,5,6,7],\"drop_spots\":[],\"start_points\":["; for (int i = 0; i < 8; ++i) f << (i ? "," : "") << "{\"pos\":[" << i * 500 << ",100,0],\"links\":[" << (i + 1) % 8 << "]}"; f << "]}}"; }
    { std::ofstream f(maps + "/respawn_online.json"); std::string l; for (int i = 0; i < 18; ++i) l += i ? ",20" : "20"; f << "{\"SUBURB\":{\"min\":[" << l << "],\"max\":[" << l << "]}}"; }
    const auto door = static_cast<uint16_t>(20000 + Link::now() % 20000);
    auto a = std::make_unique<Pc>("Ann", 0x20, 300, maps, door), b = std::make_unique<Pc>("Bob", 0x40, 2500, maps, door); // Bob's PC loads slowly
    CHECK(soon([&] { return a->lan.state().where == Lobby::Where::Online && b->lan.state().where == Lobby::Where::Online; }));
    Setup s; s.title = "test", s.mode = "deathmatch", s.map = "suburb"; a->lan.create(s);
    CHECK(soon([&] { b->lan.refresh(); return !b->lan.state().list.empty(); })); b->lan.join(b->lan.state().list.at(0).id);
    CHECK(soon([&] { return a->people == 2 && b->people == 2; })); CHECK(a->is(Room::Stage::Lobby) && b->is(Room::Stage::Lobby));
    b->lan.ready(true); CHECK(soon([&] { const auto m = a->lan.state().match.members; return std::any_of(m.begin(), m.end(), [](const Member &x) { return x.name == "Bob" && x.ready; }); }));
    a->lan.start(); CHECK(soon([&] { return a->is(Room::Stage::Playing); })); CHECK(soon([&] { return b->is(Room::Stage::Playing); }));
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    // Two people: one bot. Ann is still the host although Bob's PC was silent while loading, and the other way round.
    CHECK(a->cars == 3 && b->cars == 3 && a->isHost && !b->isHost && b->game.starts == 1);
    { std::lock_guard l(b->m); CHECK(b->chat.find("migrating") == std::string::npos); }
    CHECK(b->game.kind[0] == 0x20 && a->game.kind[1] == 0x40);
    { const int x = 1; a->end(), b->end(); const float off = std::fabs(a->game.at[x].y - b->game.at[x].y); CHECK(off < 60); CHECK(b->game.at[x].y > 200); a->stop = b->stop = false; a->t = std::thread([p = a.get()] { p->run(); }); b->t = std::thread([p = b.get()] { p->run(); }); }
    // Cid comes while it runs; with three there are no bots.
    auto c = std::make_unique<Pc>("Cid", 0x60, 800, maps, door);
    CHECK(soon([&] { c->lan.refresh(); return !c->lan.state().list.empty(); })); c->lan.join(c->lan.state().list.at(0).id);
    CHECK(soon([&] { return c->is(Room::Stage::Playing); })); CHECK(soon([&] { return a->cars == 3 && b->cars == 3 && c->cars == 3; })); CHECK(b->game.in[2] && !b->game.in[7] && a->game.kind == b->game.kind && b->game.kind == c->game.kind && c->drives == b->game.kind[2]); // the car of his slot
    // The host goes: the others play on.
    a->end(); a.reset(); CHECK(soon([&] { return b->people == 2 && c->people == 2; })); CHECK(soon([&] { return b->cars == 3 && c->cars == 3 && b->isHost != c->isHost; })); CHECK(b->is(Room::Stage::Playing) && c->is(Room::Stage::Playing) && !b->game.in[0]);
    { std::lock_guard l(c->m); CHECK(c->chat.find("Bob is the new host") != std::string::npos); }
    // Back to the lobby, and once more.
    CHECK(soon([&] { const auto m = b->lan.state().match; return m.isHost(); })); b->lan.stop(); CHECK(soon([&] { return b->is(Room::Stage::Lobby) && c->is(Room::Stage::Lobby); })); CHECK(b->game.ends == 1 && c->game.ends == 1);
    c->lan.ready(true); std::this_thread::sleep_for(std::chrono::milliseconds(500)); b->lan.start(); CHECK(soon([&] { return b->is(Room::Stage::Playing) && c->is(Room::Stage::Playing); })); CHECK(b->game.starts == 2);
    c->lan.leave(); CHECK(soon([&] { return c->is(Room::Stage::Out); })); CHECK(c->game.ends == 2); CHECK(soon([&] { return b->people == 1 && b->cars == 3; })); // alone: two bots
    b->end(); c->end(); b.reset(), c.reset();
    std::filesystem::remove_all(maps);
    std::puts(bad ? "something is wrong" : "all well");
    return bad != 0;
}
