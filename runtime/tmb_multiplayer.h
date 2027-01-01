// MULTIPLAYER's own page (ONLINE / LAN / SPLIT SCREEN): our entry point to online and LAN play, drawn with the
// game's font and read through uiGetInput, as the PC SETTINGS pages are (runtime/tmb_menu.cpp). SPLIT SCREEN hands
// over to the game's own screen 2 (uiGameModes_MP), which keeps the local split-screen choices as they are.
#pragma once

#include "tmb_port.h"

namespace tmb::multiplayer
{
    void install(tmb::Registry &runtime);

    // REVIEW_5 part 2: true while an ONLINE or LAN page is open (or the MULTIPLAYER page has ONLINE or LAN
    // selected). SPLIT SCREEN and all offline modes are false, so they keep the player's "pause in background".
    bool onlinePageOpen();
}
