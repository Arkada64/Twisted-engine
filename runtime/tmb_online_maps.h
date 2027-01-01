// Online map set-up: when the rules switch is on (online/LAN), pickups, all road points (start_points), the places
// where cars may start and come back (starts, each number an index in start_points) and respawn times come from
// online/maps/<map>.json (the "online" part) and online/maps/respawn_online.json. Offline modes keep the disc's
// own data untouched. The map files are game data and stay outside the repository (TMB_ONLINE_MAPS_DIR can name the
// folder; otherwise online/maps is looked for under the working directory and its parents).
#pragma once

#include "tmb_port.h"

namespace tmb::maps
{
    void install(tmb::Registry &runtime);
}
