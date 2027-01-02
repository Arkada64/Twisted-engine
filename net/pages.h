// The online pages without any drawing: what is on them, and what a button does. One controller is enough. The game asks for the
// page every frame and draws it in its own way; nothing here waits for the server.
#pragma once
#include "lobby.h"

namespace tw::net
{
    enum class Press { Up, Down, Left, Right, Ok, Back, Refresh, Kick };

    struct Choice { std::string id, name; };             // id goes to the server, name is shown
    struct Choices { std::vector<Choice> modes, maps, cars{}; bool alone = false; }; // no cars: no such row in the lobby
    // The ways to count in a deathmatch (scores.h). DOG EAT DOG is the one of Twisted Metal (2012), the others are TMB Online's.
    const std::vector<Choice> &scorings();
    const std::vector<Choice> &balances();               // the host's choice; both are TMB Online's

    // How the game lays a page out (runtime/tmb_multiplayer.cpp). Plain: one list in the middle.
    enum class Look { Plain, List, Setup, Lobby };
    struct Row { std::string left, right; bool chosen = false, usable = true, setting = false; std::vector<std::string> cols{}; }; // cols: between left and right
    struct Spoken { std::string who, text; bool own = false; }; // a line of chat; without who: the game's news
    struct Page
    {
        Look look = Look::Plain;
        std::string title, notice, help;
        std::string name, count;                         // on the plate: whose match, how many are in
        std::string map;                                 // the map's id, for its picture
        std::vector<std::string> head;                   // what the columns of the list are called
        std::vector<std::pair<std::string, std::string>> info, hints; // the match's settings; buttons ("X", "O", "S", "T") and what they do
        std::vector<Spoken> chat;
        std::string say;                                 // being written
        bool chatOpen = false;
        std::vector<Row> rows;                           // buttons and settings; in the list also the matches
        std::vector<Row> people;                         // the lobby: who is here
        bool busy = false;
    };

    // What the pages need of the lobby; Lobby fits, and so does a stand-in for tests.
    struct Desk
    {
        std::function<Lobby::State()> state;
        std::function<void()> connect, refresh, leave, start, clearNotice;
        std::function<void(const Setup &, const std::string &)> create;
        std::function<void(uint32_t, const std::string &)> join;
        std::function<void(bool)> ready;
        std::function<void(const Setup &)> setup;
        std::function<void(const std::string &)> kick;
        std::function<void()> chooseCar{};               // opens the game's own car select; not set: left and right change the car
        std::function<void(const std::string &now)> chooseMap{}; // likewise its level select
        static Desk of(Lobby &lobby, std::string name);
        static Desk of(class Lan &lan, std::string name);     // lan.cpp
    };

    class Pages
    {
    public:
        enum class At { Connecting, List, Create, Password, Lobby, Playing, Closed };
        Pages(Desk desk, Choices choices);
        void open();
        void press(Press p);
        void type(char32_t c);                           // the keyboard, on pages with a password; 8: delete
        Page page();                                     // also follows what the server says
        At at() const { return at_; }                    // Playing: the game takes over. Closed: back to the menu
        const Setup &setup() const { return setup_; }
        const std::string &car() const { return car_; }  // the chosen one of Choices::cars
        void car(const std::string &id) { car_ = id; }
        void map(const std::string &id) { for (const Choice &m : choices_.maps) if (m.id == id) { if (at_ == At::Create) setup_.map = id; else if (at_ == At::Lobby) lobbyMap(id); } }

    private:
        struct Item { enum What { Title, Match, NewMatch, Refresh, Again, Mode, Map, Balance, Scoring, Kills, Points, Minutes, Players, Bots, Traffic, Late, Password, Make, Ready, Start, Car, Setup, Leave, Enter } what; uint32_t id = 0; };
        std::vector<Item> items() const;
        void follow();
        void go(At at) { if (at_ != at) at_ = at, focus_ = 0, sure_ = false; }
        void change(Item::What what, int by);
        void lobbyMap(const std::string &id);            // the host's, in the lobby: at once for everybody
        void ok(const Item &i);
        std::string name(const std::vector<Choice> &c, const std::string &id) const;
        bool everybodyReady() const;
        bool enough() const { return now_.match.members.size() > 1 || choices_.alone; }
        std::string option(const char *name) const;

        const Desk desk_;
        const Choices choices_;
        Lobby::State now_;
        Setup setup_;
        std::string title_, password_, own_, car_;
        At at_ = At::Closed;
        int focus_ = 0;
        uint32_t wanted_ = 0;                            // the locked match the password is for
        bool changing_ = false, sure_ = false;           // the host changes the setup; "leave?" was asked
    };
}
