// ONLINE and LAN from the menu to the match: makes the connection when a page is opened, hands the pages on, lets the room follow.
// Does not know the game (plug.cpp does). Everything on the game's thread; the constructor and destructor while it does not run.
#pragma once
#include "hud.h"
#include "lan.h"

namespace tw::net
{
    class Online
    {
    public:
        struct Settings
        {
            std::string name;                        // from the launcher; empty: one is made up
            std::string server;                      // ServerAddress::parse; empty: ONLINE says that there is none yet
            std::string pass;                        // from the launcher (TMB_PASS): who is logged in there. Our server lets nobody in without one
            std::string maps = "online/maps", build = "dev";
            std::function<void(uint16_t now, std::function<void(uint16_t)> picked)> chooseCar{}; // the game's own car select
            std::function<void(const std::string &now, const std::vector<std::string> &open, std::function<void(const std::string &)> picked)> chooseMap{}; // its level select
            uint16_t lanDoor = 7781;
            bool alone = false;                      // a test with one PC: matches start without a second player (the server never counts them)
            bool onlyThisPc = false;                 // tests
        };
        Online(Settings settings, Game &game, std::function<void(Room *)> attach); // attach: before anything of a room is used; nullptr: no more
        ~Online();

        void open(bool lan);
        bool page(Page &out);                        // every frame while a page is open; may start the match. false: back to the menu
        void press(Press p);
        void type(char32_t c);
        void close();                                // the page was left in some other way

        Room *room() { return room_.get(); }
        Hud &hud() { return hud_; }
        void car(uint16_t kind);
        static const std::vector<Choice> &cars(), &maps();

    private:
        const Settings settings_;
        Game &game_;
        const std::function<void(Room *)> attach_;
        std::string name_, problem_;
        std::string car_;
        Hud hud_;
        void leave() { if (lobby_) lobby_->leave(); else if (lan_) lan_->leave(); }
        std::unique_ptr<Lobby> lobby_;
        std::unique_ptr<Lan> lan_;
        std::unique_ptr<Room> room_;
        std::unique_ptr<Pages> pages_;
        std::thread closing_;                        // saying goodbye to the server can take a second
    };
}
