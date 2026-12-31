// Online rules switch: when on, the game uses TMBO's balance values from BALANCE.md (weapon/special tunables and the
// changed car values); when off, every offline mode keeps retail's values. Offline is the default. Online/LAN match
// set-up calls setOnline(true) for the match and setOnline(false) when it ends; TMB_ONLINE=1 turns it on for tests.
#pragma once

#include "tmb_port.h"

namespace tmb::rules
{
    void install(tmb::Registry &runtime);
    void setOnline(bool on);
    bool online();
    // Writes the tunables for the current switch state (called at the start of each rule step).
    void apply(uint8_t *rdram);
}
