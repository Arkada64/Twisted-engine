#include "link.h"
#include "upnp.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <random>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using socklen = int;
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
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
        constexpr size_t kRelayHeader = 24, kDirectHeader = 18, kInner = 13;
        // Bits of the inner header: 1 I hear you directly, 2 your time stamp is there, 4 to everybody, 8 my address at home,
        // 16 pass this on to the slot in the first byte, 32 whom I reach, 64 this is from the slot in the first byte.
        constexpr uint8_t kPass = 16, kReach = 32, kFrom = 64;
        constexpr double kPassRate = 96 * 1024; // bytes a second for one player whose packets we pass on

        void put16(uint8_t *p, uint16_t v) { p[0] = static_cast<uint8_t>(v >> 8), p[1] = static_cast<uint8_t>(v); }
        void put32(uint8_t *p, uint32_t v) { put16(p, static_cast<uint16_t>(v >> 16)), put16(p + 2, static_cast<uint16_t>(v)); }
        uint16_t get16(const uint8_t *p) { return static_cast<uint16_t>(p[0] << 8 | p[1]); }
        uint32_t get32(const uint8_t *p) { return uint32_t{get16(p)} << 16 | get16(p + 2); }

        void startNetwork()
        {
#ifdef _WIN32
            static const bool once = [] { WSADATA d; return WSAStartup(MAKEWORD(2, 2), &d) == 0; }();
            (void)once;
#endif
        }
        void closeSocket(intptr_t s)
        {
#ifdef _WIN32
            closesocket(static_cast<SOCKET>(s));
#else
            ::close(static_cast<int>(s));
#endif
        }
        bool sameMac(const uint8_t *a, const uint8_t *b)
        {
            uint8_t d = 0;
            for (int i = 0; i < 8; ++i)
                d |= a[i] ^ b[i];
            return d == 0;
        }
        // Each number counts once; up to 64 may come late.
        bool fresh(uint32_t n, uint32_t &newest, uint64_t &window)
        {
            if (n == 0)
                return false;
            if (n > newest)
            {
                const uint32_t d = n - newest;
                window = d < 64 ? window << d : 0;
                if (d <= 64)
                    window |= uint64_t{1} << (d - 1);
                newest = n;
                return true;
            }
            const uint32_t back = newest - n;
            if (back == 0 || back > 64 || (window >> (back - 1) & 1))
                return false;
            window |= uint64_t{1} << (back - 1);
            return true;
        }
    }

    std::string Endpoint::text() const
    {
        char b[32];
        std::snprintf(b, sizeof b, "%u.%u.%u.%u:%u", ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255, port);
        return b;
    }

    Endpoint Endpoint::parse(const std::string &s)
    {
        unsigned a, b, c, d, p;
        char rest;
        if (std::sscanf(s.c_str(), "%u.%u.%u.%u:%u%c", &a, &b, &c, &d, &p, &rest) != 5 || a > 255 || b > 255 || c > 255 || d > 255 || p > 65535)
            return {};
        return {a << 24 | b << 16 | c << 8 | d, static_cast<uint16_t>(p)};
    }

    Endpoint Endpoint::find(const std::string &host, uint16_t port)
    {
        startNetwork();
        addrinfo hints{}, *found = nullptr;
        hints.ai_family = AF_INET;
        Endpoint e;
        if (getaddrinfo(host.c_str(), nullptr, &hints, &found) == 0 && found)
            e = {ntohl(reinterpret_cast<sockaddr_in *>(found->ai_addr)->sin_addr.s_addr), port};
        if (found)
            freeaddrinfo(found);
        return e;
    }

    uint64_t Link::now()
    {
        using namespace std::chrono;
        return static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
    }

    bool Link::open(const Ticket &ticket, uint16_t port, Handler handler, std::string &error, const TestNet &test)
    {
        close();
        const std::lock_guard lock(m_);
        startNetwork();
        const auto s = ::socket(AF_INET, SOCK_DGRAM, 0);
#ifdef _WIN32
        if (s == INVALID_SOCKET)
#else
        if (s < 0)
#endif
        {
            error = "no network";
            return false;
        }
        socket_ = static_cast<intptr_t>(s);
        const int size = 1 << 20;
        setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char *>(&size), sizeof size);
        setsockopt(s, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char *>(&size), sizeof size);
