# Traffic sync: the game's side (REVIEW_10 part 4)

Paper first, then the code in `runtime/tmb_traffic.cpp/.h`. The network part (packets, who sends what and when,
the host's choice of traffic on/off) stays in `net/`; this file only gives the game's side the net layer calls.
**All of it is off (`Role::Off`) until the net layer calls `tmb::traffic::setRole()`.** With `Role::Off` the
game behaves as before (the game drives the traffic; `Vehicle::fodderRespawn` keeps the rule of
`runtime/tmb_net_hooks.cpp`: nothing while `tmb::rules::online()`).

Sources: `decomp/src` (`game.cpp`, `fodder.cpp`, `fodderdriver.cpp`, `trafficdirector.cpp`, `vehicle.cpp`),
`decomp/src/records/Vehicle.h`, `TheGame.h`, `FodderDriver.h`, `AttractPoint.h`, `AttractorPoints.h`,
`HighwayDriver.h`, `docs/LEVEL_OPTIONS.md` and `reference/traffic` (Ark's mod: same routines, other addresses
from a later build). Nothing here was run in the game; what is proved by the decompiled code is marked as such,
the rest is named as an assumption.

## 1. How many traffic cars, and a number for each that is the same on every PC

The game's traffic (fodder) cars are ordinary `Vehicle` records (stride `0x2d00`) in the game's vehicle list
(`game + 0 * 0x2d00`, count `TheGame::vehicleCount` = `game + 0x1b3db4`). At every level load
`TheGame::InitializeFodderCars` (`0x131600`, hooked by `runtime/tmb_level_options.cpp` for the host's traffic
off switch) scans that list from slot 0 in order and takes every vehicle whose kind (`Vehicle +0x20a8`) is in
`2000..2999` (`0x7d0..0xbb7`; kinds under `2288` are the FREE WAY highway ones). The first one it finds is
stored in `TheGame::firstFodderCar` (`game + 0x1b28e8`); for each one it calls `TheGame::SetFodderCar`
(`0x131848`) with the car's **vehicle-list slot** (`+0x20b8` = `carSlot`) and a running **fodder number**
(`+0x20b4` = `playerIndex` = 0, 1, 2 ...). The cars placed stay in a row starting at `firstFodderCar`, one
stride apart (`gameCheckNumFodder`, `0x131a10`, enables `firstFodderCar + i * 0x2d00` for `i < newNumFodder`).

- `sdata->maxNumFodder` (`0x4fbd80`) is the number of traffic cars placed at load: at most 33 (`0x21`) with
  one player, 15 with two or three players; in game mode 4 or with 3+ players and no candidate it is 0
  (`InitializeFodderCars`). `sdata->newNumFodder` (`0x4fbd84`) is the number the game wants on the road now;
  `TheGame::fodderCount` (`game + 0x1b3dc8`) is the number enabled now (`gameCheckNumFodder` keeps them equal).
- **Stable identity.** Every PC loads the same level data and runs the same scan over the same vehicle list in
  the same order, so the row is the same on every PC. `tmb::traffic` numbers a traffic car two ways:
  - `ordinal` = 0 .. `count()-1`: `firstFodderCar + ordinal * 0x2d00` (the game's own fodder number, also the
    `+0x20b4` SetFodderCar writes); `count()` = `sdata->maxNumFodder`, capped at 33 and at `vehicleCount`.
  - `id` = `Vehicle +0x20b8` (`carSlot`): the car's place in the game's vehicle list. Traffic cars are loaded
    before the eight player/AI cars (the net hooks' `refreshCarPlacesLocked` skips kinds `>= 0x400`), so the
    ids of the traffic cars are usually 0 .. count-1 and the eight match cars come after them.
  Both are fixed from level load on; neither depends on a random number, the camera or the players. The net
  layer can put `ordinal` (1 byte, 0..32) or `id` (2 bytes) in its packets; `idOf(ordinal)` /
  `ordinalOfId(id)` convert.
- Random numbers only choose where a car **drives** and **respawns** (section 7), never which car exists.
- The FREE WAY highway cars are the same records; the ones with `kind < 2288` (on level 2) get a
  `HighwayDriver` record at `Vehicle +0x200c` (`game + 0x148250 + n * 0x30`) and are driven by the
  `TrafficDirector` / `HighwayDirector` instead of a street `FodderDriver` (`Vehicle +0x2010`,
  `game + 0x149510 + n * 0x70`). `State::highway` tells them apart.

`tmb::traffic::count()` reads `maxNumFodder`, `liveCount()` reads `fodderCount`, `getCar(ordinal, state)`
reads one car. All read-only, any role, no side effect.

## 2. What is read for one car

| Field | Guest address | Notes |
|---|---|---|
| `ordinal` | `firstFodderCar + ordinal * 0x2d00` | stable, 0..32 |
| `id` | `Vehicle +0x20b8` | vehicle-list place (`carSlot`), stable |
| `kind` | `Vehicle +0x20a8` | 2000..2999 (`vehicleKind`), fixed at load |
| place x, y, z | `Vehicle +0x1d0`, `+0x1d4`, `+0x1d8` | floats; the model cs `Vehicle +0x2018` has the same point at `+0x10` |
| heading | `cs +0x68` | float yaw in radians (the same value `tmb::net::getCarHeading` reads: `kCsYaw`) |
| speed | `Vehicle +0x2c4` | float, signed; `+0x2d4` is its absolute value |
| health, maxHealth | `Vehicle +0x3f4`, `+0x3f0` | floats |
| alive | `Vehicle +0x580 == 3` and `+0x475 == 0` | state 3 traffic, not dead (`dead` = after `Vehicle::vehicleBlowUpCar`) |
| dead | `Vehicle +0x475` | byte: the game's wreck ran |
| state | `Vehicle +0x580` | 0 off/unused, 1 player, 2 AI, 3 traffic (`vehicleEnable`) |
| highway | `Vehicle +0x200c != 0` | 1: FREE WAY highway car |
| lightState | `Vehicle +0x2090` | byte: 0 fine, 1 damaged, 2 wrecked (`fodderTakeHit` `0x12ba78`) |
| braking | `Vehicle +0x212c` | byte, from the fodder inputs (visual; local on a guest) |

`State` in `runtime/tmb_traffic.h` holds these fields. `tmb::traffic::getCar` / `getCarById` fill it;
`setPlace`, `setHeading`, `setSpeed`, `setHealth`, `setKind`, `setState` write the same words directly (host,
game thread, outside a step). `setKind` only restores the kind word: the car's model, parts and interactive
were loaded for the level's kind at level load and cannot be swapped at run time.

## 3. The two roles

`tmb::traffic::setRole(Role::Host / Role::Guest / Role::Off, step)`. Default `Off`.

**Host.** The game drives the traffic as in retail. `fodderUpdateInputs` (`0x12b560`, street) and
`highwayFodderUpdateInputs` (`0x12af88`, FREE WAY) run unchanged, so `FodderDriver::updateSteering` /
`updatePosition` (`0x12c180`, `0x12bfc0`) and `HighwayDriver` drive, `fodderRespawn` (`0x12b418`) respawns a
wrecked street car, `HighwayDirector::spawn` (`0x18e768`) brings highway cars back, and `gameCheckNumFodder`
enables/disables them. The host reads each car (`getCar`) every fixed 1/60 s step and calls `poll(step)` each
step (section 5). Its hit entry `fodderTakeHit` is reported as a `Hit` event and then runs the game's code.

**Guest.** No AI and no respawn of its own:

- `fodderUpdateInputs` / `highwayFodderUpdateInputs` are skipped for traffic cars (`tmb_traffic` returns to the
  caller instead of calling the game). The game's `vehicleVehicleSaveAndClearPadFlags` (`0x1af010`) clears the
  pad bytes; no steering, no throttle, no blinkers logic from the AI.
- `fodderRespawn` does nothing; `HighwayDirector::spawn` returns 0 (otherwise the guest's own highway
  director would enable cars on its own). `gameCheckNumFodder` is left alone: it only follows
  `sdata->newNumFodder` and does not create cars.
- **Place set from outside, smoothly.** The net layer calls `guestUpdate(ordinal, state, step)` with the host's
  state and the host's step number when it arrives. The car is not moved at once: `tmb_traffic` reads where the
  car stands now, sets the target to the host's state, and every simulation step (each call of the game's
  input hook, 1/60 s in an online match) advances a linear interpolation in equal steps:
  `x, y, z, speed` linearly, `heading` along the shortest angle (wrapped to `-pi..pi`), with
  `span = clamp(hostStep - lastHostStep, 1, 60)` steps and `t = 0, 1, ... span`. So a host update that arrives
  every step (span 1) is reached in one step, an update every 3 steps is spread over exactly 3 steps, and an
  update after a short pause (up to 1 s) is spread over at most 60 steps; there is no snap. The pose is written
  to `Vehicle +0x1d0` and the model cs `+0x10`, the heading to `cs +0x68`, the speed to `+0x2c4`/`+0x2d4`.
  After the input hook returns, the rest of the game's `Vehicle::vehicleUpdate` still runs that step with the
  cleared pad: physics, suspension, model matrix, sound, collisions with the local players. At the next step
  the next interpolated pose is written from the host's word again, so the car stays on the host's line.
- **Health is not interpolated.** A guest's health only changes through the host's `applyHit` / `wreck`
  (section 4); `guestUpdate` does not write health.
- A guest's local hit on a traffic car is refused (section 4).

`Role::Off`: the input hooks, `fodderTakeHit` and `HighwayDirector::spawn` call the game's own function;
`fodderRespawn` keeps the online rule of `tmb_net_hooks.cpp` (nothing while `tmb::rules::online()`, else the
game's own function). No traffic state is read, written or refused.

## 4. Hits, wrecks, coming back: the same on every PC, one explosion

The game's hit entry for a traffic car is `Vehicle::fodderTakeHit(_fvector *at, int damage, int from)`
(`0x12ba78`), called by `Interactives::DispatchHit` (`0x142d98`, type 2) for weapons and explosions. It calls
`Vehicle::vehicleTakeHit` (`0x1ad208`: health, effects, damage state) and then sets the traffic light state
(`+0x2090`: > 20 health state 0, > 0 state 1 with the blinkers on, <= 0 state 2 with the blinkers off and the
engine stopped). Health at 0 or below makes `Vehicle::vehicleUpdate` call `Vehicle::vehicleBlowUpCar`
(`0x1ae2f0`) once (the game's own explosion, sound and wreck), sets `dead` (`+0x475`) = 1, and after the death
sequence a street car calls `fodderRespawn` (`0x12b418`) which enables it again as state 3
(`vehicleEnable` `0x1a3b98`, `vehicleResetStrength` `0x1aee40`, `FodderDriver::initToPoint` `0x12bde8`).

`tmb::traffic` reports three events (plus `Gone`, below) and applies the host's word through the same game
code:

| Event | Host: when | Fields | Guest side |
|---|---|---|---|
| `Hit` | a hit is applied to a traffic car: the game's `fodderTakeHit` is about to run for it (`applied = 1`) | `ordinal, id, damage, from, x/y/z` (the hit point), `health` before, `step` | a guest's local hit is **refused** and reported with `applied = 0`: it is a request for the host, not a hit |
| `Wrecked` | `poll(step)` sees a car go from alive to `dead != 0` | `ordinal, id, x/y/z, health, step` | `wreck(ordinal, from)` (or a lethal `applyHit`) runs the game's own `fodderTakeHit` with `health + 1000`; the game blows the car up once |
| `CameBack` | `poll(step)` sees a car go from not alive to alive (state 3, not dead): `fodderRespawn`, `HighwayDirector::spawn`, `setAlive(true)` | `ordinal, id, x/y/z` and the new `health`, `step` | `applyCameBack(ordinal, state, step)`: `vehicleEnable(3)`, `vehicleResetStrength`, then the host's place, heading, speed and health (the next `guestUpdate` continues from there) |
| `Gone` | `poll(step)` sees a live car go off the road without `dead` (state 0: `gameCheckNumFodder` disabled it, a `HighwayDirector` prune took it back) | `ordinal, id, x/y/z, step` | `applyGone(ordinal)`: `vehicleDisable` (`0x1a3bf8`), no explosion |

How the loop closes, and why there is one explosion and not two:

- **Host hits.** `fodderTakeHitOverride` on a host reads the car, emits `Hit` (`applied = 1`, `health` before),
  and then calls the game's `fodderTakeHit` on the thread's own context (last statement). The game applies the
  damage and, at 0, blows the car up once. The next `poll(step)` sees `dead = 1` and emits `Wrecked`. The net
  layer sends `Hit` (with `step`) to every guest; the guests call `applyHit(ordinal, damage, from)`, which runs
  the game's own `fodderTakeHit` on a context of `tmb_traffic`'s own at the next game update (the queued
  action runs in the `gameUpdateFodderFlags` hook, `0x133420`). Their game lowers the same health and, at 0,
  blows the car up once. A guest does not emit `Hit` from `applyHit` (no echo) and its `poll` emits nothing
  (only a host polls for events).
- **Guest local hits.** If a guest's player shoots a traffic car, the game calls `fodderTakeHit` on the guest.
  The override refuses it (`applied = 0` `Hit` event with the damage and the hit point) and the car is not hurt
  on that PC. The net layer sends the request to the host; the host calls `applyHit(ordinal, damage, from)`
  (or `wreck`), which runs the game's `fodderTakeHit` there and emits the `Hit` (`applied = 1`) once, and the
  normal host path above sends the result to everybody.
- **A wreck is a wreck everywhere.** A wreck is never sent as a separate decision before the lethal hit: the
  host's `Wrecked` is the report of the game's own blow-up after the hit reached 0. If a `Wrecked` arrives for
  a car a guest still sees alive (for example a hit that was not sent, or a wreck by another cause),
  `wreck(ordinal, from)` applies a lethal `fodderTakeHit` through the game's code, so the explosion is the
  game's own; if the car is already dead or gone, `wreck` does nothing (no second explosion). `applyHit`
  never applies to a dead car (the game's hit does nothing to it).
- **Coming back.** On the host the street car comes back through the game's own `fodderRespawn`; `poll` reports
  it as `CameBack` with the new place and health; guests call `applyCameBack`. On FREE WAY the host's
  `HighwayDirector::spawn` enables a car from its free stack; `poll` reports `CameBack` the same way. A guest
  never respawns on its own (`fodderRespawn` skipped, `HighwayDirector::spawn` returns 0).
- All `apply*` calls are queued (`std::deque<Pending>`) and run at the next game update inside
  `gameUpdateFodderFlagsOverride` on the game thread, in order, like `tmb_net_hooks.cpp`'s actions. They use a
  context of their own (the `Guest` pattern of `runtime/tmb_level_options.cpp`: the game's routines never leave
  a checkpoint there). `fodderTakeHit`, `vehicleEnable`, `vehicleDisable`, `vehicleResetStrength` and the
  `FodderDriver` helpers are marked `TMB_WAITS`/`TMB_RESUMES` in the decomp; the same pattern is what
  `tmb_net_hooks.cpp`'s `callWhole` uses for `vehicleTakeHit` and `vehicleBlowUpCar`. **Assumption, not run:**
  these calls finish before the next line in this runtime. If one of them ever does not, the `Guest` calls are
  the place to look.

## 5. Events API

`setEventCallback(cb)`: each event is handed to `cb` at once (game thread). Without a callback the newest 256
stay queued for `pollEvent(event)`. `clearEvents()` empties the queue. `Event::step` is the step number given
to `poll(step)` / `guestUpdate(...)` (or the last one given). The net layer, on the host, should call
`poll(step)` every fixed 1/60 s step **after** the step's game update (in its after-step callback), then read
the cars it wants to send (`getCar`) and send the new events.

## 6. Host leaves: another PC takes over from where the cars are

`tmb::traffic::promote(step)` (same as `setRole(Role::Host, step)` when the PC was a guest):

- The role becomes Host; all queued actions and events are dropped; the guest interpolation clocks are
  cleared. The traffic cars stay where the guest placed them (their `Vehicle` records are the guest's last
  applied pose), so the hand-over keeps every car where it is, without a jump: the new host simply owns the
  cars as they stand.
  Its first `poll(step)` only records the cars' states (no spurious `CameBack`/`Wrecked`).
- **Street cars.** Their `FodderDriver` was frozen while the PC was a guest (its `updateSteering` never ran),
  so its path state is stale. On each live street car's next `fodderUpdateInputs` the new host re-seats the
  driver at the car's place, with no teleport: the current path point (`+0x10`) is the nearest `AttractPoint`
  of `sdata->FodderDriver_s_points` (`0x4fa9a4`: array at `+0`, count at `+0x248`, 0x20 bytes each) to the
  car; the next point (`+0x14`) is the linked point (`+0x10`, link count `+0x1e`) with the best dot against the
  car's velocity (`Vehicle +0x1e0`), the one after (`+0x18`) its forward link; the directions `+0x50`/`+0x60`
  and lengths are set, the lane start (`+0x20`) is the car's own position, then the game's
  `FodderDriver::computeLane` (`0x12cc08`) and `FodderDriver::reattach` (`0x12c540`) run through a context of
  ours, and the game's own `fodderUpdateInputs` runs from there. The car is at the same point before and after.
  **Assumption, not run:** this best-effort re-seat steering (a backward nearest point or an intersection) is
  from the decomp only.
- **FREE WAY highway cars: not seamless yet.** The new host's `HighwayDirector` never spawned while it was a
  guest, so its free stack and waypoint occupants do not describe the cars on the road; its `HighwayDriver`
  records still name the waypoints of level load. `promote` leaves highway cars on the road where they are and
  clears their re-seat flag; the game's `highwayFodderUpdateInputs` runs from the old waypoint (no teleport,
  but the car may turn back toward it until the director prunes/spawns it). A full fix needs the new host to
  rebuild the `HighwayDirector` state (each `Highway` waypoint's vehicle at `+0xc`, the free stack at `+0x28`/
  `+0x1b8`, and each `HighwayDriver`'s `highway`, `waypoint`, `targetWaypoint`, `toTarget` and `state = 2` at
  the waypoint nearest the car) before it lets `spawn` run. That is the open piece of this part.

## 7. Bytes for each update, and what depends on chance or the camera

**Bytes per car per update** (the game's side does not choose the packet; this is the cost of one car's state):

| Field | Size | Notes |
|---|---|---|
| `ordinal` or `id` | 1 byte (`ordinal`, 0..32) or 2 bytes (`id`) | `kind` is fixed per level: send the table once at match start (count + kind per ordinal = 3 bytes per car), not each update |
| x, y, z | 12 bytes (3 floats) or 9 bytes (fixed point) | the game's coordinates are floats; a 1/64 unit fixed point is used by the game's own waypoints |
| heading | 2 bytes (65536 steps per turn) or 4 (float) | the game reads a float yaw at `cs +0x68` |
| speed | 2 bytes (0.01 unit) or 4 (float) | |
| health | 2 bytes (0..65535, or float 4) | |
| flags | 1 byte | alive, dead, state (2 bits), lightState, braking, highway |
| **full state** | **22 bytes compact, 29 bytes float-exact** | sent at match start and after a gap |
| **delta** | **2 bytes id + 1 byte mask + changed fields (0..20)** | a car that only coasts and turns needs id + heading + speed + flags: 2 + 1 + 2 + 2 + 1 = **8 bytes**; place is sent when it moved more than a threshold |

At 60 host updates a second and 10 traffic cars that is 10 x 8 x 60 = 4.8 kB/s of payload for the common
case, or 10 x 22 x 60 = 13.2 kB/s for full state every step; every third step (20 updates a second, the
interpolation spans 3) divides both by 3. The net layer decides the rate; the interpolation in section 3 is
built for spans of 1..60 steps.

**Random numbers (mathfRand `0x1dc248` / mathfRandf `0x1dc1d0`) in the traffic code:**

- `Vehicle::fodderRespawn` (`0x12b418`): `mathfRand(0, pointCount - 1)` picks the respawn `AttractPoint`.
- `FodderDriver::initToPoint` (`0x12bde8`): `mathfRand` picks the first link from the start point.
- `FodderDriver::getRandomNextPoint` (`0x12c600`): `mathfRand` picks the next link at an intersection.
- `FodderDriver::updateSteering` (`0x12c180`): the 3- and 4-way intersection checks use `mathfRand`.
- `Vehicle::fodderUpdateBrakeLights` (`0x12b9e0`): a 5-in-1000 `mathfRand` roll flips the brake lights
  between 18 and 21 ticks (visual only).
- FREE WAY: `HighwayDirector::populateSegment` (`0x18e648`) and `TrafficDirector::update` (`0x18d030`) spend a
  `mathfRandf` spawn credit per lane at the density (`HighwayDirector::density`, `+0x1ec`: 0.13 one player,
  0.06 two); `HighwayDirector::spawn` pops the last free vehicle of the free stack (`+0x28`, depth `+0x1b8`).

So a PC cannot predict another PC's traffic route, respawn point, highway spawn or brake-light flicker: the
host's simulation is the only authority, and guests follow its state and events. A guest's own RNG calls for
traffic are suppressed with its AI.

**The player's camera, and other local things:**

- `TheGame::gameUpdateFodderFlags` (`0x133420`) measures every state-3 car against the **camera views**
  (`game + 0x150370`, count `+0x4b0`): `nearestPlayerDist` (`Vehicle +0x208c`), `nearPlayer` (`+0x2110`),
  then `Vehicle::fodderUpdateCheapMode` (`0x12ae20`) sets `cheapDriving` (`+0x210c`) when the car is far from
  the views (over 400; or the model cs draw byte `+0xe` is 0, or the highway car's speed/turn are 0). Cheap
  driving replaces the full `FodderDriver` steering/`vehicle` physics with `FodderDriver::setupCheapDriving` /
  `updateCheapDriving` (`0x12bf78` / `0x12bf80`) and `HighwayDriver`'s own (0x139930 / 0x139998): the same car
  is simulated in less detail, or skipped for highway cars (`vehicleUpdate` tail-jumps
  `highwayFodderSetHeadlights`), depending on how near a player's view it is. That is local to each PC and is
  allowed to differ: it only changes the picture (skid marks, detail, smoke), never the state the host
  sends. A guest keeps its own culling for drawing, and its cheap mode may skip the input hook for a far car:
  the interpolated pose is then written when the car is near again or when the host's state next arrives; the
  game's own `vehicleUpdate` still draws/moves it from its last state.
- `Vehicle::vehicleBeep`/blinkers, brake lights, engine and skid sounds, shadows, the damage particles and the
  explosion picture are local draws driven by the local state; the guest's event-driven `fodderTakeHit` plays
  them once, from the host's word.
- Traffic vs. the local player's car: on a guest, the local collisions (`gameResolveCollisions`) still run
  with the interpolated traffic pose; the guest's player car is the host-driven state, so a traffic/player
  contact is settled by the host like every other car contact. Traffic vs. traffic contacts run on the host
  only (the guest's cars have no AI inputs).

## 8. API summary (`runtime/tmb_traffic.h`)

```cpp
namespace tmb::traffic {
  void install(tmb::Registry &runtime);
  enum class Role : uint8_t { Off = 0, Host = 1, Guest = 2 };
  struct State { int32_t ordinal, id; uint32_t kind; float x, y, z, heading, speed, health, maxHealth;
                 uint8_t alive, dead, state, highway, lightState, braking; };
  int count(); int liveCount();
  bool getCar(int ordinal, State &out); bool getCarById(int id, State &out);
  int idOf(int ordinal); int ordinalOfId(int id);
  bool setPlace(int ordinal, float x, float y, float z);
  bool setHeading(int ordinal, float heading);
  bool setSpeed(int ordinal, float speed);
  bool setHealth(int ordinal, float health);
  bool setKind(int ordinal, uint32_t kind);
  bool setState(int ordinal, const State &state);
  bool setAlive(int ordinal, bool alive);
  enum class EventType : uint8_t { Hit = 0, Wrecked = 1, CameBack = 2, Gone = 3 };
  struct Event { EventType type; int32_t ordinal, id; float damage; int32_t from; float x, y, z, health;
                 uint8_t applied; uint64_t step; };
  void poll(uint64_t step);
  void setEventCallback(std::function<void(const Event &)> cb);
  bool pollEvent(Event &e); void clearEvents();
  bool guestUpdate(int ordinal, const State &state, uint64_t step);
  bool applyHit(int ordinal, int damage, int from);
  bool wreck(int ordinal, int from);
  bool applyCameBack(int ordinal, const State &state, uint64_t step);
  bool applyGone(int ordinal);
  void setRole(Role role, uint64_t step = 0); Role role(); void promote(uint64_t step = 0);
}
```

Hooks registered by `tmb::traffic::install` (all only act when the role is not `Off`, except the per-frame
pointer update in `gameUpdateFodderFlags`):

| Hook | Routine | Address | Marker |
|---|---|---|---|
| `fodderFlagsOverride` | `TheGame::gameUpdateFodderFlags` | `0x133420` | `decomp/src/game.cpp` |
| `fodderUpdateInputsOverride` | `Vehicle::fodderUpdateInputs` | `0x12b560` | `decomp/src/fodder.cpp` |
| `highwayFodderUpdateInputsOverride` | `Vehicle::highwayFodderUpdateInputs` | `0x12af88` | `decomp/src/fodder.cpp` |
| `fodderTakeHitOverride` | `Vehicle::fodderTakeHit` | `0x12ba78` | `decomp/src/fodder.cpp` |
| `fodderRespawnOverride` | `Vehicle::fodderRespawn` | `0x12b418` | `decomp/src/fodder.cpp` (already marked) |
| `highwaySpawnOverride` | `HighwayDirector::spawn` | `0x18e768` | `decomp/src/trafficdirector.cpp` |

`fodderRespawnOverride` replaces the one in `runtime/tmb_net_hooks.cpp` (registered earlier): **the
`tmb::traffic::install(runtime);` line must come after `tmb::net::install(runtime);` in
`runtime/tmb_overrides.cpp`.** With `Role::Off` its rule is the same: nothing while `tmb::rules::online()`,
else the game's own `fodderRespawn`.

## 9. What is proved, assumed, and still open

- **Proved from the decompiled code (read, not run):** the table and identity (section 1), all field offsets
  (section 2), where the AI, respawn, hits and the wreck enter (`fodderUpdateInputs`, `highwayFodderUpdateInputs`,
  `fodderRespawn`, `fodderTakeHit`, `vehicleBlowUpCar`, `HighwayDirector::spawn`), the `TMB_PORT_ORIGINAL`
  markers, the existing online respawn rule of `tmb_net_hooks.cpp`, and that the only random/camera inputs are
  those in section 7.
- **Assumed (compiled only, no game run):** that the `Guest` calls to `fodderTakeHit`, `vehicleEnable`,
  `vehicleDisable`, `vehicleResetStrength`, `computeLane` and `reattach` finish within the call (same pattern
  as `tmb_net_hooks.cpp`'s `callWhole`); that the host's `poll(step)` sees the wreck on the step after the game
  blew the car up (the after-step order is the net layer's); that the guest's physics step after the input hook
  does not fight the next interpolated pose visibly (the pose is written every step); and the city re-seat
  steering of section 6.
- **Open:** FREE WAY highway host migration (section 6); sending `lightState`/`braking` changes as events if
  the host wants the blinkers/brake lights of a directly hit car to be exact on guests (the growth of
  `fodderTakeHit`'s light state is part of the applied hit on each PC, so it follows the host's hit; braking is
  the guest's own local input logic and is not synced); `Vehicle::vehicleEnable` by `setAlive(true)` calls
  `vehicleResetStrength` (full health) — the net layer that wants a silent disable/enable without healing
  should use `applyGone`/`applyCameBack` with the state it wants.
