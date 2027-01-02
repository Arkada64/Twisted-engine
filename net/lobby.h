// The player's place on our server: his name, the list of matches, the match he is in, and the way to the other players (Link).
// Works on threads of its own; the game asks for the state every frame and never waits.
#pragma once
#include "https.h"
#include "link.h"
#include "upnp.h"

#include <condition_variable>
#include <deque>
#include <optional>

namespace tw::net
{
    struct Setup { std::string title, mode, map; int players = 8; bool lateJoin = true; std::map<std::string, std::string> options; };
    Setup readSetup(const class Json &j);              // checked: nothing longer or larger than a match can have
    std::string writeSetup(const Setup &s);
    struct Listed { uint32_t id = 0; Setup setup; std::string host; int players = 0; bool playing = false, locked = false, sameBuild = false; };
    struct Member { std::string name; int slot = 0; bool ready = false; Endpoint address; };
    struct Joined { uint32_t id = 0; Setup setup; int slot = 0, host = 0, version = 0; bool playing = false; std::vector<Member> members; bool isHost() const { return slot == host; } };

    class Lobby
    {
    public:
        enum class Where { Offline, Connecting, Online, InMatch };
        struct State { Where where = Where::Offline; std::string name, notice; std::vector<Listed> list; Joined match; bool busy = false; };

        Lobby(ServerAddress server, std::string build, std::string pass = ""); // pass: from the launcher's log-in; empty: a server that takes names
        ~Lobby();
        void connect(const std::string &name); // the name the server gives may be another one: State::name
        void refresh();
        void create(const Setup &s, const std::string &password = "");
        void join(uint32_t id, const std::string &password = "");
        void ready(bool on);
        void setup(const Setup &s);            // host
        void start();                          // host
        void stop();                           // host: back to the lobby
        void kick(const std::string &name);    // host
        void leave();
        State state() const;
        void clearNotice();

        // The way to the others, open while in a match. The handler is asked on the link's thread.
        Link &link() { return link_; }
        std::function<void(int slot, const uint8_t *data, size_t size)> receive;

    private:
        using Job = std::function<void()>;
        void add(Job j);
        void work();
        void watch(uint32_t id, std::string token, int version);
        bool ask(const char *method, const std::string &path, const std::string &body, struct AnswerJson &out);
        void enter(const class Json &ticket);
        void take(const class Json &match);
        void out(const std::string &notice);
        void post(const std::string &what, const std::string &body);

        const ServerAddress server_;
        const std::string build_, pass_;
        Https https_;
        Link link_;
        std::unique_ptr<Upnp> door_;           // after link_: it goes first
        std::string token_;                    // the worker's
        mutable std::mutex m_;
        std::condition_variable wake_;
        std::deque<Job> jobs_;
        State state_;
        bool stop_ = false;
        std::unique_ptr<Https> watcher_;
        std::thread worker_, watching_;
        std::map<int, Endpoint> linked_;
    };
}
