// Matches in the local network, without a server and without accounts. Whoever makes a match runs its lobby; the others find it
// by calling into the network. Looks to the game exactly like Lobby (same State, same Desk), and the match itself runs over the
// same Link. When the host leaves or his PC dies, the one who is in the longest takes over and the match goes on.
//
// Only PCs in our own networks are heard at all. A password never travels; without one, everybody in the network may join, and
// somebody who records all of its traffic could read the match's key: the local network is trusted that far, the internet is not.
#pragma once
#include "lobby.h"

#include <set>

namespace tw::net
{
    class Lan
    {
    public:
        struct Options
        {
            uint16_t door = 7781;       // the first of four ports on which matches are found (several copies on one PC)
            bool alone = false;         // a test: the host may start without a second player
            bool onlyThisPc = false;    // tests: nothing leaves this PC, and Windows' firewall has nothing to ask
            TestNet test{};
        };
        using State = Lobby::State;
        using Where = Lobby::Where;

        Lan(std::string build) : Lan(std::move(build), Options()) {}
        Lan(std::string build, Options options);
        ~Lan();
        void connect(const std::string &name);
        void refresh();
        void create(const Setup &s, const std::string &password = "");
        void join(uint32_t id, const std::string &password = "");
        void ready(bool on);
        void setup(const Setup &s);            // host
        void start();                          // host
        void stop();                           // host
        void kick(const std::string &name);    // host
        void leave();
        State state() const;
        void clearNotice();

        Link &link() { return link_; }
        std::function<void(int slot, const uint8_t *data, size_t size)> receive; // set before connect()

    private:
        using Bytes = std::vector<uint8_t>;
        struct Net { uint32_t ip, mask; };
        struct Person { std::string name; int slot = 0; bool ready = false; Endpoint address; std::string nonce, answer, asked; uint64_t since = 0; };
        struct Room
        {
            uint32_t id = 0; Key key{}; Setup setup; int slot = 0, host = 0;
            uint32_t term = 1, version = 1, round = 1;  // of the host; of what he says; of "ready" (new settings: everybody anew)
            bool playing = false, locked = false, followed = false;
            Key password{};
            std::vector<Person> people;                 // in the order they came
        };
        struct Found { Listed match; Endpoint door; uint64_t seen = 0; };
        struct Joining { uint32_t id = 0; Endpoint door; Key password{}; std::string nonce, cookie; uint64_t began = 0, sent = 0; };

        void add(std::function<void()> job);
        void work();
        void publish();
        void say(const std::string &notice);
        void networks(uint64_t now);
        bool local(uint32_t ip) const;
        void find(uint64_t now);
        bool openDoor();
        void closeDoor();
        void post(intptr_t socket, Endpoint to, const Key *key, const std::string &json);
        void outside(intptr_t socket, const uint8_t *b, size_t n, Endpoint from, uint64_t now);
        void asked(const class Json &j, const std::string &plain, const uint8_t *mac, Endpoint from, uint64_t now);
        void inside(int slot, const std::string &json, uint64_t now);
        void tell(int slot, const std::string &json);
        std::string stateText() const;
        bool takeState(const class Json &j, int from);
        void linkUp();
        bool openLink(const Room &r, std::string &error);
        void rounds(uint64_t now);
        void out(const std::string &notice);
        void remove(int slot);
        Person *person(int slot);
        bool host() const { return room_ && room_->host == room_->slot; }

        const std::string build_;
        const Options options_;
        const Key secret_;
        Link link_;

        // The worker's own.
        std::string name_;
        intptr_t main_ = -1, door_ = -1;
        std::vector<Net> nets_;
        uint64_t looked_ = 0, called_ = 0, told_ = 0, wrongSince_ = 0;
        int wrong_ = 0;
        std::map<uint32_t, Found> found_;
        std::optional<Joining> joining_;
        std::optional<Room> room_;
        std::map<int, Endpoint> linked_;
        std::set<std::string> thrown_;
        bool wants_ = false;                            // our own "ready"

        mutable std::mutex m_;
        std::deque<std::function<void()>> jobs_;
        std::deque<std::pair<int, std::string>> mail_;  // from the link's thread
        State state_;
        bool stop_ = false;
        std::thread worker_;
    };
}
