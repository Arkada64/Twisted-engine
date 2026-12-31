// MULTIPLAYER's own page (ONLINE / LAN / SPLIT SCREEN): our entry point to online and LAN play, drawn with the
// game's font and read through uiGetInput, as the PC SETTINGS pages are (runtime/tmb_menu.cpp). SPLIT SCREEN hands
// over to the game's own screen 2 (uiGameModes_MP), which keeps the local split-screen choices as they are.
#pragma once

#include "tmb_port.h"

namespace tmb::multiplayer
{
    void install(tmb::Registry &runtime);
}
