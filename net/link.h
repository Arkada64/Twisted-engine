// The way to the other players of a match: packets, not guaranteed, by player slot. Every packet goes straight to the other
// PC when its address is known. The server only tells everybody's address (docs/API.md of the server). When two cannot reach each
// other, a third player of the match whom both reach passes their packets on. A server with a relay (ours has none: it costs
// money) does that instead, until the direct way works. All packets are signed, so nobody outside the match can take part. One thread of its own; nothing here knows the game.
#pragma once

#include "sha256.h"

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace tw::net
{
    constexpr int kMaxPlayers = 8;
    constexpr size_t kMaxPayload = 1300;

    struct Endpoint
    {
        uint32_t ip = 0; // host order
        uint16_t port = 0;
        bool valid() const { return ip && port; }
        bool operator==(const Endpoint &) const = default;
        std::string text() const;
        static Endpoint parse(const std::string &s);  // "1.2.3.4:5678"
        static Endpoint find(const std::string &host, uint16_t port); // looks the name up, may take a moment
    };

    // What the server gives a player who joins a match (or the host of a LAN game).
    struct Ticket
    {
        uint32_t match = 0;
        int slot = 0;
        Key relayKey{}, matchKey{};
        Endpoint relay; // the server, which tells where everybody is; not valid: none (LAN)
        bool relays = false; // it passes packets on too
    };

    enum class Way { None, Direct, Relay, Player }; // Player: a third one passes it on

    struct TestNet // a bad connection, for tests
    {
        unsigned loss = 0;     // percent
        unsigned delay = 0;    // ms, one way
        unsigned jitter = 0;   // ms on top, packets overtake each other
        int directUntil = -1;  // ms after open() the direct way breaks (0: there is none; -1: never)
        int deafTo = -1;       // no direct way to and from this slot
        bool onlyThisPc = false; // takes packets from this PC only
    };

    class Link
    {
    public:
        struct Handler
        {
            std::function<void(int slot, const uint8_t *data, size_t size)> receive; // on the link's thread
            std::function<void(uint64_t now)> tick;                                  // likewise, every 5 ms or so
        };
        ~Link() { close(); }
        bool open(const Ticket &ticket, uint16_t port, Handler handler, std::string &error, const TestNet &test = {});
        void close();

        void setPlayer(int slot, Endpoint address); // he is in the match; an address that is not valid: not known
        void removePlayer(int slot);
        void send(int slot, const uint8_t *data, size_t size);
        // Once to the relay, which gives it to everybody. It may arrive twice: only for what does not mind.
        void sendAll(const uint8_t *data, size_t size);

        struct State
        {
            Way way = Way::None;
            double rtt = 0;         // ms
            uint64_t heard = 0;     // the last packet of his (now() of then), 0: never
            Endpoint address;       // where he really is, once heard directly
        };
        State state(int slot) const;
        uint16_t port() const { return port_; }
        Endpoint outside() const; // our own address as the relay sees it
        Endpoint inside() const;  // in our own network; not valid: not known
        void mapped(uint32_t ip, uint16_t port); // the router lets everybody in at this address (Upnp); 0, 0: no more
        static uint64_t now();    // ms

    private:
        struct Peer
        {
            Endpoint address;
            uint32_t number = 0;               // of our packets to him
            uint32_t session = 0, newest = 0;  // his packets
            uint64_t window = 0;
            std::vector<uint32_t> old;         // sessions of his that are over
            uint64_t heard = 0, heardDirect = 0, told = 0, sent = 0;
            uint16_t stamp = 0;                // the last time stamp of his
            uint64_t stampAt = 0;
            double rtt = 0;
            Endpoint home;                     // his address inside the home we share, as he says
            uint64_t homeSince = 0, homeTried = 0, homeTold = 0;
            uint8_t reach = 0;                 // whom he reaches directly, a bit for each slot
            uint64_t reachAt = 0, reachTold = 0, passed = 0; // passed: something of his came through a third player
            double allowance = 0;              // bytes we still pass on for him
            uint64_t allowanceAt = 0;
        };
        void loop();
        void receive(const uint8_t *b, size_t n, Endpoint from, uint64_t now);
        void inner(int slot, const uint8_t *b, size_t n, Endpoint direct, uint64_t now, bool through = false);
        void pass(int from, Peer &p, const uint8_t *b, size_t n, uint64_t now);
        int helper(int slot, uint64_t now) const;
        void sendLocked(int slot, Peer &p, const uint8_t *data, size_t size, uint64_t now, uint8_t flags = 0, Endpoint only = {});
        void sameHome(int slot, Peer &p, uint64_t now);
        static bool both(const Peer &p, uint64_t now) { return p.heardDirect && p.told && now - p.heardDirect < 1000 && now - p.told < 1000; }
        void sendRelay(uint8_t kind, uint8_t to, const uint8_t *data, size_t size);
        void out(const std::vector<uint8_t> &packet, Endpoint to);
        void raw(const std::vector<uint8_t> &packet, Endpoint to);
        bool directOpen(uint64_t now) const { return test_.directUntil < 0 || now < opened_ + static_cast<uint64_t>(test_.directUntil); }

        Ticket ticket_;
        Handler handler_;
        TestNet test_;
        intptr_t socket_ = -1;
        uint16_t port_ = 0;
        std::thread thread_;
        std::atomic<bool> stop_{false};
        mutable std::mutex m_;
        std::map<int, Peer> peers_;
        uint32_t session_ = 0, relayNumber_ = 0, relayNewest_ = 0;
        uint64_t relayWindow_ = 0;
        uint64_t hello_ = 0, welcome_ = 0, opened_ = 0;
        Endpoint outside_, inside_, mapped_;   // our own address as the relay sees it; in our own network; what the router promised
        std::multimap<uint64_t, std::pair<std::vector<uint8_t>, Endpoint>> late_; // test: on their way
        uint32_t random_ = 1;
    };
}
