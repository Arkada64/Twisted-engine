// Traffic sync, the game's side (REVIEW_10 part 4). All of it is off (Role::Off) until the net layer calls
// setRole(). With Role::Off the game behaves as before: the game drives the traffic, and the online rule of
// tmb_net_hooks.cpp (no fodderRespawn while tmb::rules::online()) stays as it was.
//
// The paper with the addresses, the byte cost and the research is docs/TRAFFIC_SYNC.md.
//
// Identity: at level load TheGame::InitializeFodderCars (0x131600) places the level's traffic (fodder) cars in a row
// of Vehicle records (stride 0x2d00) starting at TheGame::firstFodderCar (game + 0x1b28e8); the number placed is
// sdata->maxNumFodder (0x4fbd80), at most 33. The same level and the same game code give the same row on every PC.
// Car `ordinal` (0 .. count()-1) is `firstFodderCar + ordinal * 0x2d00`. Its stable `id` is its place in the game's
// vehicle list (Vehicle +0x20b8, set by TheGame::SetFodderCar), also the same on every PC.
//
// Roles:
//  - Host: the game drives the traffic as in retail. The net layer reads the cars (getCar) each fixed 1/60 s step
//    and sends the states, and calls poll(step) each step for the Wrecked / CameBack / Gone events. A hit the game
//    applies to a traffic car is reported as a Hit event (applied = 1) and must be sent to the guests.
//  - Guest: no AI and no respawn of its own (fodderUpdateInputs, highwayFodderUpdateInputs and HighwayDirector::spawn
//    are skipped for traffic cars, fodderRespawn does nothing). guestUpdate() takes the host's state; the car moves
//    to it in equal 1/60 s simulation steps (span = the host steps since the previous update, at most 60), and its
//    own hit attempts are refused and reported as a Hit event with applied = 0 (a request for the host). The host's
//    decisions arrive through applyHit / wreck / applyCameBack / applyGone, which run the game's own code once.
//
// All functions are for the game thread. Write calls and the apply* calls change the game's memory at once
// (apply* at the next game update); do not call them in the middle of a step (call them from the net layer's
// before/after step callbacks, as tmb_net_hooks.cpp's actions do).
#pragma once

#include "tmb_port.h"

#include <cstdint>
#include <functional>

namespace tmb::traffic
{
    void install(tmb::Registry &runtime);

    enum class Role : uint8_t
    {
        Off = 0, // retail: nothing is skipped, refused or rewritten
        Host = 1,
        Guest = 2
    };

    // One traffic car as the net layer sees it.
    struct State
    {
        int32_t ordinal = -1;         // 0 .. count()-1: firstFodderCar + ordinal * 0x2d00
        int32_t id = -1;              // vehicle-list place (Vehicle +0x20b8); stable on every PC
        uint32_t kind = 0;            // Vehicle +0x20a8 (traffic kinds 2000..2999)
        float x = 0, y = 0, z = 0;    // Vehicle +0x1d0 (the game position; the model's cs is at the same place)
        float heading = 0;            // model cs +0x68 (yaw, radians)
        float speed = 0;              // Vehicle +0x2c4 (signed)
        float health = 0, maxHealth = 0; // Vehicle +0x3f4, +0x3f0
        uint8_t alive = 0;            // 1: on the road (state 3 and not dead)
        uint8_t dead = 0;             // Vehicle +0x475 (wrecked; the game's blow-up ran)
        uint8_t state = 0;            // Vehicle +0x580 (0 unused/disabled, 3 traffic)
        uint8_t highway = 0;          // 1: FREE WAY highway car (HighwayDriver at Vehicle +0x200c)
        uint8_t lightState = 0;       // Vehicle +0x2090 (0 none, 1 damaged, 2 wrecked: fodderTakeHit)
        uint8_t braking = 0;          // Vehicle +0x212c
    };

