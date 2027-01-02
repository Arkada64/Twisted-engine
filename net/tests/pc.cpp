// One made-up player through everything: server, lobby, link, session. Commands on stdin, what happens on stdout.
//   pc <host:port#certificate> <name>     create <title> | join | start | leave | quit | crash
//   pc lan:<port>[:<percent lost>] <name> the same without a server, on this PC only; also: secret <password> | ready | unready | stop | kick <name> | setup <players>
#include "../chat.h"
#include "../lan.h"
#include "../lobby.h"
#include "../session.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>

using namespace tw::net;
template <class Make> static int play(Make make, const char *name)
{
    std::mutex m; std::unique_ptr<Session> session; std::deque<std::string> lines; bool end = false; std::string secret;
    {
    auto made = make(); auto &lobby = *made;
    lobby.receive = [&](int slot, const uint8_t *d, size_t n) { std::lock_guard l(m); if (session) session->receive(slot, d, n, Link::now()); };
    std::thread([&] { for (std::string s; std::getline(std::cin, s);) { std::lock_guard l(m); lines.push_back(s); } std::lock_guard l(m); end = true; }).detach();
    lobby.connect(name);
    std::string said; std::map<int, int> cars, events; int host = -1, gone = 0; uint64_t told = 0, spoke = 0; std::map<int, bool> in; uint32_t term = 0; Chat chat; size_t spoken = 0;
    for (;;)
    {
        const uint64_t now = Link::now(); const Lobby::State s = lobby.state(); std::string cmd;
        { std::lock_guard l(m); if (!lines.empty()) cmd = lines.front(), lines.pop_front(); else if (end) break; }
        if (cmd.rfind("create ", 0) == 0) lobby.create({cmd.substr(7), "deathmatch", "suburb", 8, true, {{"bots", "1"}}}, secret);
        else if (cmd == "join") { if (s.list.empty()) { lobby.refresh(); std::this_thread::sleep_for(std::chrono::milliseconds(200)); std::lock_guard l(m); lines.push_front("join"); } else lobby.join(s.list[0].id, secret); }
        else if (cmd.rfind("secret", 0) == 0) secret = cmd.size() > 7 ? cmd.substr(7) : ""; else if (cmd == "ready") lobby.ready(true); else if (cmd == "unready") lobby.ready(false); else if (cmd == "stop") lobby.stop(); else if (cmd.rfind("kick ", 0) == 0) lobby.kick(cmd.substr(5));
        else if (cmd.rfind("say ", 0) == 0) { chat.open(true); for (const char c : cmd.substr(4)) chat.key(static_cast<unsigned char>(c), now); chat.key(13, now); }
        else if (cmd.rfind("setup ", 0) == 0) { Setup u = s.match.setup; u.players = std::atoi(cmd.c_str() + 6); lobby.setup(u); }
        else if (cmd == "start") lobby.start(); else if (cmd == "leave") lobby.leave(); else if (cmd == "quit") break; else if (cmd == "crash") std::_Exit(9);
        std::string say = std::to_string(static_cast<int>(s.where)) + " " + s.name + " list " + std::to_string(s.list.size()) + " slot " + std::to_string(s.match.slot) + " host " + std::to_string(s.match.host) + " players " + std::to_string(s.match.members.size()) + " ready " + std::to_string(std::count_if(s.match.members.begin(), s.match.members.end(), [](const Member &x) { return x.ready; })) + (s.match.playing ? " playing" : "") + (s.notice.empty() ? "" : " | " + s.notice);
        if (say != said) std::printf("STATE %s\n", (said = say).c_str());
        const bool match = s.where == Lobby::Where::InMatch;
        {
            std::lock_guard l(m);
            if (!match) session.reset(), host = -1, term = 0, in.clear(), chat.clear(), spoken = 0;
            else if (!session) session = std::make_unique<Session>(s.match.slot, [&](int to, const uint8_t *d, size_t n) { lobby.link().send(to, d, n); });
        }
        if (match)
        {
            std::map<int, bool> now_; for (const auto &p : s.match.members) now_[p.slot] = true;
            { std::vector<int> order; for (const Member &x : s.match.members) order.push_back(x.slot); session->setOrder(order); }
            for (const auto &[k, v] : in) if (!now_.count(k)) session->setPlayer(k, false, now);
            for (const auto &[k, v] : now_) if (!in.count(k)) session->setPlayer(k, true, now);
            in = now_; if (host < 0) session->setHost(host = s.match.host, now); // only at the start: then the players settle it themselves
            if (const uint32_t x = session->term(); x != term) term = x, std::printf("HOST %d\n", session->host());
            if (s.match.playing && session->clockKnown())
            {
                CarState c; c.pos = {static_cast<float>(100 * std::cos(now / 1000.0)), static_cast<float>(100 * std::sin(now / 1000.0)), 5}; c.time = session->clock(now); c.health = 100; c.flags = CarState::Running;
                session->car(static_cast<uint8_t>(s.match.slot), c, now);
                if (now - spoke > 100) { spoke = now; session->event({static_cast<uint8_t>(s.match.slot), ObjectGone{static_cast<uint16_t>(++gone % kObjects)}}, now); }
            }
            for (const auto &w : chat.out()) session->event({static_cast<uint8_t>(s.match.slot), w}, now);
            for (const auto &i : session->poll(now)) if (const auto *w = i.what.index() ? std::get_if<Say>(&std::get<1>(i.what).event) : nullptr) chat.heard(i.from, *w, now); else ++(i.what.index() ? events : cars)[i.from];
            chat.follow(s.match.members, s.match.slot, session->host(), session->alone(now), now);
            { const auto l = chat.lines(100, true, now); for (; spoken < l.size(); ++spoken) std::printf("CHAT %s%s\n", l[spoken].news ? "* " : (l[spoken].name + ": ").c_str(), l[spoken].text.c_str()); }
            if (now - told > 500) { told = now; std::string o = "PLAY"; for (const auto &[k, v] : in) if (k != s.match.slot) o += " " + std::to_string(k) + ":" + std::to_string(cars[k]) + "/" + std::to_string(events[k]) + "/" + (lobby.link().state(k).way == Way::Direct ? "direct" : lobby.link().state(k).way == Way::Relay ? "relay" : lobby.link().state(k).way == Way::Player ? "player" : "none"); std::printf("%s dropped %llu\n", o.c_str(), static_cast<unsigned long long>(session->counters().dropped)); }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    { std::lock_guard l(m); session.reset(); }
    }
    std::puts("BYE");
    std::fflush(stdout);
    std::_Exit(0); // the thread that reads stdin still waits there
}

int main(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0); // Windows knows no line buffering
    if (argc < 3) return 2;
    if (std::string(argv[1]) == "network") return play([] { return std::make_unique<Lan>("test-build"); }, argv[2]); // the real local network
    if (std::string(argv[1]).rfind("lan:", 0) == 0)
    {
        Lan::Options o; o.onlyThisPc = true; unsigned door = 0, loss = 0; std::sscanf(argv[1], "lan:%u:%u", &door, &loss);
        o.door = static_cast<uint16_t>(door), o.test.loss = loss; if (loss) o.test.delay = 20, o.test.jitter = 40;
        return play([&] { return std::make_unique<Lan>("test-build", o); }, argv[2]);
    }
    ServerAddress a;
    if (!ServerAddress::parse(argv[1], a)) return std::puts("bad address"), 2;
    return play([&] { const char *p = std::getenv("TMB_PASS"); return std::make_unique<Lobby>(a, "test-build", p ? p : ""); }, argv[2]);
}