#ifdef _WIN32
        u_long on = 1;
        ioctlsocket(s, FIONBIO, &on);
        DWORD off = 0, got = 0; // a player who is gone must not make the next receive fail (SIO_UDP_CONNRESET)
        WSAIoctl(s, _WSAIOW(IOC_VENDOR, 12), &off, sizeof off, nullptr, 0, &got, nullptr, nullptr);
#else
        fcntl(s, F_SETFL, O_NONBLOCK);
#endif
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(port);
        if (test.onlyThisPc) a.sin_addr.s_addr = htonl(0x7F000001);
        if (bind(s, reinterpret_cast<sockaddr *>(&a), sizeof a) != 0)
        {
            a.sin_port = 0; // the usual port is in use: any other one
            if (bind(s, reinterpret_cast<sockaddr *>(&a), sizeof a) != 0)
            {
                closeSocket(socket_);
                socket_ = -1;
                error = "no UDP port is free";
                return false;
            }
        }
        socklen n = sizeof a;
        getsockname(s, reinterpret_cast<sockaddr *>(&a), &n);
        port_ = ntohs(a.sin_port);
        ticket_ = ticket;
        handler_ = std::move(handler);
        test_ = test;
        std::random_device rd;
        do
            session_ = rd();
        while (!session_);
        random_ = rd() | 1;
        relayNumber_ = relayNewest_ = 0;
        relayWindow_ = hello_ = welcome_ = 0;
        outside_ = inside_ = mapped_ = {};
        if (ticket.relay.valid())
        {
            // Which of our addresses leads to the relay? Connecting a UDP socket asks the system and sends nothing.
            const auto ask = ::socket(AF_INET, SOCK_DGRAM, 0);
            sockaddr_in r{}, me{}; r.sin_family = AF_INET, r.sin_port = htons(ticket.relay.port), r.sin_addr.s_addr = htonl(ticket.relay.ip);
            socklen mn = sizeof me;
            if (!connect(ask, reinterpret_cast<sockaddr *>(&r), sizeof r) && !getsockname(ask, reinterpret_cast<sockaddr *>(&me), &mn)) inside_ = {ntohl(me.sin_addr.s_addr), port_};
            closeSocket(static_cast<intptr_t>(ask));
            if (!homeNetwork(inside_.ip)) // the server runs on this very PC: then the way that leads out of the home
            {
                const auto out = ::socket(AF_INET, SOCK_DGRAM, 0);
                r.sin_port = htons(53), r.sin_addr.s_addr = htonl(0x01010101), mn = sizeof me;
                if (!connect(out, reinterpret_cast<sockaddr *>(&r), sizeof r) && !getsockname(out, reinterpret_cast<sockaddr *>(&me), &mn) && homeNetwork(ntohl(me.sin_addr.s_addr))) inside_ = {ntohl(me.sin_addr.s_addr), port_};
                closeSocket(static_cast<intptr_t>(out));
            }
        }
        peers_.clear();
        late_.clear();
        opened_ = now();
        stop_ = false;
        thread_ = std::thread([this] { loop(); });
        return true;
    }

    void Link::close()
    {
        stop_ = true;
        if (thread_.joinable())
            thread_.join();
        const std::lock_guard lock(m_);              // the game's side may just be sending
        if (socket_ != -1)
        {
            for (auto &l : late_)
                raw(l.second.first, l.second.second);
            late_.clear();
            closeSocket(socket_);
        }
        socket_ = -1;
    }

    void Link::setPlayer(int slot, Endpoint address)
    {
        if (slot < 0 || slot >= kMaxPlayers || slot == ticket_.slot)
            return;
        const std::lock_guard lock(m_);
        Peer &p = peers_[slot];
        // An address we hear him from is better than one we are told.
        if (address.valid() && !(p.heardDirect && now() - p.heardDirect < 2000))
            p.address = address;
    }

    void Link::removePlayer(int slot)
    {
        const std::lock_guard lock(m_);
        peers_.erase(slot);
    }

    Link::State Link::state(int slot) const
    {
        const std::lock_guard lock(m_);
        State s;
        const auto it = peers_.find(slot);
        if (it == peers_.end())
            return s;
        const Peer &p = it->second;
        s.heard = p.heard;
        s.rtt = p.rtt;
        if (p.heardDirect) s.address = p.address;
        const uint64_t t = now();
        if (p.heard && t - p.heard < 2000)
            s.way = p.told && t - p.told < 1000 ? Way::Direct : ticket_.relays ? Way::Relay : p.passed && t - p.passed < 2000 ? Way::Player : Way::Direct;
        return s;
    }

    Endpoint Link::outside() const
    {
        const std::lock_guard lock(m_);
        return outside_;
    }
    Endpoint Link::inside() const
    {
        const std::lock_guard lock(m_);
        return inside_;
    }
    void Link::mapped(uint32_t ip, uint16_t port)
    {
        const std::lock_guard lock(m_);
        mapped_ = {ip, port}, hello_ = 0; // the server hears of it at once
    }

    void Link::raw(const std::vector<uint8_t> &packet, Endpoint to)
    {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(to.port);
        a.sin_addr.s_addr = htonl(to.ip);
#ifdef _WIN32
        const auto s = static_cast<SOCKET>(socket_);
#else
        const auto s = static_cast<int>(socket_);
#endif
        sendto(s, reinterpret_cast<const char *>(packet.data()), static_cast<int>(packet.size()), 0, reinterpret_cast<sockaddr *>(&a), sizeof a);
    }

    void Link::out(const std::vector<uint8_t> &packet, Endpoint to)
    {
        if (test_.loss || test_.delay || test_.jitter)
        {
            const auto dice = [this] { random_ ^= random_ << 13, random_ ^= random_ >> 17, random_ ^= random_ << 5; return random_; };
            if (dice() % 100 < test_.loss)
                return;
            late_.emplace(now() + test_.delay + (test_.jitter ? dice() % test_.jitter : 0), std::make_pair(packet, to));
            return;
        }
        raw(packet, to);
    }

    void Link::sendRelay(uint8_t kind, uint8_t to, const uint8_t *data, size_t size)
    {
        std::vector<uint8_t> b(kRelayHeader + size);
        std::memcpy(b.data(), "TWR1", 4);
        b[4] = kind;
        b[5] = to;
        put32(&b[6], ticket_.match);
        b[10] = static_cast<uint8_t>(ticket_.slot);
        put32(&b[12], ++relayNumber_);
        if (size)
            std::memcpy(&b[kRelayHeader], data, size);
        const auto mac = hmac(ticket_.relayKey, b.data(), 16, b.data() + kRelayHeader, size);
        std::memcpy(&b[16], mac.data(), 8);
        out(b, ticket_.relay);
    }

    // Inside every packet, whichever way it goes: our session, its number, whether we hear him directly, two time stamps.
    // `flags` 8: not for the game, the address in our home. `only`: a try straight to this address.
    void Link::sendLocked(int slot, Peer &p, const uint8_t *data, size_t size, uint64_t t, uint8_t flags, Endpoint only)
    {
        std::vector<uint8_t> b(kDirectHeader + kInner + size);
        uint8_t *in = &b[kDirectHeader];
        put32(in, session_);
        put32(in + 4, ++p.number);
        in[8] = (p.heardDirect && t - p.heardDirect < 500 ? 1 : 0) | (p.stampAt ? 2 : 0) | flags;
        put16(in + 9, static_cast<uint16_t>(t));
        put16(in + 11, static_cast<uint16_t>(p.stamp + (t - p.stampAt))); // his stamp, moved on by the time it lay here
        if (size)
            std::memcpy(in + kInner, data, size);
        p.sent = t;
        if (!only.valid() && !(p.told && t - p.told < 400))
        {
            if (ticket_.relays) sendRelay(3, static_cast<uint8_t>(slot), in, kInner + size);
            else if (const int h = flags & (kPass | kFrom) ? -1 : helper(slot, t); h >= 0)
            {
                std::vector<uint8_t> w(1 + kInner + size);
                w[0] = static_cast<uint8_t>(slot);
                std::memcpy(&w[1], in, kInner + size);
                sendLocked(h, peers_[h], w.data(), w.size(), t, kPass);
            }
        }
        const Endpoint to = only.valid() ? only : p.address;
        if (to.valid() && directOpen(t) && slot != test_.deafTo)
        {
            std::memcpy(b.data(), "TWD1", 4);
            b[4] = static_cast<uint8_t>(slot);
            b[5] = static_cast<uint8_t>(ticket_.slot);
            put32(&b[6], ticket_.match);
            const auto mac = hmac(ticket_.matchKey, b.data(), 10, in, kInner + size);
            std::memcpy(&b[10], mac.data(), 8);
            out(b, to);
        }
    }

    // A third player whom we reach and who reaches `slot`. Always the same one while he is there: the lowest.
    int Link::helper(int slot, uint64_t t) const
    {
        for (const auto &[k, p] : peers_)
            if (k != slot && both(p, t) && t - p.reachAt < 2000 && (p.reach >> slot & 1)) return k;
        return -1;
    }
    // Holding m_. Somebody of the match whom we hear directly asks us to hand this to another one. We do not read it, and not too much of it.
    void Link::pass(int from, Peer &p, const uint8_t *b, size_t n, uint64_t t)
    {
        const int to = b[0];
        const auto q = peers_.find(to);
        if (to == from || q == peers_.end() || !both(q->second, t)) return;
        p.allowance = std::min(kPassRate, p.allowance + static_cast<double>(t - p.allowanceAt) * kPassRate / 1000), p.allowanceAt = t;
        if (p.allowance < static_cast<double>(n + 60)) return;
        p.allowance -= static_cast<double>(n + 60);
        std::vector<uint8_t> w(b, b + n);
        w[0] = static_cast<uint8_t>(from);
        sendLocked(to, q->second, w.data(), w.size(), t, kFrom);
    }

    // Two PCs behind the same router often cannot reach each other at the router's own address. They tell each other, and nobody
    // else, where they are inside, and try it for a few seconds. Other homes can share an address too: then nothing answers.
    void Link::sameHome(int slot, Peer &p, uint64_t t)
    {
        if (!outside_.valid() || (p.heardDirect && t - p.heardDirect < 2000)) return;
        if (p.address.ip == outside_.ip && homeNetwork(inside_.ip) && t - p.homeTold >= 1000)
        {
            uint8_t a[6];
            put32(a, inside_.ip), put16(a + 4, inside_.port);
            p.homeTold = t, sendLocked(slot, p, a, sizeof a, t, 8);
        }
        if (p.home.valid() && t - p.homeSince < 5000 && t - p.homeTried >= 250) p.homeTried = t, sendLocked(slot, p, nullptr, 0, t, 0, p.home);
    }

    void Link::send(int slot, const uint8_t *data, size_t size)
    {
        if (size > kMaxPayload)
            return;
        const std::lock_guard lock(m_);
        const auto it = peers_.find(slot);
        if (it != peers_.end() && socket_ != -1)
            sendLocked(slot, it->second, data, size, now());
    }

    void Link::sendAll(const uint8_t *data, size_t size)
    {
        if (size > kMaxPayload)
            return;
        const std::lock_guard lock(m_);
        if (socket_ == -1 || !ticket_.relays)
            return;
        std::vector<uint8_t> in(kInner + size);
        put32(in.data(), session_);
        in[8] = 4;
        std::memcpy(&in[kInner], data, size);
        sendRelay(3, 255, in.data(), in.size());
    }

    void Link::inner(int slot, const uint8_t *b, size_t n, Endpoint direct, uint64_t t, bool through)
    {
        const bool wrapped = n > kInner && (b[8] & (kPass | kFrom));
        if (n < kInner || n > kInner + kMaxPayload + (wrapped ? kInner + 1 : 0) || (through && (b[8] & (4 | 8 | kPass | kReach | kFrom))))
            return;
        {
            const std::lock_guard lock(m_);
            const auto it = peers_.find(slot);
            if (it == peers_.end())
                return;
            Peer &p = it->second;
            const uint32_t session = get32(b);
            if (session != p.session)
            {
                if (!session || p.old.size() >= 64 || std::find(p.old.begin(), p.old.end(), session) != p.old.end()) // nobody starts his game anew so often: he only wants our memory
                    return;
                if (p.session)
                    p.old.push_back(p.session);
                p.session = session;
                p.newest = 0, p.window = 0;
                p.told = p.heardDirect = p.stampAt = 0;
            }
            if (b[8] & 4) // to everybody; the relay has seen to it that it is no recording
            {
                if (direct.valid())
                    return;
                p.heard = t;
            }
            else
            {
            const uint32_t number = get32(b + 4);
            const bool newest = number > p.newest;
            const bool isFresh = fresh(number, p.newest, p.window);
            if (direct.valid() && (isFresh || p.newest - number <= 64)) // a copy that came second still shows that the direct way works
            {
                p.heardDirect = t;
                if (newest)
                    p.address = direct;
            }
            if (!isFresh)
                return;
            p.heard = t;
            if (through) p.passed = t;
            if (newest)
            {
                p.told = b[8] & 1 ? t : 0;
                p.stamp = get16(b + 9), p.stampAt = t;
                if (b[8] & 2)
                {
                    const uint16_t trip = static_cast<uint16_t>(static_cast<uint16_t>(t) - get16(b + 11));
                    if (trip < 5000)
                        p.rtt = p.rtt == 0 ? trip : p.rtt * 0.9 + trip * 0.1;
                }
            }
            if (b[8] & 8)
            {
                const Endpoint e = n == kInner + 6 ? Endpoint{get32(b + kInner), get16(b + kInner + 4)} : Endpoint{};
                if (e.valid() && homeNetwork(e.ip) && p.address.ip == outside_.ip && !(e == p.home)) p.home = e, p.homeSince = t;
                return;
            }
            if (b[8] & kReach)
            {
                if (n == kInner + 1 && direct.valid()) p.reach = b[kInner], p.reachAt = t;
                return;
            }
            if (b[8] & kPass)
            {
                if (n > kInner + 1 + kInner - 1 && direct.valid()) pass(slot, p, b + kInner, n - kInner, t);
                return;
            }
            }
        }
        if (b[8] & kFrom)
        {
            if (direct.valid() && n >= 2 * kInner + 1 && b[kInner] != slot) inner(b[kInner], b + kInner + 1, n - kInner - 1, {}, t, true);
            return;
        }
        if (n > kInner)
            if (handler_.receive) handler_.receive(slot, b + kInner, n - kInner);
    }

    void Link::receive(const uint8_t *b, size_t n, Endpoint from, uint64_t t)
    {
        if (n >= kRelayHeader && !std::memcmp(b, "TWR1", 4))
        {
            if (from != ticket_.relay || get32(b + 6) != ticket_.match || b[5] != ticket_.slot)
                return;
            const auto mac = hmac(ticket_.relayKey, b, 16, b + kRelayHeader, n - kRelayHeader);
            if (!sameMac(mac.data(), b + 16))
                return;
            {
                const std::lock_guard lock(m_);
                if (!fresh(get32(b + 12), relayNewest_, relayWindow_))
                    return;
                if (b[4] == 2)
                {
                    welcome_ = t;
                    // Our address outside as text, a 0, and then seven bytes for each player of the same home: slot, his address and port inside.
                    const uint8_t *const text = b + kRelayHeader, *const last = b + n, *at = std::find(text, last, uint8_t{0});
                    outside_ = Endpoint::parse(std::string(text, at));
                    for (at += at != last; last - at >= 7; at += 7)
                        if (const auto q = peers_.find(at[0]); q != peers_.end())
                            if (const Endpoint e{get32(at + 1), get16(at + 5)}; e.valid() && homeNetwork(e.ip) && (!(e == q->second.home) || t - q->second.homeSince >= 5000)) q->second.home = e, q->second.homeSince = t;
                }
            }
            if (b[4] == 4)
                inner(b[10], b + kRelayHeader, n - kRelayHeader, {}, t);
        }
        else if (n >= kDirectHeader + kInner && !std::memcmp(b, "TWD1", 4))
        {
            if (!directOpen(t) || b[5] == test_.deafTo || b[4] != ticket_.slot || get32(b + 6) != ticket_.match)
                return;
            const auto mac = hmac(ticket_.matchKey, b, 10, b + kDirectHeader, n - kDirectHeader);
            if (sameMac(mac.data(), b + 10))
                inner(b[5], b + kDirectHeader, n - kDirectHeader, from, t);
        }
    }

    void Link::loop()
    {
        uint8_t b[2048];
        uint64_t ticked = 0;
#ifdef _WIN32
        const auto s = static_cast<SOCKET>(socket_);
#else
        const auto s = static_cast<int>(socket_);
#endif
        while (!stop_)
        {
            fd_set set;
            FD_ZERO(&set);
            FD_SET(s, &set);
            timeval wait{0, 3000};
            if (select(static_cast<int>(s) + 1, &set, nullptr, nullptr, &wait) > 0)
                for (int i = 0; i < 256; ++i)
                {
                    sockaddr_in a{};
                    socklen an = sizeof a;
                    const auto n = recvfrom(s, reinterpret_cast<char *>(b), sizeof b, 0, reinterpret_cast<sockaddr *>(&a), &an);
                    if (n <= 0)
                        break;
                    receive(b, static_cast<size_t>(n), {ntohl(a.sin_addr.s_addr), ntohs(a.sin_port)}, now());
                }
            const uint64_t t = now();
            {
                const std::lock_guard lock(m_);
                while (!late_.empty() && late_.begin()->first <= t)
                {
                    raw(late_.begin()->second.first, late_.begin()->second.second);
                    late_.erase(late_.begin());
                }
                // Often until we are known there, then every two seconds while somebody is not reached yet, else just so that the router keeps the way open.
                const bool missing = std::any_of(peers_.begin(), peers_.end(), [&](const auto &x) { return !x.second.heardDirect || t - x.second.heardDirect > 2000; });
                if (ticket_.relay.valid() && t - hello_ > (!welcome_ || t - welcome_ > 30000 ? 400u : missing ? 2000u : 10000u))
                {
                    uint8_t empty[96]{}; // as long as the answer can get
                    if (homeNetwork(inside_.ip)) put32(empty + 2, inside_.ip), put16(empty + 6, inside_.port);
                    // Only when that router is the last one before the internet: its address outside is the one the server sees. A server in our own home
                    // sees us inside; then the router's word has to do, if it names an address that exists outside.
                    const auto inHouse = [](uint32_t ip) { return homeNetwork(ip) || ip >> 24 == 127; };
                    if (mapped_.valid() && (mapped_.ip == outside_.ip || (inHouse(outside_.ip) && !inHouse(mapped_.ip) && mapped_.ip >> 22 != 0x64400000 >> 22))) put16(empty, mapped_.port);
                    sendRelay(1, static_cast<uint8_t>(ticket_.slot), empty, sizeof empty);
                    hello_ = t;
                }
                uint8_t reach = 0;
                for (const auto &[slot, p] : peers_) if (both(p, t)) reach |= static_cast<uint8_t>(1 << slot);
                for (auto &[slot, p] : peers_) // whom we reach: so the others know whom they can ask to pass something on
                    if (!ticket_.relays && peers_.size() > 1 && p.address.valid() && t - p.reachTold >= 500) p.reachTold = t, sendLocked(slot, p, &reach, 1, t, kReach, p.address);
                for (auto &[slot, p] : peers_) // says that we are here and how we hear him, also while the game is quiet
                {
                    sameHome(slot, p, t);
                    if (t - p.sent >= 100)
                        sendLocked(slot, p, nullptr, 0, t);
                }
            }
            if (t - ticked >= 5)
            {
                ticked = t;
                if (handler_.tick) handler_.tick(t);
            }
        }
    }
}
