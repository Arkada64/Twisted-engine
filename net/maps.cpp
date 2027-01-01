#include "maps.h"
#include "json.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

namespace tw::net
{
    namespace
    {
        // Only these: the name comes from another PC and becomes part of a path.
        constexpr const char *kMaps[] = {"SUBURB", "JUNKYARD", "FREEWAY", "PRISON", "ROOFTOP", "CITY", "LOOP", "DEATH1", "DEATH2", "DEATH3", "DEATH4", "DEATH5", "DEATH6",
                                         "ROOFTOP2", "STADIUM", "SHIP", "ASYLUM", "MINICITY", "MINIBURB", "JUNK2", "ROOFBOSS"};
        bool vec(const Json &j, Vec &v)
        {
            if (j.list.size() != 3) return false;
            float *to[] = {&v.x, &v.y, &v.z};
            for (int i = 0; i < 3; ++i)
            {
                if (j.list[i].type != Json::Type::Number || !(std::fabs(j.list[i].number) < 50000)) return false;
                *to[i] = static_cast<float>(j.list[i].number);
            }
            return true;
        }
        const char *known(const std::string &name)
        {
            std::string up = name;
            for (char &c : up) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
            for (const char *m : kMaps) if (up == m) return m;
            return nullptr;
        }
        bool file(const std::string &path, std::string &out)
        {
            std::ifstream f(path, std::ios::binary);
            std::stringstream s;
            if (!f || !(s << f.rdbuf())) return false;
            out = s.str();
            return true;
        }
    }

    std::optional<MapData> readMap(const std::string &map, const std::string &respawn, const std::string &name, std::string &error)
    {
        const char *m = known(name);
        Json a, b;
        if (!m) return error = "no such map: " + name.substr(0, 40), std::nullopt;
        if (!Json::parse(map, a) || !Json::parse(respawn, b)) return error = std::string("the map's files cannot be read: ") + m, std::nullopt;
        const Json &o = a["online"], &w = b[m];
        MapData d;
        for (const Json &p : o["pickups"].list)
        {
            Vec v;
            const long long kind = p["kind"].whole(0, 16, -1);
            if (kind < 0 || !vec(p["pos"], v)) return error = std::string("a pickup is not right: ") + m, std::nullopt;
            d.pickups.kinds.push_back(static_cast<uint8_t>(kind)), d.pickupAt.push_back(v);
        }
        for (const Json &p : o["start_points"].list)
        {
            RoadPoint r;
            if (!vec(p["pos"], r.pos)) return error = std::string("a road point is not right: ") + m, std::nullopt;
            for (const Json &l : p["links"].list) if (const long long x = l.whole(0, 65535, -1); x >= 0) r.links.push_back(static_cast<uint16_t>(x));
            d.points.push_back(r);
        }
        for (const Json &s : o["starts"].list) if (const long long x = s.whole(0, static_cast<long long>(d.points.size()) - 1, -1); x >= 0) d.starts.push_back(static_cast<uint16_t>(x));
        for (const Json &s : o["drop_spots"].list) { Vec v; if (vec(s, v)) d.relicSpots.push_back(v); }
        if (d.pickups.kinds.empty() || d.pickups.kinds.size() > static_cast<size_t>(kPickups) || d.starts.empty() || w["min"].list.size() != 18 || w["max"].list.size() != 18)
            return error = std::string("the map's files are not whole: ") + m, std::nullopt;
        for (int i = 0; i < 18; ++i)
            d.pickups.min[i] = static_cast<float>(w["min"].list[i].whole(1, 3600, 60)), d.pickups.max[i] = static_cast<float>(w["max"].list[i].whole(1, 3600, 60));
        const std::string big = m;
        d.pickups.fullHealth = big == "SUBURB" || big == "FREEWAY" || big == "PRISON" || big == "ROOFTOP" ? 2 : 1;
        return d;
    }

    std::optional<MapData> loadMap(const std::string &folder, const std::string &name, std::string &error)
    {
        std::string a, b;
        const char *m = known(name);
        if (!m) return error = "no such map: " + name.substr(0, 40), std::nullopt;
        if (!file(folder + "/" + m + ".json", a) || !file(folder + "/respawn_online.json", b)) return error = std::string("the map's files are missing: ") + m, std::nullopt;
        return readMap(a, b, name, error);
    }
}
