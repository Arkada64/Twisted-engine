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
#include <vector>

#include "tmb_port.h"

namespace tmb::multiplayer
{
    void install(tmb::Registry &runtime);

    // REVIEW_5 part 2: true while an ONLINE or LAN page is open (or the MULTIPLAYER page has ONLINE or LAN
    // selected). SPLIT SCREEN and all offline modes are false, so they keep the player's "pause in background".
    bool onlinePageOpen();

    enum class Button { Up, Down, Left, Right, Ok, Back, Refresh };
    struct Row
    {
        std::string left, right;
        bool chosen = false, usable = true, setting = false;
    };
    struct Page
    {
        std::string title, notice, help;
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

    // The window program's event watch (bozo/tmb_window.cpp) feeds the open page while the window has events.
    // All three may be called from another thread; they do nothing while no page is open for input.
    bool pageInputOpen();
    void pageButton(Button button);
    void pageText(char32_t character);
}
