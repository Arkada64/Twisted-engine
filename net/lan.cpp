#include "lan.h"
#include "json.h"
#include "pages.h"

#include <algorithm>
#include <chrono>
#include <random>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using socklen = int;
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
using socklen = socklen_t;
#endif

namespace tw::net
{
    namespace
    {
        // Outside the link: "TWL1", 1 = signed, 16 bytes signature, JSON. Inside: 0xFE, JSON.
        constexpr size_t kHead = 21, kMost = 1200;
        constexpr uint8_t kLobby = 0xFE;
        constexpr int kDoors = 4;
        constexpr uint64_t kQuiet = 12000, kTakeOver = 8000;

        Key randomKey() { std::random_device r; Key k; for (auto &b : k) b = static_cast<uint8_t>(r()); return k; }
        std::string hex(const uint8_t *b, size_t n) { static const char *d = "0123456789abcdef"; std::string s; for (size_t i = 0; i < n; ++i) s += d[b[i] >> 4], s += d[b[i] & 15]; return s; }
        bool unhex(const std::string &s, Key &k)
        {
            if (s.size() != 32) return false;
            for (size_t i = 0; i < 32; ++i)
            {
                const char c = s[i]; const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
                if (v < 0) return false;
                k[i / 2] = static_cast<uint8_t>(i % 2 ? k[i / 2] | v : v << 4);
            }
            return true;
        }
        // Slow on purpose: guessing passwords from recorded packets should take time.
        Key passwordKey(const std::string &p)
        {
            std::array<uint8_t, 32> h{};
            for (int i = 0; i < 20000; ++i) { Sha256 s; s.add("twisted lan", 11), s.add(h.data(), h.size()), s.add(p.data(), p.size()), h = s.done(); }
            Key k; std::copy_n(h.begin(), k.size(), k.begin()); return k;
        }
        Key mix(const Key &key, const Key &with, const std::string &words)
        {
            const auto h = hmac(with, "key", 3, words.data(), words.size()); Key r;
            for (size_t i = 0; i < r.size(); ++i) r[i] = key[i] ^ h[i];
            return r;
        }
        void shut(intptr_t s)
        {
#ifdef _WIN32
            closesocket(static_cast<SOCKET>(s));
#else
            ::close(static_cast<int>(s));
#endif
        }
        intptr_t udp(uint32_t ip, uint16_t port)
        {
#ifdef _WIN32
            static const bool once = [] { WSADATA d; return WSAStartup(MAKEWORD(2, 2), &d) == 0; }(); (void)once;
            const SOCKET s = ::socket(AF_INET, SOCK_DGRAM, 0);
            if (s == INVALID_SOCKET) return -1;
            u_long on = 1; ioctlsocket(s, FIONBIO, &on);
            DWORD off = 0, got = 0; WSAIoctl(s, _WSAIOW(IOC_VENDOR, 12), &off, sizeof off, nullptr, 0, &got, nullptr, nullptr);
            const int alone = 1; setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char *>(&alone), sizeof alone);
#else
            const int s = ::socket(AF_INET, SOCK_DGRAM, 0);
            if (s < 0) return -1;
            fcntl(s, F_SETFL, O_NONBLOCK);
#endif
            const int yes = 1; setsockopt(s, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char *>(&yes), sizeof yes);
            sockaddr_in a{}; a.sin_family = AF_INET, a.sin_port = htons(port), a.sin_addr.s_addr = htonl(ip);
            if (bind(s, reinterpret_cast<sockaddr *>(&a), sizeof a)) { shut(static_cast<intptr_t>(s)); return -1; }
            return static_cast<intptr_t>(s);
        }
        std::string cleanName(const std::string &s)
        {
            std::string r;
            for (const char c : s) if (r.size() < 16 && (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-')) r += c;
            return r.size() < 3 ? "Player" : r;
        }
        std::string number(uint64_t n) { return std::to_string(n); }
    }

    Desk Desk::of(Lan &l, std::string name)
    {
        return {[&l] { return l.state(); }, [&l, name] { l.connect(name); }, [&l] { l.refresh(); }, [&l] { l.leave(); }, [&l] { l.start(); }, [&l] { l.clearNotice(); },
                [&l](const Setup &s, const std::string &p) { l.create(s, p); }, [&l](uint32_t id, const std::string &p) { l.join(id, p); }, [&l](bool on) { l.ready(on); },
                [&l](const Setup &s) { l.setup(s); }, [&l](const std::string &n) { l.kick(n); }};
    }

    Lan::Lan(std::string build, Options options) : build_(std::move(build)), options_(options), secret_(randomKey()), worker_([this] { work(); }) {}
    Lan::~Lan() { { std::lock_guard l(m_); stop_ = true; } worker_.join(); }

    void Lan::add(std::function<void()> job) { std::lock_guard l(m_); if (jobs_.size() < 64) jobs_.push_back(std::move(job)); }
    Lan::State Lan::state() const { std::lock_guard l(m_); return state_; }
    void Lan::clearNotice() { std::lock_guard l(m_); state_.notice.clear(); }
    void Lan::say(const std::string &n) { std::lock_guard l(m_); state_.notice = n; }
    Lan::Person *Lan::person(int slot) { if (room_) for (Person &p : room_->people) if (p.slot == slot) return &p; return nullptr; }

    void Lan::connect(const std::string &name)
    {
        add([this, name]
        {
            if (main_ != -1) return;
            name_ = cleanName(name);
            main_ = udp(options_.onlyThisPc ? 0x7F000001 : 0, 0);
            if (main_ == -1) return say("There is no network.");
            find(Link::now());
        });
    }
    void Lan::refresh() { add([this] { find(Link::now()); }); }

    void Lan::create(const Setup &s, const std::string &password)
    {
        add([this, s, password]
        {
            if (main_ == -1 || room_ || joining_) return;
            Room r;
            std::random_device rd;
            do r.id = rd(); while (!r.id);
            r.key = randomKey(), r.setup = s, r.locked = !password.empty(), r.password = passwordKey(password);
            r.setup.players = std::clamp(s.players, 2, kMaxPlayers);
            r.people.push_back({name_, 0, false, {}, "", "", "", Link::now()});
            room_ = r;
            std::string error;
            if (stateText().size() > kMost - 600) error = "The match has too many settings."; // room for seven more players
            else if (!openDoor()) error = "Other programs use the ports for matches in the network.";
            else openLink(r, error);
            if (!error.empty()) out(error);
            thrown_.clear(), wants_ = false;
        });
    }
    void Lan::join(uint32_t id, const std::string &password)
    {
        add([this, id, password]
        {
            const auto f = found_.find(id);
            if (main_ == -1 || room_ || joining_) return;
            if (f == found_.end()) return say("The match is over.");
            const Key n = randomKey();
            joining_ = Joining{id, f->second.door, passwordKey(password), hex(n.data(), n.size()), "", Link::now(), 0};
        });
    }
    void Lan::ready(bool on) { add([this, on] { wants_ = on; if (Person *p = room_ ? person(room_->slot) : nullptr) p->ready = on, told_ = 0; }); }
    void Lan::setup(const Setup &s)
    {
        add([this, s]
        {
            if (!host() || room_->playing) return;
            const Setup old = room_->setup;
            room_->setup = s, room_->setup.players = std::clamp(s.players, std::max(2, static_cast<int>(room_->people.size())), kMaxPlayers);
            if (stateText().size() > kMost) { room_->setup = old; return say("The match has too many settings."); }
            for (Person &p : room_->people) p.ready = false;
            wants_ = false, ++room_->round, ++room_->version, told_ = 0;
        });
    }
    void Lan::start()
    {
        add([this]
        {
            if (!host() || room_->playing) return;
            if (room_->people.size() < 2 && !options_.alone) return say("It takes two players.");
            room_->playing = true, ++room_->version, told_ = 0;
        });
    }
    void Lan::stop()
    {
        add([this]
        {
            if (!host() || !room_->playing) return;
            for (Person &p : room_->people) p.ready = false;
            room_->playing = false, wants_ = false, ++room_->round, ++room_->version, told_ = 0;
        });
    }
    void Lan::kick(const std::string &name)
    {
        add([this, name]
        {
            if (!host()) return;
            for (const Person &p : room_->people)
                if (p.name == name && p.slot != room_->slot)
                {
                    for (int i = 0; i < 3; ++i) tell(p.slot, "{\"t\":\"out\"}");
                    // A host who took over does not know what name he came with: his own name without "-2".
                    std::string own = p.name;
                    if (const size_t d = own.rfind('-'); d != std::string::npos && d + 2 == own.size() && own[d + 1] >= '2' && own[d + 1] <= '9') own.resize(d);
                    thrown_.insert(p.asked.empty() ? number(p.address.ip) + "/" + own : p.asked);
                    remove(p.slot);
                    return;
                }
        });
    }
    void Lan::leave()
    {
        add([this]
        {
            joining_.reset();
            if (!room_) return;
            const bool wasHost = host();
            const int self = room_->slot;
            if (wasHost && room_->people.size() > 1)
            {
                std::erase_if(room_->people, [&](const Person &p) { return p.slot == self; });
                room_->host = room_->people[0].slot, ++room_->term, ++room_->version;
            }
            const std::string bye = wasHost ? stateText() : "{\"t\":\"bye\"}";
            for (int i = 0; i < 5 && room_->people.size() + !wasHost > 1; ++i)
            {
                if (wasHost) { for (const Person &p : room_->people) tell(p.slot, bye); } else tell(room_->host, bye);
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            out("");
            find(Link::now());
        });
    }

    // ---- our networks

    void Lan::networks(uint64_t now)
    {
        if (looked_ && now - looked_ < 10000) return;
        looked_ = now;
        nets_ = {{0x7F000001, 0xFF000000}};
        if (options_.onlyThisPc) return;
#ifdef _WIN32
        INTERFACE_INFO info[32]; DWORD got = 0;
        if (main_ != -1 && !WSAIoctl(static_cast<SOCKET>(main_), SIO_GET_INTERFACE_LIST, nullptr, 0, info, sizeof info, &got, nullptr, nullptr))
            for (DWORD i = 0; i < got / sizeof(INTERFACE_INFO); ++i)
                if ((info[i].iiFlags & IFF_UP) && !(info[i].iiFlags & IFF_LOOPBACK))
                    nets_.push_back({ntohl(info[i].iiAddress.AddressIn.sin_addr.s_addr), ntohl(info[i].iiNetmask.AddressIn.sin_addr.s_addr)});
#else
        ifaddrs *all = nullptr;
        if (getifaddrs(&all)) return;
        for (const ifaddrs *i = all; i; i = i->ifa_next)
            if (i->ifa_addr && i->ifa_netmask && i->ifa_addr->sa_family == AF_INET && (i->ifa_flags & IFF_UP) && !(i->ifa_flags & IFF_LOOPBACK) && nets_.size() < 32)
                nets_.push_back({ntohl(reinterpret_cast<sockaddr_in *>(i->ifa_addr)->sin_addr.s_addr), ntohl(reinterpret_cast<sockaddr_in *>(i->ifa_netmask)->sin_addr.s_addr)});
        freeifaddrs(all);
#endif
        std::erase_if(nets_, [](const Net &n) { return !n.ip || n.mask < 0xFF000000; }); // no mask, or half the internet
    }
    bool Lan::local(uint32_t ip) const { for (const Net &n : nets_) if ((ip & n.mask) == (n.ip & n.mask)) return true; return false; }

    void Lan::find(uint64_t now)
    {
        if (main_ == -1) return;
        networks(now);
        called_ = now;
        for (const Net &n : nets_)
        {
            const uint32_t to = n.ip == 0x7F000001 ? n.ip : n.ip | ~n.mask;
            for (int i = 0; i < kDoors; ++i) post(main_, {to, static_cast<uint16_t>(options_.door + i)}, nullptr, "{\"t\":\"find\"}");
        }
    }
    bool Lan::openDoor()
    {
        if (door_ != -1) return true;
        for (int i = 0; i < kDoors && door_ == -1; ++i) door_ = udp(options_.onlyThisPc ? 0x7F000001 : 0, static_cast<uint16_t>(options_.door + i));
        return door_ != -1;
    }
    void Lan::closeDoor() { if (door_ != -1) shut(door_); door_ = -1; }

    void Lan::post(intptr_t socket, Endpoint to, const Key *key, const std::string &json)
    {
        if (socket == -1 || json.size() > kMost) return;
        Bytes b(kHead + json.size());
        std::memcpy(b.data(), "TWL1", 4), std::memcpy(&b[kHead], json.data(), json.size());
        if (key) { const auto h = hmac(*key, "join", 4, json.data(), json.size()); b[4] = 1; std::memcpy(&b[5], h.data(), 16); }
        sockaddr_in a{}; a.sin_family = AF_INET, a.sin_port = htons(to.port), a.sin_addr.s_addr = htonl(to.ip);
#ifdef _WIN32
        const auto s = static_cast<SOCKET>(socket);
#else
        const auto s = static_cast<int>(socket);
#endif
        sendto(s, reinterpret_cast<const char *>(b.data()), static_cast<int>(b.size()), 0, reinterpret_cast<sockaddr *>(&a), sizeof a);
    }

    // ---- before somebody is in

    void Lan::outside(intptr_t socket, const uint8_t *b, size_t n, Endpoint from, uint64_t now)
    {
        if (n < kHead + 2 || n > kHead + kMost || std::memcmp(b, "TWL1", 4) || !local(from.ip)) return;
        const std::string plain(reinterpret_cast<const char *>(b) + kHead, n - kHead);
        Json j;
        if (!Json::parse(plain, j)) return;
        if (socket == door_) return asked(j, plain, b[4] == 1 ? b + 5 : nullptr, from, now);
        const std::string t = j["t"].text;
        if (t == "match" && !room_)
        {
            const auto id = static_cast<uint32_t>(j["id"].whole(1, 0xFFFFFFFFll, 0));
            const auto f = found_.find(id);
            if (!id || (f == found_.end() && found_.size() >= 100)) return;
            if (f != found_.end() && f->second.door.ip != from.ip && from.ip >> 24 == 127) return; // the other way has the address that others can use too
            Listed l{id, readSetup(j["setup"]), j["host"].words(24), static_cast<int>(j["players"].whole(0, 8, 0)), j["playing"].yes(), j["locked"].yes(), j["build"].text == build_};
            found_[id] = {l, from, now};
        }
        if (!joining_ || from != joining_->door || j["r"].text != joining_->nonce) return;
        if (t == "cookie" && joining_->cookie.empty()) joining_->cookie = j["n"].words(64), joining_->sent = 0;
        else if (t == "no") { const std::string why = j["why"].words(200); out(why.empty() ? "The host said no." : why); }
        else if (t == "in" && b[4] == 1)
        {
            const auto h = hmac(joining_->password, "join", 4, plain.data(), plain.size());
            Key key; Room r;
            if (std::memcmp(h.data(), b + 5, 16) || !unhex(j["key"].text, key)) return;
            r.id = joining_->id, r.key = mix(key, joining_->password, joining_->nonce + joining_->cookie);
            r.slot = static_cast<int>(j["slot"].whole(0, kMaxPlayers - 1, -1)), r.host = static_cast<int>(j["host"].whole(0, kMaxPlayers - 1, -1));
            r.password = joining_->password, r.locked = j["locked"].yes(), r.term = 0, r.version = 0, r.round = 0;
            const auto port = static_cast<uint16_t>(j["port"].whole(1, 65535, 0));
            if (r.slot < 0 || r.host < 0 || r.slot == r.host || !port) return;
            r.people.push_back({"", r.host, false, {from.ip, port}, "", "", "", now});
            r.people.push_back({name_, r.slot, false, {}, "", "", "", now});
            std::string error;
            joining_.reset(), wants_ = false;
            if (!openLink(r, error)) return out(error);
            room_ = r;
            linkUp();
        }
    }

    // At the door of our own match.
    void Lan::asked(const Json &j, const std::string &plain, const uint8_t *mac, Endpoint from, uint64_t now)
    {
        if (!host()) return;
        Room &r = *room_;
        const std::string t = j["t"].text, nonce = j["r"].words(32);
        const auto cookie = [&] { const std::string a = from.text() + "/" + nonce; const auto h = hmac(secret_, "c", 1, a.data(), a.size()); return hex(h.data(), 16); };
        const auto no = [&](const char *why) { post(door_, from, nullptr, "{\"t\":\"no\",\"r\":" + Json::quote(nonce) + ",\"why\":" + Json::quote(why) + "}"); };
        if (t == "find")
        {
            const Person *h = person(r.host);
            post(door_, from, nullptr, "{\"t\":\"match\",\"id\":" + number(r.id) + ",\"setup\":" + writeSetup(r.setup) + ",\"host\":" + Json::quote(h ? h->name : "") + ",\"players\":" + number(r.people.size()) +
                                           ",\"playing\":" + (r.playing ? "true" : "false") + ",\"locked\":" + (r.locked ? "true" : "false") + ",\"build\":" + Json::quote(build_) + "}");
            return;
        }
        if (nonce.size() != 32 || j["id"].whole(0, 0xFFFFFFFFll, 0) != r.id) return;
        // The cookie shows that he really is at this address, before anything is done for him.
        if (t == "hello") return post(door_, from, nullptr, "{\"t\":\"cookie\",\"r\":" + Json::quote(nonce) + ",\"n\":\"" + cookie() + "\"}");
        if (t != "join" || j["n"].text != cookie()) return;
        if (now - wrongSince_ > 10000) wrongSince_ = now, wrong_ = 0;
        if (wrong_ >= 10) return no("Too many wrong passwords. Wait a moment.");
        const auto h = hmac(r.password, "join", 4, plain.data(), plain.size());
        if (!mac || std::memcmp(h.data(), mac, 16)) { ++wrong_; return no("Wrong password."); }
        for (const Person &p : r.people) if (p.nonce == nonce) return post(door_, from, &r.password, p.answer); // our answer got lost
        if (j["build"].text != build_) return no("The host has another version of the game.");
        std::string name = cleanName(j["name"].text);
        const std::string asked = number(from.ip) + "/" + name;
        if (thrown_.count(asked)) return no("The host has removed you from this match.");
        if (static_cast<int>(r.people.size()) >= r.setup.players) return no("The match is full.");
        if (r.playing && !r.setup.lateJoin) return no("The match has already started.");
        const auto used = [&](const std::string &n) { return std::any_of(r.people.begin(), r.people.end(), [&](const Person &p) { return p.name == n; }); };
        for (int i = 2; used(name); ++i) name = cleanName(j["name"].text).substr(0, 14) + "-" + number(static_cast<uint64_t>(i));
        int slot = 0;
        while (person(slot)) ++slot;
        const Key hidden = mix(r.key, r.password, nonce + j["n"].text);
        Person p{name, slot, false, {}, nonce, "", asked, now}; // where his link is, his first packet shows
        p.answer = "{\"t\":\"in\",\"r\":\"" + nonce + "\",\"slot\":" + number(static_cast<uint64_t>(slot)) + ",\"host\":" + number(static_cast<uint64_t>(r.slot)) + ",\"port\":" + number(link_.port()) +
                   ",\"locked\":" + (r.locked ? "true" : "false") + ",\"key\":\"" + hex(hidden.data(), hidden.size()) + "\"}";
        r.people.push_back(p), ++r.version, told_ = 0;
        linkUp();
        post(door_, from, &r.password, p.answer);
    }

    // ---- in a match

    bool Lan::openLink(const Room &r, std::string &error)
    {
        Ticket t;
        t.match = r.id, t.slot = r.slot, t.matchKey = r.key;
        Link::Handler h;
        h.receive = [this](int slot, const uint8_t *d, size_t n)
        {
            if (n && d[0] == kLobby) { std::lock_guard l(m_); if (mail_.size() < 256) mail_.emplace_back(slot, std::string(reinterpret_cast<const char *>(d) + 1, n - 1)); }
            else if (receive) receive(slot, d, n);
        };
        TestNet test = options_.test;
        test.onlyThisPc = options_.onlyThisPc;
        return link_.open(t, 0, h, error, test);
    }
    void Lan::tell(int slot, const std::string &json)
    {
        if (json.size() > kMost) return;
        Bytes b(1 + json.size()); b[0] = kLobby, std::memcpy(&b[1], json.data(), json.size());
        link_.send(slot, b.data(), b.size());
    }
    // Our own address is left out: the others know better where they reach us.
    std::string Lan::stateText() const
    {
        const Room &r = *room_;
        std::string s = "{\"t\":\"state\",\"term\":" + number(r.term) + ",\"version\":" + number(r.version) + ",\"round\":" + number(r.round) + ",\"host\":" + number(static_cast<uint64_t>(r.host)) + ",\"playing\":" + (r.playing ? "true" : "false") +
                        ",\"setup\":" + writeSetup(r.setup) + ",\"people\":[";
        for (const Person &p : r.people)
        {
            Endpoint a = p.address;
            if (a.ip >> 24 == 127 && !options_.onlyThisPc) a.ip = 0; // on the host's own PC: where the host is
            s += (s.back() == '[' ? "" : ",") + ("[" + Json::quote(p.name) + "," + number(static_cast<uint64_t>(p.slot)) + "," + (p.ready ? "true" : "false") + ",\"" + a.text() + "\"]");
        }
        return s + "]}";
    }

    void Lan::linkUp()
    {
        std::map<int, Endpoint> now;
        for (const Person &p : room_->people) if (p.slot != room_->slot) now[p.slot] = p.address;
        for (const auto &[slot, a] : linked_) if (!now.count(slot)) link_.removePlayer(slot);
        for (const auto &[slot, a] : now) if (const auto i = linked_.find(slot); i == linked_.end() || !(i->second == a)) link_.setPlayer(slot, a);
        linked_ = std::move(now);
    }
    void Lan::remove(int slot)
    {
        std::erase_if(room_->people, [&](const Person &p) { return p.slot == slot; });
        ++room_->version, told_ = 0;
        linkUp();
    }

    bool Lan::takeState(const Json &j, int from)
    {
        Room &r = *room_;
        const auto term = static_cast<uint32_t>(j["term"].whole(1, 1ll << 30, 0)), version = static_cast<uint32_t>(j["version"].whole(1, 1ll << 30, 0));
        const int host = static_cast<int>(j["host"].whole(0, kMaxPlayers - 1, -1));
        if (!term || !version || host < 0 || j["people"].list.empty() || j["people"].list.size() > static_cast<size_t>(kMaxPlayers)) return false;
        if (term < r.term || (term == r.term && version <= r.version)) return false;
        const Person *sender = person(from);
        const uint32_t home = sender ? sender->address.ip : 0;
        std::vector<Person> people;
        for (const Json &e : j["people"].list)
        {
            if (e.list.size() != 4) return false;
            Person p; p.name = e.list[0].words(24), p.slot = static_cast<int>(e.list[1].whole(0, kMaxPlayers - 1, -1)), p.ready = e.list[2].yes(), p.address = Endpoint::parse(e.list[3].text), p.since = Link::now();
            if (p.slot < 0 || std::any_of(people.begin(), people.end(), [&](const Person &q) { return q.slot == p.slot; })) return false;
            if (p.slot == from) { if (sender) p.address = sender->address; }
            else if (p.address.port && !p.address.ip) p.address.ip = home;
            if (p.slot != r.slot && !local(p.address.ip)) p.address = {}; // nobody may send us out of our networks; he may still call us
            people.push_back(p);
        }
        const auto has = [&](int slot) { return std::any_of(people.begin(), people.end(), [&](const Person &p) { return p.slot == slot; }); };
        if (!has(host)) return false;
        if (!has(r.slot)) { out("You are not in the match any more."); return true; }
        const auto round = static_cast<uint32_t>(j["round"].whole(1, 1ll << 30, 1));
        if (round != r.round) wants_ = false;
        r.term = term, r.version = version, r.round = round, r.host = host, r.playing = j["playing"].yes(), r.setup = readSetup(j["setup"]), r.people = std::move(people);
        r.followed = false;
        if (Person *me = person(r.slot)) me->ready = wants_;
        linkUp();
        if (r.host == r.slot) openDoor(), told_ = 0; // the old host handed it to us
        return true;
    }

    void Lan::inside(int slot, const std::string &json, uint64_t now)
    {
        Json j;
        if (!room_ || !Json::parse(json, j) || !person(slot)) return;
        Room &r = *room_;
        const std::string t = j["t"].text;
        if (t == "state")
        {
            // From the host; or from the next one when we too hear the host no more; or, as a new host whom nobody follows, from the old one.
            const uint64_t heard = link_.state(r.host).heard;
            const bool quiet = !host() && (!heard || now > heard + 3000);
            if (host() && !r.followed && slot != r.slot && r.term > 1 && j["term"].whole(0, 1ll << 30, 0) + 1 == r.term) { r.term -= 1, r.version = 0; closeDoor(); takeState(j, slot); }
            else if (!host() && (slot == r.host || (quiet && j["host"].whole(0, 7, -1) == slot))) takeState(j, slot);
        }
        else if (t == "out" && slot == r.host) out("The host has removed you from this match.");
        else if (host() && t == "bye") remove(slot);
        else if (host() && t == "here")
        {
            Person *p = person(slot);
            if (j["term"].whole(0, 1ll << 30, 0) == r.term) r.followed = true;
            if (j["round"].whole(0, 1ll << 30, 0) == r.round && p->ready != j["ready"].yes()) p->ready = j["ready"].yes(), ++r.version, told_ = 0;
        }
    }

    // What has to be said again and again: a lost packet never matters.
    void Lan::rounds(uint64_t now)
    {
        if (joining_)
        {
            Joining &g = *joining_;
            if (now - g.began > 5000) return out("The host does not answer.");
            if (g.sent && now - g.sent < 300) return;
            g.sent = now;
            const std::string common = ",\"id\":" + number(g.id) + ",\"r\":\"" + g.nonce + "\"";
            if (g.cookie.empty()) return post(main_, g.door, nullptr, "{\"t\":\"hello\"" + common + "}");
            post(main_, g.door, &g.password, "{\"t\":\"join\"" + common + ",\"n\":" + Json::quote(g.cookie) + ",\"name\":" + Json::quote(name_) + ",\"build\":" + Json::quote(build_) + "}");
            return;
        }
        if (!room_)
        {
            if (main_ != -1 && now - called_ > 3000) find(now);
            for (auto i = found_.begin(); i != found_.end();) if (now - i->second.seen > 8000) i = found_.erase(i); else ++i;
            return;
        }
        networks(now);
        Room &r = *room_;
        const auto silent = [&](const Person &p) { const uint64_t h = std::max(link_.state(p.slot).heard, p.since); return now > h ? now - h : 0; };
        if (host())
        {
            for (size_t i = 0; i < r.people.size(); ++i) if (r.people[i].slot != r.slot && silent(r.people[i]) > kQuiet) { remove(r.people[i].slot); break; }
            for (Person &p : r.people)
                if (const Endpoint a = p.slot == r.slot ? Endpoint{} : link_.state(p.slot).address; a.valid() && !(a == p.address)) p.address = a, ++r.version, told_ = 0;
            if (told_ && now - told_ < 500) return;
            told_ = now;
            const std::string s = stateText();
            for (const Person &p : r.people) if (p.slot != r.slot) tell(p.slot, s);
            return;
        }
        // The host is gone: the first in line takes over, the next ones only if he does not.
        const Person *h = person(r.host);
        if (const uint64_t q = h ? silent(*h) : kQuiet; q > kTakeOver)
        {
            uint64_t rank = 0;
            for (const Person &p : r.people) { if (p.slot == r.slot) break; if (p.slot != r.host) ++rank; }
            if (!r.term) return out("The connection to the host is lost.");
            if (q > kTakeOver + 2500 * rank)
            {
                const int old = r.host;
                r.host = r.slot, ++r.term, r.followed = false;
                remove(old), openDoor();
                return;
            }
        }
        if (told_ && now - told_ < 500) return;
        told_ = now;
        tell(r.host, "{\"t\":\"here\",\"term\":" + number(r.term) + ",\"round\":" + number(r.round) + ",\"ready\":" + (wants_ ? "true" : "false") + "}");
    }

    void Lan::out(const std::string &notice)
    {
        joining_.reset(), room_.reset();
        closeDoor(), link_.close(), linked_.clear();
        { std::lock_guard l(m_); mail_.clear(); if (!notice.empty()) state_.notice = notice; }
        told_ = 0, wants_ = false;
    }

    void Lan::publish()
    {
        State s;
        s.name = name_;
        s.where = main_ == -1 ? Where::Offline : room_ && room_->term ? Where::InMatch : Where::Online;
        s.busy = joining_.has_value() || (room_ && !room_->term);
        for (const auto &[id, f] : found_) s.list.push_back(f.match);
        if (s.where == Where::InMatch)
        {
            const Room &r = *room_;
            s.match = {r.id, r.setup, r.slot, r.host, static_cast<int>(r.version), r.playing, {}};
            for (const Person &p : r.people) { s.match.members.push_back({p.name, p.slot, p.ready, p.address}); if (p.slot == r.slot) s.name = p.name; }
        }
        std::lock_guard l(m_);
        s.notice = state_.notice, s.busy = s.busy || !jobs_.empty();
        state_ = std::move(s);
    }

    void Lan::work()
    {
        uint8_t b[2048];
        for (;;)
        {
            std::deque<std::function<void()>> jobs; std::deque<std::pair<int, std::string>> mail;
            { std::lock_guard l(m_); if (stop_) break; jobs.swap(jobs_), mail.swap(mail_); }
            for (const auto &j : jobs) j();
            for (const auto &[slot, text] : mail) inside(slot, text, Link::now());
            rounds(Link::now());
            publish();
            if (main_ == -1) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); continue; }
            fd_set set; FD_ZERO(&set); intptr_t top = 0;
            for (const intptr_t s : {main_, door_}) if (s != -1)
            {
#ifdef _WIN32
                FD_SET(static_cast<SOCKET>(s), &set);
#else
                FD_SET(static_cast<int>(s), &set);
#endif
                top = std::max(top, s);
            }
            timeval wait{0, 10000};
            if (select(static_cast<int>(top) + 1, &set, nullptr, nullptr, &wait) <= 0) continue;
            for (int i = 0; i < 128; ++i)
            {
                bool any = false;
                for (const intptr_t s : {main_, door_})
                {
                    if (s == -1 || (s != main_ && s != door_)) continue;
                    sockaddr_in a{}; socklen an = sizeof a;
#ifdef _WIN32
                    const auto n = recvfrom(static_cast<SOCKET>(s), reinterpret_cast<char *>(b), sizeof b, 0, reinterpret_cast<sockaddr *>(&a), &an);
#else
                    const auto n = recvfrom(static_cast<int>(s), b, sizeof b, 0, reinterpret_cast<sockaddr *>(&a), &an);
#endif
                    if (n <= 0) continue;
                    any = true;
                    outside(s, b, static_cast<size_t>(n), {ntohl(a.sin_addr.s_addr), ntohs(a.sin_port)}, Link::now());
                }
                if (!any) break;
            }
        }
        if (room_ && !host()) for (int i = 0; i < 3; ++i) tell(room_->host, "{\"t\":\"bye\"}");
        out("");
        if (main_ != -1) shut(main_);
    }
}
