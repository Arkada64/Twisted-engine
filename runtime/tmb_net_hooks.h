// Network hooks for the game (see docs/NET_HOOKS.md). Car 0..7 are the game's eight vehicle slots; in the test
// match (TMB_TEST_MATCH=1) the cars the level has (up to eight slots) become player car slots, slot 0 driven by the
// local pad and the others by the inputs written with setCarInputs(). Events are queued in order and polled with pollEvent() or delivered to the
// callback set with setEventCallback(). The match rules advance in fixed 1/60 s steps.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>

#include "tmb_port.h"

namespace tmb::net
{
    // MATCH.md section 2: who a car belongs to (kept outside the game's Vehicle record).
    enum class Owner : uint8_t
    {
        None = 0,
        Mine = 1,     // my own car
        Other = 2,    // another player's car
        MyBot = 4,    // a bot I run (I am the host)
        HostBot = 5,  // a bot the host runs
        Watching = 6  // I am only watching
    };

    enum class EventType : uint8_t
    {
        Shot,   // a weapon was created: car = shooter, other = target (-1 none), kind = weapon type, position = spawn point
        Damage, // a car lost health: car = victim, other = attacker (-1 none), value = damage taken
        Death,  // a car blew up: car = victim
        Pickup  // a car took a pickup: car = car, kind = pickup kind (0..16), position = pickup position
    };

    struct Event
    {
        EventType type = EventType::Shot;
        int32_t car = -1;
        int32_t other = -1;
        int32_t kind = -1;
        float value = 0.0f;
        float x = 0.0f, y = 0.0f, z = 0.0f;
        uint64_t step = 0; // fixed 1/60 s rule step when it happened
    };

    struct CarState
    {
        float x = 0.0f, y = 0.0f, z = 0.0f; // position
        float speed = 0.0f;                 // signed speed along the drive direction (game units / frame)
        float heading = 0.0f;               // yaw (radians)
        float health = 0.0f, maxHealth = 0.0f;
        uint8_t inputs[18] = {};            // the car's pad bytes (+0x584..+0x595)
        uint32_t state = 0;                 // +0x580: 0 unused, 1 player, 2 AI, 3 traffic
        uint32_t kind = 0;                  // +0x20a8 model/car kind
        uint32_t player = 0;                // +0x20b4 player number
    };

    void install(tmb::Registry &runtime);

    // Test match (TMB_TEST_MATCH=1): the shell match settings load one player and seven computer cars; after
    // InitPlayers cars 1..7 become remote player slots with their own models. Slot 0 is driven locally.
    bool testMatch();
    bool attached();
    int carCount(); // the game's vehicle count, 0..8
    bool carValid(int car);

    // Per-car access. Car numbers are 0..7. Setters return false for an invalid/unattached car.
    bool getCar(int car, CarState &state);
    bool setCar(int car, const CarState &state);

    bool getCarPosition(int car, float &x, float &y, float &z);
    bool setCarPosition(int car, float x, float y, float z);
    bool getCarSpeed(int car, float &speed);
    bool setCarSpeed(int car, float speed);
    bool getCarHeading(int car, float &heading);
    bool setCarHeading(int car, float heading);
    bool getCarHealth(int car, float &health, float *maxHealth = nullptr);
    bool setCarHealth(int car, float health);
    bool getCarInputs(int car, uint8_t out[18]);
    bool setCarInputs(int car, const uint8_t inputs[18]);
    bool getCarState(int car, uint32_t &state);
    bool setCarState(int car, uint32_t state);

    // Owner side table (not stored in Vehicle +0x20b4, which the game uses as a 0..3 player index).
    bool setCarOwner(int car, Owner owner);
    Owner getCarOwner(int car); // Owner::None if car is invalid

    // Events. setEventCallback runs on the game thread when the event happens; pollEvent takes the oldest queued
    // event without a callback. Without a callback up to 256 events are kept, oldest dropped first.
    void setEventCallback(std::function<void(const Event &)> callback);
    bool pollEvent(Event &event);
    void clearEvents();

    uint64_t ruleStep(); // number of fixed 1/60 s rule steps run so far
    // Internal: called once per fixed 1/60 s rule step by runtime/tmb_overrides.cpp.
    void onRuleStep(uint8_t *rdram, uint32_t game);
}
