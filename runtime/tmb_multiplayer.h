// MULTIPLAYER's own page (ONLINE / LAN / SPLIT SCREEN): our entry point to online and LAN play, drawn with the
// game's font and read through uiGetInput, as the PC SETTINGS pages are (runtime/tmb_menu.cpp). SPLIT SCREEN hands
// over to the game's own screen 2 (uiGameModes_MP), which keeps the local split-screen choices as they are.
//
// ONLINE and LAN show NOT READY YET while no Pages are set. With setPages(), choosing ONLINE or LAN opens that page;
// the page is drawn every frame, its buttons and typing are passed on, and the page ends when its page callback
// returns false (back to ONLINE / LAN / SPLIT SCREEN) or when the game leaves screen 2 some other way (closed).
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "tmb_port.h"

namespace tmb::multiplayer
{
    void install(tmb::Registry &runtime);

    // REVIEW_5 part 2: true while an ONLINE or LAN page is open. The MULTIPLAYER top page, SPLIT SCREEN and all
    // offline modes are false, so they keep the player's "pause in background".
    bool onlinePageOpen();

    enum class Button { Up, Down, Left, Right, Ok, Back, Refresh };
    // How a page is laid out. Plain: one list. The others: the metal plate with the list of games, the settings of a
    // match, or the lobby (players, settings, chat).
    enum class Look { Plain, List, Setup, Lobby };
    struct Row
    {
        std::string left, right;
        bool chosen = false, usable = true, setting = false;
        std::vector<std::string> cols{}; // List and Lobby: the columns between left and right
    };
    struct Spoken
    {
        std::string who, text; // without who: news
        bool own = false;
    };
    struct Page
    {
        Look look = Look::Plain;
        std::string title, notice, help;
        std::string name, count, map;
        std::vector<std::string> head;
        std::vector<std::pair<std::string, std::string>> info, hints; // hints: "X", "O", "S", "T" or "", and the words
        std::vector<Spoken> chat;
        std::string say;
        bool chatOpen = false;                           // somebody writes: the chat takes the lower half
        std::vector<Row> rows, people;
        bool busy = false;
    };
    struct Pages
    {
        std::function<void(bool lan)> open;      // ONLINE or LAN was chosen
        std::function<bool(Page &)> page;        // every frame while open; false: back to ONLINE / LAN / SPLIT SCREEN
        std::function<void(Button)> press;       // one call for each press
        std::function<void(char32_t)> type;      // typed characters, 8 = delete
        std::function<void()> closed;            // the page was left some other way
    };
    void setPages(Pages pages);                  // not set: NOT READY YET, as now

    // The game's own car select (screen 3) from an open page, and back to it: call it from `press`. `picked` gets the
    // car's kind (slot * 0x20), or is not called when the player goes back without one. Every car is open there. The
    // page goes on being asked every frame, so a match can begin meanwhile.
    void chooseCar(uint32_t now, std::function<void(uint32_t kind)> picked);
    // The same with the game's own level select (screen 5): only the maps of `open` are offered there ("suburb",
    // "junkyard", "freeway", ...: the level table's names, any case).
    void chooseLevel(const std::string &now, const std::vector<std::string> &open, std::function<void(const std::string &map)> picked);

    // The window program's event watch (bozo/tmb_window.cpp) feeds the open page while the window has events.
    // All three may be called from another thread; they do nothing while no page is open for input.
    bool pageInputOpen();
    void pageButton(Button button);
    void pageText(char32_t character);
}
