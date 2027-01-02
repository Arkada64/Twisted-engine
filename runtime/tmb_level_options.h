// Level options (REVIEW_9 part 4): pedestrians, traffic and the online start state of PRISON (runtime/tmb_level_options.cpp).
// Every option stays as in retail until somebody calls it. Offline nothing calls them, so offline stays as in retail.
// Each option is a host or player decision made for a match; reset() puts all three back and is for endMatch.
#pragma once

#include "tmb_port.h"

namespace tmb::level
{
    void install(tmb::Registry &runtime);

    // The match's pedestrian switch: false = no pedestrians in a match, no burning people and no electrocuted
    // prisoners in PRISON. It acts only while tmb::rules::online() is true (online and LAN matches); offline and the
    // menus keep the game's pedestrians.
    void setPedestrians(bool on);

    // The player's own wish (the launcher's Settings switch, on by default), handed to the game at start as
    // --pedestrians 0/1 (REVIEW_10 1). It is kept apart from the match switch so net/bridge.cpp's reset() at the end of
    // a match puts the next match back to the player's wish, not always to on. Offline stays as in retail.
    void setPlayerPedestrians(bool on);

    // The host's choice, called before startMatch and the same on every PC of the match: false = no traffic cars at
    // all, also none standing around (street fodder and FREE WAY highway fodder). FREE WAY keeps its toll gates.
    void setTraffic(bool on);

    // What TMBO starts with already destroyed or moved: false = the retail start. Now: PRISON (level 3), the prison
    // ship already docked at the prison (docked state, bridge up), before the first step, with no sound, explosion or
    // points from the docking.
    void setOnlineStart(bool on);

    // Put all three back for the next match: pedestrians on, traffic on, online start off (call from endMatch).
    void reset();
}
