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

    struct Row { std::string left, right; bool chosen = false, usable = true, setting = false; };
    struct Page
    {
        std::string title, notice, help;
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

    private:
        struct Item { enum What { Match, NewMatch, Refresh, Again, Mode, Map, Scoring, Kills, Points, Minutes, Players, Late, Password, Make, Ready, Start, Car, Setup, Leave, Enter } what; uint32_t id = 0; };
        std::vector<Item> items() const;
        void follow();
        void go(At at) { if (at_ != at) at_ = at, focus_ = 0, sure_ = false; }
        void change(Item::What what, int by);
        void ok(const Item &i);
        std::string name(const std::vector<Choice> &c, const std::string &id) const;
        bool everybodyReady() const, enough() const { return now_.match.members.size() > 1 || choices_.alone; }
        std::string option(const char *name) const;

        const Desk desk_;
        const Choices choices_;
        Lobby::State now_;
        Setup setup_;
        std::string password_, own_, car_;
        At at_ = At::Closed;
        int focus_ = 0;
        uint32_t wanted_ = 0;                            // the locked match the password is for
        bool changing_ = false, sure_ = false;           // the host changes the setup; "leave?" was asked
    };
}
