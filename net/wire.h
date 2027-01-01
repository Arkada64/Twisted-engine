// What players tell each other in a match, as TMB Online does (reference/online/MATCH.md): a car's state many times a second,
// and events that must arrive. Every message is checked here before anything else sees it: a message that is too short, too
// long or holds a value the game could not have produced is dropped. Little endian, no pointers, no lengths taken on trust.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace tw::net
{
    constexpr int kCars = 8;
    constexpr int kPickups = 105, kObjects = 1500, kWeapons = 0x24, kRelics = 12, kBots = 2;

    struct Vec { float x = 0, y = 0, z = 0; };

    // MATCH.md 3. `move` is the way made in 1/60 s: the sender divides by the time that passed, never by drawn frames.
    struct CarState
    {
        enum Flag : uint8_t { Special = 1, Visible = 2, Air = 4, JustDied = 8, Running = 0x10, Dead = 0x20, NoInput = 0x40 };
        enum State : uint16_t { Crazy = 7, Jump = 8, Shield = 0x10, Frozen = 0x20, Invisible = 0x40, SpecialAxelShadow = 0x100 };
        Vec pos;
        float speed = 0, heading = 0, turn = 0, health = 0;
        uint32_t time = 0;               // the match clock, ms
        float moveX = 0, moveY = 0;      // units in 1/60 s
        uint16_t kind = 0x20;            // slot * 0x20: 0x20 Roadkill ... 0x1E0 Minion
        uint16_t states = 0, ammo = 0;
        uint8_t type = 1;                // 0 off, 1 player, 2 bot
        uint8_t weapon = 0, level = 0, flags = 0;
        std::array<uint8_t, 12> input{};  // what drives the car and the machine gun; the bridge knows which
    };

    // MATCH.md 5: a shot. Every PC flies its own copy.
    struct Shot
    {
        uint16_t id = 0;                 // of its shooter
        uint8_t weapon = 0, level = 0, ammo = 0;
        uint16_t kind = 0x20;            // the shooter's car
        int8_t target = -1;              // a car, -1: none
        int16_t object = -1;             // a thing on the map, -1: none
        uint8_t mode = 0;                // the game's own (0x20: a remote gas can and the like)
        Vec from, angle;
        float speed = 0;
    };
    struct ShotChange { uint16_t id = 0; uint8_t what = 0; Vec pos, angle; int8_t target = -1; int16_t object = -1; }; // what: 1 dropped, 2 exploded
    struct ShotEnd { uint16_t id = 0; };
    // Hits the shooter decides: Crazy 8's special, Darkside's ram, Axel's.
    struct SpecialHit { int8_t target = 0; uint8_t weapon = 0, mode = 0; float damage = 0; };
    // My car (or my bot); when, on the match clock. grade: what each car's share of the damage was worth (scores.h, Grade).
    struct Died { int8_t killer = -1; Vec from; uint32_t time = 0; std::array<uint8_t, kCars> grade{}; };
    struct Drain { float amount = 0; };                            // Parasite: health back to the one it is sent to

    struct PickupAsk { uint8_t pickup = 0; };                      // to the host
    struct PickupTaken { uint8_t pickup = 0; int8_t car = -1; };   // from the host; car -1: gone without a taker
    struct PickupNo { uint8_t pickup = 0; };                       // from the host to the one who asked
    struct PickupBack { uint8_t pickup = 0; };
    struct FullHealth { uint8_t place = 0, pickup = 0, before = 0, kind = 0; }; // the wandering full health: where it is, was
    struct ObjectGone { uint16_t object = 0; };
    struct WorldAsk {};                                            // I joined: what is gone already?
    struct WorldPickups { std::array<uint8_t, 14> there{}; };      // bit 7 of byte 0 = pickup 0
    struct WorldObjects { std::array<uint8_t, 188> gone{}; };
    struct RespawnAsk {};
    struct Respawn { int8_t car = 0; Vec pos, angle; };
    struct RelicAsk { uint8_t relic = 0; };
    struct Relic { uint8_t relic = 0; int8_t car = -1; uint8_t place = 0, state = 0; }; // from the host; relics.h
    struct RelicDrop { uint8_t struck = 0; Vec from; };            // my car lets go of its relic; struck: Relic Buster did it
    // The eight cars this match loads, the same on every PC: nobody can load one while it runs. From the host before the level loads, and
// for everybody who comes later: he drives the car of his slot. bots: the slots whose car a computer may drive.
struct GarageAsk {};
    struct Garage { std::array<uint16_t, kCars> kinds{}; uint8_t bots = 0; };
    // The start: everybody is held until all have loaded (TMB Online's synchronous entry). Whoever comes later is told at once that it runs.
    struct Loaded {};
    struct Go { uint32_t at = 0; };                                // from the host: when it begins or began, on the match clock
    struct Tally { std::array<uint16_t, kCars> killedBy{}; std::array<float, kCars> damageBy{}; std::array<uint32_t, kCars> given{}; std::array<uint16_t, kCars> helped{}; }; // a car's sums, from its owner; scores.h
    struct TallyLeft { std::array<uint16_t, kCars> kills{}; std::array<float, kCars> damage{}; std::array<uint32_t, kCars> given{}; std::array<uint16_t, kCars> helped{}; };     // from those who left; from the host
    struct Over { enum Why : uint8_t { Time, Kills, Points }; uint8_t why = Time; int8_t winner = -1; }; // from the host; -1: a draw
    struct Say { std::string text; };                              // chat; see sayable()

    using Event = std::variant<Shot, ShotChange, ShotEnd, SpecialHit, Died, Drain, PickupAsk, PickupTaken, PickupNo, PickupBack,
                               FullHealth, ObjectGone, WorldAsk, WorldPickups, WorldObjects, RespawnAsk, Respawn, RelicAsk, Relic, RelicDrop, Say, GarageAsk, Garage, Loaded, Go, Tally, TallyLeft, Over>;

    // The car an event speaks for, with the event (a host sends his bots' events too).
    struct CarEvent { uint8_t car = 0; Event event; };

    // A chat line: 1 to 160 bytes of proper UTF-8, nothing that cannot be seen or that turns the writing around.
    bool sayable(const std::string &text);

    std::vector<uint8_t> pack(uint8_t car, const CarState &s);
    std::vector<uint8_t> pack(const CarEvent &e);
    // Nothing: not a message the game could have sent.
    std::optional<std::pair<uint8_t, CarState>> unpackCar(const uint8_t *data, size_t size);
    std::optional<CarEvent> unpackEvent(const uint8_t *data, size_t size);
    bool fromHostOnly(const Event &e);
}
