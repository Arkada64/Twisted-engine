// Online map data (BALANCE is separate: runtime/tmb_rules.cpp). The files are TMBO's per-map JSON from
// D:\TMB Merge\reference\online\maps; nothing from them is compiled in.
//
// Pickups: PickupPTool::readPointsFromDisk (0x1565d8) is replaced when online and the map's file is found. It kills
// the disc pickups (KillPickups 0x1556c0), makes the online ones with the game's CreatePickup (0x1553e0, temporarily
// opening the unlockable kinds 10/12/15/16), then writes the map's respawn min/max waits (seconds, *60) into the
// Pickups arrays (+0x21a0 min, +0x21e4 max, +0x2228 next = 0) for kinds 0..16. The 18th entry (kind 17, full health)
// has no retail pickup kind and is left out.
//
// Road points and starts: AttractorPoints::attractInitAfterDbLoad (0x108bb0) gets all of the map's `start_points`
// written into the AttractorPoints play system (+0x155290) before the original counts them; stray points (width byte
// 0 or links to missing points, e.g. MINICITY) are dropped and the links renumbered. The game's start table (used
// only for places where cars start and come back) holds ONLY the points named by the map's `starts` field; each
// `starts` number is an index in `start_points`, and the other road points are kept for paths and directions. PRISON's
// `starts` already leaves out the four boat points (starts_boat). attractGetStartPoint (0x109430) is overridden online
// for the play system to use the whole start table, because the retail PRISON special case would skip entries 0..3.
#include "tmb_online_maps.h"
#include "tmb_native_blocks.h"
#include "tmb_original.h"
#include "tmb_rules.h"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace tmb::maps
{
    namespace
    {
        constexpr uint32_t kPickupRead = 0x001565d8u, kKillPickups = 0x001556c0u, kCreatePickup = 0x001553e0u;
        constexpr uint32_t kAttractInit = 0x00108bb0u, kAttractGetStart = 0x00109430u, kAttractInRange = 0x001095f0u;
        constexpr uint32_t kShellPointer = 0x004fad28u, kPickupsGameOffset = 0x0019be40u, kPlayAttractorOffset = 0x00155290u;
        constexpr uint32_t kGameLevel = 0x001b3db0u, kGameMode = 0x001ae650u, kShellLevelLocked = 0x001a1ccu;
        constexpr int kLevelCount = 21;
        const char *const kLevelNames[kLevelCount] = {
            "SUBURB", "JUNKYARD", "FREEWAY", "PRISON", "ROOFTOP", "CITY", "LOOP", "DEATH1", "DEATH2",
            "DEATH3", "DEATH4", "DEATH5", "DEATH6", "ROOFTOP2", "STADIUM", "SHIP", "ASYLUM", "MINICITY",
            "MINIBURB", "JUNK2", "ROOFBOSS"};
        constexpr uint32_t kAttractPointSize = 0x20u, kAttractWidth = 0x1cu, kAttractGroup = 0x1du,
                           kAttractLinkCount = 0x1eu, kAttractKind = 0x1fu, kAttractLinks = 0x10u;
        constexpr int kAttractMaxLinks = 6;
        uint32_t g_lastGame = 0u;
        bool g_onlineStartTable = false; // the play system's start table is the online map's starts list

        uint32_t word(const uint8_t *rdram, uint32_t address)
        {
            uint32_t value;
            std::memcpy(&value, tmb::blocks::guestAt(rdram, address & 0x1FFFFFCu, 4), 4);
            return value;
        }
        void setWord(uint8_t *rdram, uint32_t address, uint32_t value)
        {
            std::memcpy(tmb::blocks::guestAt(rdram, address & 0x1FFFFFCu, 4), &value, 4);
        }
        void setFlt(uint8_t *rdram, uint32_t address, float value)
        {
            setWord(rdram, address, std::bit_cast<uint32_t>(value));
        }
        void setByte(uint8_t *rdram, uint32_t address, uint8_t value)
        {
            *tmb::blocks::guestAt(rdram, address & 0x1FFFFFFu, 1) = value;
        }
        void setU16(uint8_t *rdram, uint32_t address, uint16_t value)
        {
            std::memcpy(tmb::blocks::guestAt(rdram, address & 0x1FFFFFEu, 2), &value, 2);
        }
        void setI16(uint8_t *rdram, uint32_t address, int16_t value)
        {
            std::memcpy(tmb::blocks::guestAt(rdram, address & 0x1FFFFFEu, 2), &value, 2);
        }
        int16_t getI16(const uint8_t *rdram, uint32_t address)
        {
            int16_t value;
            std::memcpy(&value, tmb::blocks::guestAt(rdram, address & 0x1FFFFFEu, 2), 2);
            return value;
        }

        // A small JSON parser: enough for the map files (objects, arrays, numbers, strings, booleans, null).
        struct Json
        {
            enum class Type { Null, Bool, Num, Str, Arr, Obj };
            Type type = Type::Null;
            bool boolean = false;
            double num = 0.0;
            std::string str;
            std::vector<Json> arr;
            std::map<std::string, Json> obj;

            const Json *get(const char *key) const
            {
                if (type != Type::Obj)
                    return nullptr;
                const auto it = obj.find(key);
                return it == obj.end() ? nullptr : &it->second;
            }
            double number(double fallback = 0.0) const { return type == Type::Num ? num : fallback; }
            int integer(int fallback = 0) const { return type == Type::Num ? static_cast<int>(num) : fallback; }
        };

        struct Parser
        {
            const std::string &text;
            size_t at = 0;
            explicit Parser(const std::string &s) : text(s) {}
            void space()
            {
                while (at < text.size() && std::isspace(static_cast<unsigned char>(text[at])))
                    ++at;
            }
            bool literal(const char *word)
            {
                const size_t n = std::strlen(word);
                if (text.compare(at, n, word) != 0)
                    return false;
                at += n;
                return true;
            }
            bool parse(Json &out)
            {
                space();
                if (at >= text.size())
                    return false;
                const char c = text[at];
                if (c == '{')
                    return parseObject(out);
                if (c == '[')
                    return parseArray(out);
                if (c == '"')
                {
                    out.type = Json::Type::Str;
                    return parseString(out.str);
                }
                if (c == 't' && literal("true"))
                {
                    out.type = Json::Type::Bool;
                    out.boolean = true;
                    return true;
                }
                if (c == 'f' && literal("false"))
                {
                    out.type = Json::Type::Bool;
                    out.boolean = false;
                    return true;
                }
                if (c == 'n' && literal("null"))
                {
                    out.type = Json::Type::Null;
                    return true;
                }
                return parseNumber(out);
            }
            bool parseString(std::string &out)
            {
                if (text[at] != '"')
                    return false;
                ++at;
                out.clear();
                while (at < text.size())
                {
                    char c = text[at++];
                    if (c == '"')
                        return true;
                    if (c == '\\' && at < text.size())
                    {
                        char e = text[at++];
                        if (e == 'n') out += '\n';
                        else if (e == 't') out += '\t';
                        else if (e == 'r') out += '\r';
                        else if (e == 'u' && at + 4 <= text.size()) { out += '?'; at += 4; }
                        else out += e;
                    }
                    else
                        out += c;
                }
                return false;
            }
            bool parseNumber(Json &out)
            {
                const size_t start = at;
                if (at < text.size() && (text[at] == '-' || text[at] == '+'))
                    ++at;
                bool digits = false;
                while (at < text.size() && (std::isdigit(static_cast<unsigned char>(text[at])) || text[at] == '.' ||
                                            text[at] == 'e' || text[at] == 'E' || text[at] == '+' || text[at] == '-'))
                {
                    if (std::isdigit(static_cast<unsigned char>(text[at])))
                        digits = true;
                    ++at;
                }
                if (!digits)
                    return false;
                out.type = Json::Type::Num;
                out.num = std::strtod(text.c_str() + start, nullptr);
                return true;
            }
            bool parseArray(Json &out)
            {
                out.type = Json::Type::Arr;
                ++at;
                space();
                if (at < text.size() && text[at] == ']')
                {
                    ++at;
                    return true;
                }
                while (at < text.size())
                {
                    Json item;
                    if (!parse(item))
                        return false;
                    out.arr.push_back(std::move(item));
                    space();
                    if (at < text.size() && text[at] == ',')
                    {
                        ++at;
                        continue;
                    }
                    if (at < text.size() && text[at] == ']')
                    {
                        ++at;
                        return true;
                    }
                    return false;
                }
                return false;
            }
            bool parseObject(Json &out)
            {
                out.type = Json::Type::Obj;
                ++at;
                space();
                if (at < text.size() && text[at] == '}')
                {
                    ++at;
                    return true;
                }
                while (at < text.size())
                {
                    space();
                    std::string key;
                    if (!parseString(key))
                        return false;
                    space();
                    if (at >= text.size() || text[at] != ':')
                        return false;
                    ++at;
                    Json value;
                    if (!parse(value))
                        return false;
                    out.obj[std::move(key)] = std::move(value);
                    space();
                    if (at < text.size() && text[at] == ',')
                    {
                        ++at;
                        continue;
                    }
                    if (at < text.size() && text[at] == '}')
                    {
                        ++at;
                        return true;
                    }
                    return false;
                }
                return false;
            }
        };

        bool readJson(const std::filesystem::path &path, Json &out)
        {
            std::ifstream file(path, std::ios::binary);
            if (!file)
                return false;
            std::ostringstream buffer;
            buffer << file.rdbuf();
            const std::string text = buffer.str();
            Parser parser(text);
            return parser.parse(out);
        }

        std::vector<std::filesystem::path> mapFolders()
        {
            std::vector<std::filesystem::path> folders;
            if (const char *env = std::getenv("TMB_ONLINE_MAPS_DIR"); env && *env)
            {
                folders.emplace_back(env);
                folders.emplace_back(std::filesystem::path(env) / "maps");
            }
            std::filesystem::path base = std::filesystem::current_path();
            for (int i = 0; i < 4; ++i)
            {
                folders.push_back(base / "online" / "maps");
                folders.push_back(base / "reference" / "online" / "maps");
                if (!base.has_parent_path() || base.parent_path() == base)
                    break;
                base = base.parent_path();
            }
            return folders;
        }

        std::optional<Json> loadMapFile(uint32_t level, std::filesystem::path &respawnPath)
        {
            const int index = static_cast<int>(level);
            if (index < 0 || index >= kLevelCount)
                return std::nullopt;
            const std::string name = std::string(kLevelNames[index]) + ".json";
            for (const auto &folder : mapFolders())
            {
                const auto path = folder / name;
                std::error_code ec;
                if (!std::filesystem::exists(path, ec))
                    continue;
                Json root;
                if (!readJson(path, root))
                    continue;
                const Json *online = root.get("online");
                if (!online)
                    continue;
                respawnPath = folder / "respawn_online.json";
                return *online;
            }
            return std::nullopt;
        }

        struct Pickup
        {
            int kind = 0;
            float pos[3] = {0.0f, 0.0f, 0.0f};
        };
        struct Point
        {
            int index = 0;
            float pos[3] = {0.0f, 0.0f, 0.0f};
            std::vector<int> links;
            int n = 0, flag = 0;
        };
        struct MapData
        {
            std::vector<Pickup> pickups;
            std::vector<Point> points;
            std::vector<int> starts;
            bool hasRespawn = false;
            float minWait[17] = {}, maxWait[17] = {};
        };

        MapData readMap(uint32_t level, const Json &online, const std::filesystem::path &respawnPath)
        {
            MapData data;
            if (const Json *pickups = online.get("pickups"); pickups && pickups->type == Json::Type::Arr)
            {
                for (const Json &item : pickups->arr)
                {
                    Pickup p;
                    if (const Json *kind = item.get("kind"))
                        p.kind = kind->integer();
                    if (const Json *pos = item.get("pos"); pos && pos->type == Json::Type::Arr && pos->arr.size() >= 3)
                        for (int i = 0; i < 3; ++i)
                            p.pos[i] = static_cast<float>(pos->arr[i].number());
                    data.pickups.push_back(p);
                }
            }
            if (const Json *points = online.get("start_points"); points && points->type == Json::Type::Arr)
            {
                for (const Json &item : points->arr)
                {
                    Point p;
                    if (const Json *index = item.get("index"))
                        p.index = index->integer();
                    if (const Json *pos = item.get("pos"); pos && pos->type == Json::Type::Arr && pos->arr.size() >= 3)
                        for (int i = 0; i < 3; ++i)
                            p.pos[i] = static_cast<float>(pos->arr[i].number());
                    if (const Json *links = item.get("links"); links && links->type == Json::Type::Arr)
                        for (const Json &link : links->arr)
                            p.links.push_back(link.integer());
                    if (const Json *n = item.get("n"))
                        p.n = n->integer();
                    if (const Json *flag = item.get("flag"))
                        p.flag = flag->integer();
                    data.points.push_back(std::move(p));
                }
            }
            if (const Json *starts = online.get("starts"); starts && starts->type == Json::Type::Arr)
                for (const Json &start : starts->arr)
                    data.starts.push_back(start.integer());

            Json respawn;
            if (!respawnPath.empty() && readJson(respawnPath, respawn))
            {
                const int index = static_cast<int>(level);
                if (index >= 0 && index < kLevelCount)
                {
                    const Json *entry = respawn.get(kLevelNames[index]);
                    const Json *minList = entry ? entry->get("min") : nullptr;
                    const Json *maxList = entry ? entry->get("max") : nullptr;
                    if (minList && maxList && minList->type == Json::Type::Arr && maxList->type == Json::Type::Arr)
                    {
                        data.hasRespawn = true;
                        for (int i = 0; i < 17 && i < static_cast<int>(minList->arr.size()) && i < static_cast<int>(maxList->arr.size()); ++i)
                        {
                            data.minWait[i] = static_cast<float>(minList->arr[i].number() * 60.0);
                            data.maxWait[i] = static_cast<float>(maxList->arr[i].number() * 60.0);
                        }
                    }
                }
            }
            return data;
        }

        // Guest functions on a copy of the thread's context (same pattern as runtime/tmb_menu.cpp).
        struct Guest
        {
            uint8_t *rdram;
            PS2Runtime *rt;
            R5900Context copy;
            uint32_t scratch = 0u;
            Guest(uint8_t *memory, const R5900Context *ctx, PS2Runtime *runtime) : rdram(memory), rt(runtime), copy(*ctx)
            {
                const uint32_t frame = (getRegU32(ctx, 29) - 0x400u) & ~0xFu;
                SET_GPR_U32(&copy, 29, frame);
                copy.leaving = 0;
                scratch = (frame + 0x40u) & 0x1FFFFFFu;
                copy.pc = 0u;
            }
            void call(void (*fn)(uint8_t *, R5900Context *, Runtime *), uint32_t address, std::initializer_list<uint32_t> args)
            {
                static constexpr int kArgs[] = {4, 5, 6, 7, 8};
                int i = 0;
                for (uint32_t a : args)
                    SET_GPR_U32(&copy, kArgs[i++], a);
                copy.pc = address;
                tmb::original(fn, rdram, &copy, rt);
            }
            uint32_t result() const { return getRegU32(&copy, 2); }
        };

        void pickupReadOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t pickups = getRegU32(ctx, 4);
            if (!tmb::rules::online() || pickups <= kPickupsGameOffset)
            {
                tmb::original(readPointsFromDisk__11PickupPToolP7Pickups_0x1565d8, rdram, ctx, runtime);
                return;
            }
            const uint32_t game = pickups - kPickupsGameOffset;
            g_lastGame = game;
            g_onlineStartTable = false;
            const uint32_t level = word(rdram, game + kGameLevel);
            std::filesystem::path respawnPath;
            const std::optional<Json> online = loadMapFile(level, respawnPath);
            if (!online)
            {
                tmb::original(readPointsFromDisk__11PickupPToolP7Pickups_0x1565d8, rdram, ctx, runtime);
                return;
            }
            const MapData data = readMap(level, *online, respawnPath);
            Guest g(rdram, ctx, runtime);
            g.call(&KillPickups__7Pickups_0x1556c0, kKillPickups, {pickups});

            const uint32_t shell = word(rdram, kShellPointer);
            const uint32_t savedMode = word(rdram, game + kGameMode);
            setWord(rdram, game + kGameMode, 1u); // modes 1 and 4 allow the unlockable pickup kinds
            constexpr int kLockedWords = 21;
            uint32_t savedLocks[kLockedWords] = {};
            if (shell != 0u)
            {
                for (int i = 0; i < kLockedWords; ++i)
                {
                    savedLocks[i] = word(rdram, shell + kShellLevelLocked + 4u * static_cast<uint32_t>(i));
                    setWord(rdram, shell + kShellLevelLocked + 4u * static_cast<uint32_t>(i), 1u);
                }
            }
            for (const Pickup &p : data.pickups)
            {
                setFlt(rdram, g.scratch, p.pos[0]);
                setFlt(rdram, g.scratch + 4u, p.pos[1]);
                setFlt(rdram, g.scratch + 8u, p.pos[2]);
                g.call(&CreatePickup__7PickupsiP8_fvector_0x1553e0, kCreatePickup,
                       {pickups, static_cast<uint32_t>(p.kind), g.scratch});
            }
            setWord(rdram, game + kGameMode, savedMode);
            if (shell != 0u)
                for (int i = 0; i < kLockedWords; ++i)
                    setWord(rdram, shell + kShellLevelLocked + 4u * static_cast<uint32_t>(i), savedLocks[i]);

            if (data.hasRespawn)
            {
                for (int i = 0; i < 17; ++i)
                {
                    setFlt(rdram, pickups + 0x21a0u + 4u * static_cast<uint32_t>(i), data.minWait[i]);
                    setFlt(rdram, pickups + 0x21e4u + 4u * static_cast<uint32_t>(i), data.maxWait[i]);
                    setFlt(rdram, pickups + 0x2228u + 4u * static_cast<uint32_t>(i), 0.0f);
                }
            }
            ctx->pc = getRegU32(ctx, 31);
        }

        bool writeAttractor(uint8_t *rdram, uint32_t self, const MapData &data)
        {
            const uint32_t points = word(rdram, self + 0u);
            const uint32_t starts = word(rdram, self + 4u);
            if (points == 0u || starts == 0u)
                return false;

            // Keep real road points: a zero width byte marks a stray entry (and terminates the game's point
            // list). Links to missing points are dropped from a kept point.
            std::map<int, int> rawIndex;
            std::vector<const Point *> valid;
            for (const Point &p : data.points)
            {
                if ((p.flag & 0xff) == 0)
                    continue;
                rawIndex[p.index] = static_cast<int>(valid.size());
                valid.push_back(&p);
            }
            if (valid.empty() || valid.size() >= 480u)
                return false;

            // Validate the spawn list before touching the game's tables. The start table is the spawn list
            // only: map `starts` entries (indices in start_points), remapped from raw point indices to the
            // compacted point table. An entry naming a missing or dropped point is skipped, as is a repeated
            // entry (like the disc loader's duplicate removal). All other road points stay out of the start
            // table so a car can only pick a start from `starts`.
            std::vector<int> startEntries;
            std::vector<char> usedStarts(valid.size(), 0);
            for (int rawStart : data.starts)
            {
                if (startEntries.size() >= 47u)
                    break;
                const auto it = rawIndex.find(rawStart);
                if (it == rawIndex.end())
                    continue;
                if (usedStarts[static_cast<size_t>(it->second)] != 0)
                    continue;
                usedStarts[static_cast<size_t>(it->second)] = 1;
                startEntries.push_back(it->second);
            }
            if (startEntries.empty())
                return false; // no usable starts: keep the disc's tables
            for (size_t i = 0; i < valid.size(); ++i)
            {
                const Point &p = *valid[i];
                const uint32_t dst = points + static_cast<uint32_t>(i) * kAttractPointSize;
                setFlt(rdram, dst + 0u, p.pos[0]);
                setFlt(rdram, dst + 4u, p.pos[1]);
                setFlt(rdram, dst + 8u, p.pos[2]);
                setWord(rdram, dst + 0xcu, 0u);
                for (int k = 0; k < kAttractMaxLinks; ++k)
                    setI16(rdram, dst + kAttractLinks + 2u * static_cast<uint32_t>(k), -1);
                int count = 0;
                for (int rawLink : p.links)
                {
                    if (count >= kAttractMaxLinks)
                        break;
                    const auto it = rawIndex.find(rawLink);
                    if (it == rawIndex.end())
                        continue;
                    setI16(rdram, dst + kAttractLinks + 2u * static_cast<uint32_t>(count), static_cast<int16_t>(it->second));
                    ++count;
                }
                setByte(rdram, dst + kAttractWidth, static_cast<uint8_t>(p.flag & 0xff));
                setByte(rdram, dst + kAttractGroup, static_cast<uint8_t>((p.flag >> 8) & 0xff));
                setByte(rdram, dst + kAttractLinkCount, static_cast<uint8_t>(std::min(count, static_cast<int>((p.n & 0xff) ? (p.n & 0xff) : count))));
                setByte(rdram, dst + kAttractKind, static_cast<uint8_t>((p.n >> 8) & 0xff));
            }
            const uint32_t terminator = points + static_cast<uint32_t>(valid.size()) * kAttractPointSize;
            for (uint32_t k = 0; k < kAttractPointSize; ++k)
                setByte(rdram, terminator + k, 0u);

            int entry = 0;
            for (int mapped : startEntries)
            {
                setU16(rdram, starts + 4u * static_cast<uint32_t>(entry), static_cast<uint16_t>(mapped));
                setU16(rdram, starts + 4u * static_cast<uint32_t>(entry) + 2u, 0u);
                ++entry;
            }
            setU16(rdram, starts + 4u * static_cast<uint32_t>(entry), 0xffffu);
            setU16(rdram, starts + 4u * static_cast<uint32_t>(entry) + 2u, 0u);
            return true;
        }

        void attractInitOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t self = getRegU32(ctx, 4);
            if (g_lastGame != 0u && self == g_lastGame + kPlayAttractorOffset)
            {
                g_onlineStartTable = false;
                if (tmb::rules::online())
                {
                    std::filesystem::path respawnPath;
                    const uint32_t level = word(rdram, g_lastGame + kGameLevel);
                    const std::optional<Json> online = loadMapFile(level, respawnPath);
                    if (online)
                        g_onlineStartTable = writeAttractor(rdram, self, readMap(level, *online, respawnPath));
                }
            }
            tmb::original(attractInitAfterDbLoad__15AttractorPoints_0x108bb0, rdram, ctx, runtime);
        }

        void attractGetStartOverride(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t self = getRegU32(ctx, 4);
            if (!tmb::rules::online() || !g_onlineStartTable || g_lastGame == 0u ||
                self != g_lastGame + kPlayAttractorOffset)
            {
                tmb::original(attractGetStartPoint__15AttractorPoints_0x109430, rdram, ctx, runtime);
                return;
            }
            const int count = static_cast<int>(word(rdram, self + 0x24cu));
            const uint32_t starts = word(rdram, self + 4u);
            if (count <= 0 || starts == 0u)
            {
                SET_GPR_U32(ctx, 2, 0xffffffffu); // no start point (-1), same as the game with no starts
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
            uint32_t picked = 0u;
            if (count > 1)
            {
                // The game's range picker treats low >= high as a different request (it picks a random point
                // instead of a start entry), so only ask it when there is more than one start entry.
                Guest g(rdram, ctx, runtime);
                g.call(&attractGetStartPointInRange__15AttractorPointsii_0x1095f0, kAttractInRange,
                       {self, 0u, static_cast<uint32_t>(count - 1)});
                picked = g.result();
                if (picked >= static_cast<uint32_t>(count))
                    picked = 0u;
            }
            const uint32_t entry = starts + 4u * picked;
            const int16_t point = getI16(rdram, entry);
            if (point < 0) // terminator or empty entry: never place a car there
            {
                SET_GPR_U32(ctx, 2, 0xffffffffu);
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
            setU16(rdram, entry + 2u, 1u);
            SET_GPR_U32(ctx, 2, static_cast<uint32_t>(static_cast<int32_t>(point)));
            ctx->pc = getRegU32(ctx, 31);
        }
    }

    void install(tmb::Registry &runtime)
    {
        runtime.registerFunction(kPickupRead, &pickupReadOverride);
        runtime.registerFunction(kAttractInit, &attractInitOverride);
        runtime.registerFunction(kAttractGetStart, &attractGetStartOverride);
    }
}