    // ---- reading: any role, no side effect ----------------------------------------------------------------
    int count();                          // traffic cars placed at level load (0..33), the same on every PC
    int liveCount();                      // TheGame::fodderCount (game + 0x1b3dc8): how many are enabled now
    bool getCar(int ordinal, State &out);
    bool getCarById(int id, State &out);
    int idOf(int ordinal);                // -1 when there is no such car
    int ordinalOfId(int id);              // -1 when there is no such car

    // ---- writing: host (the game thread) ------------------------------------------------------------------
    bool setPlace(int ordinal, float x, float y, float z); // Vehicle +0x1d0 and the model cs position
    bool setHeading(int ordinal, float heading);           // model cs yaw +0x68
    bool setSpeed(int ordinal, float speed);               // Vehicle +0x2c4 and +0x2d4
    bool setHealth(int ordinal, float health);             // Vehicle +0x3f4, clamped to 0..maxHealth
    bool setKind(int ordinal, uint32_t kind);              // only restores the kind word: the model was loaded at level load
    bool setState(int ordinal, const State &state);        // place, heading, speed and health (above) in one call
    bool setAlive(int ordinal, bool alive);                // queued: the game's vehicleEnable(3) + vehicleResetStrength / vehicleDisable

    // ---- events -------------------------------------------------------------------------------------------
    enum class EventType : uint8_t
    {
        Hit = 0,     // the game's fodderTakeHit ran (host, applied 1), or a guest's local hit was refused (applied 0)
        Wrecked = 1, // host: a traffic car blew up (dead became 1)
        CameBack = 2, // host: a traffic car is on the road again (fodderRespawn, HighwayDirector::spawn or setAlive(true))
        Gone = 3     // host: a traffic car went off the road without a wreck (vehicleDisable: gameCheckNumFodder, a prune)
    };
    struct Event
    {
        EventType type = EventType::Hit;
        int32_t ordinal = -1;
        int32_t id = -1;
        float damage = 0;    // Hit: damage asked of the game
        int32_t from = 0;    // Hit: the game's `from` argument (the attacker's index word)
        float x = 0, y = 0, z = 0; // Hit: the hit point; Wrecked/CameBack/Gone: the car's position
        float health = 0;    // Hit: health before the hit; Wrecked: health at the wreck; CameBack: the new health
        uint8_t applied = 0; // Hit: 1 applied by the game, 0 refused here (guest's request for the host)
        uint64_t step = 0;   // the step given to poll() / guestUpdate(), or the last one
    };
    // Host: call at each fixed 1/60 s step (the step number), on the game thread. Scans the traffic table and
    // reports Wrecked, CameBack and Gone once each. A guest may call it too; it only records the step.
    void poll(uint64_t step);
    void setEventCallback(std::function<void(const Event &)> callback); // set: events come here at once; cleared: queue
    bool pollEvent(Event &event);                                        // takes the oldest queued event
    void clearEvents();

    // ---- guest --------------------------------------------------------------------------------------------
    // The host's state for one car, as received (step = the host's 1/60 s step number). The car moves from where it
    // is now to this state in equal simulation steps (span = steps since the previous update, 1..60).
    bool guestUpdate(int ordinal, const State &state, uint64_t step);
    // The host's word, through the game's own code (next game update; game thread):
    bool applyHit(int ordinal, int damage, int from);         // the game's fodderTakeHit once (damage, blinkers, the game's one explosion at 0)
    bool wreck(int ordinal, int from);                        // a lethal hit through fodderTakeHit when the car is still alive
    bool applyCameBack(int ordinal, const State &state, uint64_t step); // vehicleEnable(3), vehicleResetStrength, the state
    bool applyGone(int ordinal);                              // vehicleDisable: off the road, no explosion

    // ---- role and host migration --------------------------------------------------------------------------
    void setRole(Role role, uint64_t step = 0);
    Role role();
    // A guest becomes the host: the game's driving starts again from where the cars are now (no jump). Street cars
    // get their FodderDriver put back on the nearest path point on their next step. FREE WAY highway cars keep
    // their record and their place; see docs/TRAFFIC_SYNC.md ("Host leaves") for what is still missing there.
    void promote(uint64_t step = 0);
}
