// What a match needs to know about a map: online/maps/<MAP>.json and respawn_online.json, which come with the game.
#pragma once
#include "pickups.h"
#include "relics.h"

namespace tw::net
{
    struct MapData
    {
        PickupRules pickups;
        std::vector<Vec> pickupAt;                   // where each pickup is
        std::vector<Vec> relicSpots;
        std::vector<RoadPoint> points;
        std::vector<uint16_t> starts;
    };
    // `name`: as in the lobby ("suburb"). Nothing when it is not one of the game's maps or the files are not good.
    std::optional<MapData> loadMap(const std::string &folder, const std::string &name, std::string &error);
    std::optional<MapData> readMap(const std::string &map, const std::string &respawn, const std::string &name, std::string &error);
}
