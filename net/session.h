// A running match over the link (link.h): cars' states as they come, events that surely arrive and in order, the match clock.
// Nobody ever waits for anybody. Who may say what is checked here: a player speaks only for his own car, the host also for the
// bots and for the pickups. No thread of its own; the game calls poll() and gets what came in, the link's thread hands packets in.
#pragma once

#include "wire.h"

#include <atomic>
#include <deque>
#include <functional>
#include <map>
#include <mutex>

namespace tw::net
{
    class Session
    {
    public:
        using Send = std::function<void(int slot, const uint8_t *data, size_t size)>;
        struct Rates { uint32_t car = 50, resend = 100; }; // ms; TMBO sends a car's state every 200 ms
        struct Input
        {
            int from = 0;                                   // the player who said it
            std::variant<std::pair<uint8_t, CarState>, CarEvent> what;
        };

        Session(int self, Send send);
        Session(int self, Send send, Rates rates);
        // The match's host. Said once at the start (the lobby's host, for somebody who joins late too); from then on the players
        // settle it among themselves, much faster than a server or a lobby notices anything: everybody tells everybody whom he
        // hears, and when nobody hears the host for a second, the next in `order` is the host. An old host who comes back is a
        // player like the others. When isHost() turns true, tell everybody the state of the world (Pickups::world and so on);
        // when term() changes, ask again for what was not answered.
        void setHost(int slot, uint64_t now);
        void setOrder(const std::vector<int> &slots);       // all players, the one who is in the longest first
        void setPlayer(int slot, bool in, uint64_t now);    // out: he surely is, nobody waits for a sign of him
        void setBots(uint8_t cars);                         // bit n: car n is a bot of the host

        // A packet from the link (its thread). `now`: Link::now().
        void receive(int slot, const uint8_t *data, size_t size, uint64_t now);

        // Our car (a host: his bots too), as often as the game likes: it goes out when it is due. `urgent`: now.
        void car(uint8_t car, const CarState &s, uint64_t now, bool urgent = false);
        // To everybody, or one player. False: a value no game could have (nothing is sent).
        bool event(const CarEvent &e, uint64_t now, int to = -1);
        // What came in since the last call; keeps resending what is not confirmed.
        std::vector<Input> poll(uint64_t now);

        int host() const { return host_; }
        bool isHost() const { return host_ == self_; }
        uint32_t term() const { return term_; }             // one more with every change of host
        // Nobody else hears us or we hear nobody: it is our own connection. ms, 0: all is well.
        uint64_t alone(uint64_t now) const;
        uint32_t clock(uint64_t now) const;                 // the match clock in ms, the same on every PC
        bool clockKnown() const;
        struct Counters { uint64_t dropped = 0, cars = 0, events = 0, resent = 0; };
        Counters counters() const;
        bool lost(int slot) const;                          // he confirms nothing any more: out of the match

    private:
        struct Peer
        {
            struct Out { uint32_t number; std::vector<uint8_t> data; uint64_t sent = 0; int tries = 0; };
            uint32_t next = 1, expected = 1;
            std::deque<Out> out;
            std::map<uint32_t, std::vector<uint8_t>> early; // came before the one we wait for
            bool ack = false, lost = false;
            std::array<uint32_t, kCars> time{};             // his newest car states
            std::array<bool, kCars> seen{};
            uint64_t heard = 0, watched = 0; uint8_t hears = 0; // his last packet; his last word on whom he hears
            std::vector<std::pair<uint64_t, CarEvent>> early2;  // a host's words from one who is not the host, or not yet
        };
        bool speaksFor(int slot, uint8_t car) const;
        void take(int slot, const uint8_t *data, size_t size, uint64_t now);
        void watch(uint64_t now);
        void newHost(int slot, uint32_t term, uint64_t now);
        int place(int slot) const;
        void drop() { ++counters_.dropped; }

        const int self_;
        const Send send_;
        const Rates rates_;
        mutable std::mutex m_;
        std::atomic<int> host_{0};
        std::atomic<uint32_t> term_{0};
        std::vector<int> order_;
        uint64_t watched_ = 0, joined_ = 0;
        uint8_t bots_ = 0;
        std::map<int, Peer> peers_;
        std::vector<Input> in_;
        std::array<uint64_t, kCars> sentCar_{};
        Counters counters_;
        struct Sample { uint64_t rtt; int64_t offset; };
        std::deque<Sample> samples_;
        int64_t offset_ = 0;                                // match clock - our own
        bool clock_ = false;
        uint64_t pinged_ = 0;
    };
}
