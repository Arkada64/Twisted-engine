# Network hooks

These functions connect our own online code (`net/`, built separately) to the game. They are in
`runtime/tmb_net_hooks.h` and implemented in `runtime/tmb_net_hooks.cpp`.

The game has eight car slots (`TheGame::vehicles[8]`, numbers 0 to 7). Each car has its own position, speed, heading,
health, inputs and state. Online match rules run in fixed 1/60 second steps; drawing can run faster or slower and does
not change the rules. The step clock rounds to the nearest step (half a step of slack), so a normal 60 Hz frame runs
one step instead of alternating 0 and 2. Offline modes use the game's original update, unchanged.
`tmb::net::ruleStep()` is the number of fixed steps run so far. `TMB_TRACE_STEPS=1` prints every 600 game updates how
many frames ran 0, 1, 2 or 3+ steps.

## Test match

Start the game with `TMB_TEST_MATCH=1` and enter a match. The shell's match settings select one player car (Roadkill)
and seven computer cars of different kinds (Yellow Jacket, Outlaw, Spectre, Crazy 8, Sweet Tooth, Brimstone, Junkyard
Dog). The game loads eight real `Vehicle` records with their own models. After `Shell::InitPlayers` binds them:

- car 0 (the player car) is driven by the local pad;
- cars 1 to 7 become player-state remote slots, use the 18 input bytes written with `setCarInputs`, and have no camera,
  no HUD and no pad. Their `playerIndex` (+0x20b4) and `viewIndex` (+0x20c0) stay 0, `hasCamera` (+0x20bc) is 0, and
  the combo and frozen-pad handlers are skipped for them;
- they are removed from the AI list (`aiVehicles`, `aiCarCount`, `aiListCount`).

The test match switches the balance rules on (`tmb::rules::setOnline(true)`) before the level loads, so online map
files and balance values are used. The local HUD and camera stay the game's own; it is for testing the hooks and the
network code, not a finished game mode.

## Owner

The owner is kept outside the game's record. The values match MATCH.md section 2:

```cpp
enum class Owner : uint8_t { None = 0, Mine = 1, Other = 2, MyBot = 4, HostBot = 5, Watching = 6 };
bool setCarOwner(int car, Owner owner);
Owner getCarOwner(int car); // Owner::None if car is invalid
```

In the test match car 0 is `Mine` and cars 1 to 7 are `Other`.

## Car access

```cpp
#include "tmb_net_hooks.h"

bool tmb::net::attached();                 // true after the match has loaded
bool tmb::net::testMatch();                // true in TMB_TEST_MATCH=1
int  tmb::net::carCount();                 // 8 in the test match
bool tmb::net::carValid(int car);          // car is 0..7 and exists

struct tmb::net::CarState {
    float x, y, z;                         // position
    float speed;                           // signed speed along the drive direction
    float heading;                         // yaw in radians
    float health, maxHealth;
    uint8_t inputs[18];                    // the car's pad bytes
    uint32_t state;                        // 0 unused, 1 player, 2 AI, 3 traffic
    uint32_t kind;                         // car model kind
    uint32_t player;                       // player number
};

bool getCar(int car, CarState &state);
bool setCar(int car, const CarState &state);
```

Each value can also be read or written alone. All return `false` for an invalid or not yet attached car.

```cpp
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
```

Notes:

- `setCarPosition` also moves the car's model and collision test point.
- `setCarHeading` sets the yaw of the car's model (the game's heading value).
- `setCarHealth` keeps health between 0 and max health.
- The 18 input bytes are the car's own pad bytes (`Vehicle +0x584`). Write them with `setCarInputs`; the test match
  copies them into cars 1 to 7 every rule step.
- Write functions change the game's memory at once. Call them on the game thread (for example from the event callback
  or from a fixed-step hook), not at the same time as a rule step.

## Events

Events are kept in order. Without a callback, the queue keeps the newest 256 events. `pollEvent` takes the oldest one.

```cpp
enum class EventType : uint8_t { Shot, Damage, Death, Pickup };

struct Event {
    EventType type;
    int32_t car;        // Shot: shooter; Damage: victim; Death: victim; Pickup: the car
    int32_t other;      // Shot: target car or -1; Damage: attacker or -1
    int32_t kind;       // Shot: weapon type; Pickup: pickup kind (0..16)
    float value;        // Damage: damage amount
    float x, y, z;      // Shot: spawn point; Damage/Death: car position; Pickup: pickup position
    uint64_t step;      // fixed 1/60 s rule step when it happened
};

void setEventCallback(std::function<void(const Event &)> callback);
bool pollEvent(Event &event);
void clearEvents();
```

| Event | When | Fields |
|---|---|---|
| `Shot` | `TheGame::CreateWeapon` makes a weapon | `car` shooter, `other` target, `kind` weapon type, `x/y/z` spawn point |
| `Damage` | `Vehicle::vehicleTakeHit` lowered the car's health | `car` victim, `other` attacker, `value` health lost, `x/y/z` victim position |
| `Death` | `Vehicle::vehicleBlowUpCar` runs | `car` victim, `x/y/z` victim position |
| `Pickup` | `Pickups::TakeHit` took the pickup (its model is hidden) | `car` car, `kind` pickup kind, `x/y/z` pickup position |

The callback runs on the game thread. A function set with `setEventCallback` receives each event at once; if no
callback is set, use `pollEvent` or `clearEvents`.

## Other online pieces

- **Rules switch:** `tmb::rules::setOnline(bool)` selects TMBO's balance values (online/LAN) or retail's (offline).
  `tmb::rules::online()` reads it. Online match code must turn it on before the match loads and off when it ends.
- **Maps:** when the rules switch is on, pickups, all road points, the places where cars may start and come back
  (`starts`, indices into `start_points`) and respawn times load from `online/maps/<map>.json` and
  `online/maps/respawn_online.json`. Set `TMB_ONLINE_MAPS_DIR` to point at another folder. If a map file is missing
  or has no usable `starts`, the disc data stays in use.
- **Old lockstep online:** The Bozos' old lockstep code is not used by these hooks and is hidden from the MULTIPLAYER
  menu. Our online code never waits for another player's frame or input.
