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

Start the game with `TMB_TEST_MATCH=1` and enter a match. This path does not call `startMatch`: `Shell::SelectAICars`
(0x15ea48, hooked) writes the shell's match settings through `SelectAICarsOverride` (one player car, Roadkill kind
0x20, and seven computer cars 0x40, 0x60, 0x80, 0xa0, 0xc0, 0xe0, 0x100; the player car slot 0 is Mine and cars 1 to 7
start as computer cars). The game loads eight real `Vehicle` records with their own models. After `Shell::InitPlayers`
(0x15eeb0, hooked) binds them, the `TMB_TEST_MATCH` path (no configured match) does this:

- car 0 (the player car) is driven by the local pad and gets its loaded combo record (`combos[0]`);
- cars 1 to 7 become player-state remote slots (state 1), use the 18 input bytes written with `setCarInputs`, and have
  no camera, no HUD and no pad. Their `playerIndex` (+0x20b4) and `viewIndex` (+0x20c0) are 3 (the game's arrays have
  4 slots; slot 3 has no local player) and `hasCamera` (+0x20bc) is 0. All seven use one shared zeroed 0x7e4-byte
  controller record at `game + 0x1411e4` (the unused `combos[1]`; `combos[0]` is the local player's) as their
  controller field (+0x2000), with pad port -1 (+0x7b4); their `+0x2004` (AI record pointer) and `+0x2008` (driver
  record pointer) are 0. The combo and frozen-pad handlers are skipped for them, and `AddMessage` calls with view 3
  and `playUniversalYouDidGoodSound` calls for slot 3 or a remote car are dropped;
- they are removed from the AI list (`aiVehicles`, `aiCarCount`, `aiListCount`), and their interactive ids
  (`game + 0x1b3de8 + 4 * slot`, from `+0x20b0`) stay in the game's interactive table;
- the seven AI records at `game + 0x142990` (7 x 0x620) and the driver records at `game + 0x1466d0` stay whole;
  this path leaves `g_hold` off, because it has no `startMatch` (the test match is for looking at the cars and
  hooks, not for the hold).

The test match switches the balance rules on (`tmb::rules::setOnline(true)`) in `SelectAICars` before the level loads,
so online map files and balance values are used. The local HUD and camera stay the game's own. These bullets are the
expected behavior of `TMB_TEST_MATCH=1`; `test_net_hooks.py` checks them with the hooks and stand-ins, not in a
running game. It is for testing the hooks and the network code, not a finished game mode.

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
    float turningSpeed;                    // +0x208 (NetVehicle +0x18)
    float health, maxHealth;
    uint8_t inputs[18];                    // the car's pad bytes
    uint32_t state;                        // 0 unused, 1 player, 2 AI, 3 traffic
    uint32_t kind;                         // car model kind
    uint32_t player;                       // player number
    uint16_t states;                       // MATCH.md 3: 0x07 Crazy 8, 0x08 jump, 0x10 shield,
                                           // 0x20 frozen, 0x40 invisible, 0x80, 0x100 Axel/Shadow special
    uint16_t weaponBits;                   // one bit per 9 weapon slots: any ammo (read only)
    uint8_t chosenWeapon;                  // +0x2140 launcherWeapon (retail's chosen weapon)
    uint8_t flags;                         // 01 special, 02 visible, 08 just died, 20 dead, 80 +0x218c
    uint32_t ammo[9];                      // +0x22c4 weaponAmmo[9]
    uint32_t weaponLevel;                  // weaponVariant[chosenWeapon], 0 if out of range
    uint32_t specialActive, specialTimer;  // +0x23bc, +0x23c0
    float turbo;                           // +0x410
    float energy, maxEnergy;               // +0x2214, +0x2218
    uint8_t dead, blowUpPending;           // +0x475, +0x476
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
enum class EventType : uint8_t { Shot, Damage, Death, Pickup, RelicEffect };

struct Event {
    EventType type;
    int32_t car;          // Shot: shooter; Damage: victim; Death: victim; Pickup: the car
    int32_t other;        // Shot: target car or -1; Damage: attacker or -1
    int32_t kind;         // Shot: weapon type; Pickup: pickup kind (0..17)
    float value;          // Damage: damage amount
    float x, y, z;        // Shot: position; Damage/Death: car position; Pickup: pickup position
    int32_t pickup;       // Pickup: pickup slot number 0..104
    int32_t level;        // Shot: weapon level/variant
    int32_t mode;         // Shot: dropped flag (+0x1c)
    int32_t damage;       // Shot: weapon damage
    float angle;          // Shot: heading in radians
    float speed;          // Shot: speed (mph)
    uint32_t targetObject; // Shot: target pointer (0 if none or a point shot)
    int32_t tag;           // Shot: id written by the shot callback, kept with the weapon
    uint64_t step;        // fixed 1/60 s rule step when it happened
};

void setEventCallback(std::function<void(const Event &)> callback);
bool pollEvent(Event &event);
void clearEvents();
```

| Event | When | Fields |
|---|---|---|
| `Shot` | `Weapons::CreateWeapon` made a weapon (after the record is filled) | `car` shooter, `other` target, `kind` weapon, `level`, `angle`, `speed`, `targetObject`, `mode`, `damage`, `tag`, `x/y/z` position (from the model +0x10) |
| `Damage` | `Vehicle::vehicleTakeHit` lowered the car's health | `car` victim, `other` attacker, `value` health lost, `x/y/z` victim position |
| `Death` | `Vehicle::vehicleBlowUpCar` runs | `car` victim, `x/y/z` victim position |
| `Pickup` | `Pickups::TakeHit` took the pickup (its model is hidden) | `car` car, `kind` pickup kind, `pickup` slot 0..104, `x/y/z` pickup position |

The callback runs on the game thread. A function set with `setEventCallback` receives each event at once; if no
callback is set, use `pollEvent` or `clearEvents`.

## Hooks that refuse or change actions

All callbacks run on the game thread.

```cpp
void setDamageCallback(std::function<bool(int victim, int attacker, float &damage)> callback);
void setDeathCallback(std::function<bool(int car)> callback);
void setPickupCallback(std::function<bool(int car, int pickup, int kind)> callback);
void setShotCallback(std::function<bool(Event &shot)> callback);
```

- **Damage:** change `damage` or return `false` to refuse health loss. The game's own hit effects still run (with
  damage 0 when refused). `attacker` is the car number or -1.
- **Death:** return `false` to refuse the blow-up. If health was 0 or less it is kept at 1. The callback is
  asked at the top of `Vehicle::vehicleUpdate` when a blow-up is pending and the car is not airborne; an approval is
  remembered so `vehicleBlowUpCar` does not ask a second time.
- **Pickup:** return `false` to refuse the pickup; `pickup` is the slot number 0..104 and `kind` its kind. A hidden
  pickup (model draw byte +0xc is 0) is refused before the callback unless the game passed force.
- **Shot:** runs in `Weapons::CreateWeapon` after the new weapon record is filled and before the next game step.
  `angle` is heading from the weapon's own +0xc8 when +0x3c is set, else the model's yaw +0x68. Only fields the
  callback changes are written back: level/mode/damage/speed as changed; heading to +0xc8 or the model yaw; position
  to the model +0x10 and weapon +0x80. With no callback, or offline, nothing is written back. Return `false` to
  cancel the shot (the pool slot is freed and its model hidden).

## Actions

These queue a change that runs at the next game update (on the game thread), or change pickup state at once.

```cpp
bool killCar(int car);                 // health 0 and the game's own blow-up on the next update
bool hidePickup(int pickup);           // 0..104: model hidden, pickup state kept (no KillPickup)
bool showPickup(int pickup);           // 0..104: clear suppressed, show model again
bool setPickupKind(int pickup, int kind); // 0..16, or 17 full health
bool givePickup(int car, int kind);    // 0..9, or 17 full health; gives contents directly
bool fireWeapon(int car, int weapon, int level, float fromX, float fromY, float fromZ, float angle,
                int target, float speed, int mode, int tag = 0);
bool placeCar(int car, float x, float y, float z, float angle);
bool startShield(int car);
bool freeze(int car);
bool cloak(int car, bool on);
bool jump(int car);
void setBeforeStepCallback(std::function<void(uint64_t step)> callback);
void setAfterStepCallback(std::function<void(uint64_t step)> callback);
```

- `fireWeapon` makes a game weapon with `Weapons::CreateWeapon` at the given point. Before the call it puts the
  point into the car's muzzle +0x2760, `level` into car +0x2238[weapon], `mode` (0 front, non-zero rear) into car
  +0x2144 and `angle` into the model angles, then restores the four. It passes target as argument 4 and 0 as the
  target point (argument 5), and sets the weapon speed afterwards. `target` is a car number or -1. `level` is
  clamped to 0..15. It does not fire the shot callback or a `Shot` event; online it applies the same shot balance
  rules (damage 5 fire ball/kind 1 zoomie, special shot counters) as a normal shot, and for Roadkill (weapon 0x11)
  it takes `level` as the final damage instead of the local charge. The optional `tag` is kept with the weapon.
  Warthog's online fireball is spawned through the same weapon creation helper, with the shot callback and `Shot`
  event.
- `placeCar` runs `Vehicle::vehicleInit`, then `vehicleSetToPosition` at z + 5, then the rest of the game's
  `gameGetStartPoint` placement: `collisInitFirstFrame`, test positions +0x260 (z + 2) and +0x270 (z + 5),
  `playerPos`, zero speeds/vectors, matrices from the model, reparented cs and the camera reset when the car has a
  camera.
- `setPickupKind` uses the game's `ChangePickupType` for kinds 0..16. Kind 17 (full health) is kept in a side table
  and leaves the slot's real kind word untouched; `pickupKind`/the callback report 17. Our `TakeHit` hook applies
  full health and hides the model.
- `startShield`, `freeze`, `cloak` and `jump` queue the game's own effects/animations/sounds (shield switches and
  timer; freeze flags, switch and animations; cloak draw flags, shadow off, cloak fx and sound; can-jump flag and
  `vehicleInitJump`). They do not change energy; the synced car record carries it. `setCar` no longer writes the
  jumping, shield, frozen, cloaked or +0x49e bytes directly: it queues the matching action on each state change.
- While the rules switch is on, `Pickups::UpdatePickups` is skipped (the host runs pickup timers), `gameGetStartPoint`
  is skipped once the match has started (first rule step; the flag is cleared on match load), and `fodderRespawn` is
  skipped. The initial placements before the first step still run.
- **Shockwave note:** `CreateWeapon` for the axle shockwave (kind 0x1B) calls `DetonateWeapon` inside `InitWeapon`
  before the weapon is returned, so it blasts before the `Shot` callback runs; only the damage callback can stop it.
- Before and after step callbacks run around every fixed 1/60 s rule step. The step number starts at 1.

## Other online pieces

- **Rules switch:** `tmb::rules::setOnline(bool)` selects TMBO's balance values (online/LAN) or retail's (offline).
  `tmb::rules::online()` reads it. Online match code must turn it on before the match loads and off when it ends.
- **Maps:** when the rules switch is on, pickups, all road points, the places where cars may start and come back
  (`starts`, indices into `start_points`) and respawn times load from `online/maps/<map>.json` and
  `online/maps/respawn_online.json`. Set `TMB_ONLINE_MAPS_DIR` to point at another folder. If a map file is missing
  or has no usable `starts`, the disc data stays in use.
- **Old lockstep online:** The Bozos' old lockstep code is not used by these hooks and is hidden from the MULTIPLAYER
  menu. Our online code never waits for another player's frame or input.

## Online balance extras (section 4)

All of these run only when `tmb::rules::online()` is true; offline modes keep retail behaviour.

- **Ammo caps:** at the start of every rule step machine gun ammo is clamped to 60 and all missile slots together to
  30 (lowest slots are cut first from slot 8 down). `givePickup` uses the same limits.
- **Roadkill:** each special missile (`Weapons::CreateWeapon` kind 0x11) gets damage from the number of charged
  barrels (1: 15, 2: 9, 3: 7, 4: 6, 5: two of 6 then 5, 6: 5); a full charge in the last 60 steps adds 1. The shot
  count resets for each volley (missiles created in the same rule step) and does not depend on `specialActive`,
  which Roadkill's charger special never sets. The shot event and shot callback see the final damage.
- **Outlaw:** more than 10 special shots (weapon 0x14) in one special are cancelled.
- **Special lengths:** Sweet Tooth 68, Darkside 90, Warthog 180 and Minion 240 steps. The first step of a
  running special writes the online length once, and only while the game still has its retail start value; after
  that the game counts the timer down and may end the special early (timer 1). An early end stays ended.
- **Crazy 8:** lock-on cone 45 -> 55 in `GetLockOn`; the first shock is 16 and later shocks are allowed once every
  12 rule steps (aimed 3 damage stays as the game makes it). The shock hook only changes damage 2 to 5, so the
  machine gun (damage 1) is not caught, and it only applies to hits inside `UpdateSpecial` for Crazy 8's car
  (source-scoped, as is Axel's 35/17 inside `collisAxleSmash`). Reach 500 and length 180 come from the rules
  switch.
- **Darkside:** ram hits (damage 10) also send a 15 damage blast within 87 of the hit car, throwing the cars in
  range up (vehicleInitJump type 3); the blast runs only when the hit handle matches a car and only inside
  `UpdateSpecial` for Darkside's car. Axel takes x0.25 and Darkside x0.5 damage while their special is active
  (`vehicleTakeHit`). The damage callback sees `damageCause()` as Ram inside the Darkside blast and Shock inside a
  Crazy 8 shock.
- **Warthog:** flame length 180 steps, reach 350 (the flame endpoint and the 250 range test are scaled while
  `UpdateSpecial` runs). The aimed flame hit (damage 1) succeeds on one in two checks; on a miss the dispatch and
  the follow-up `SetCarOnFire` are both skipped. A cone sweep after `UpdateSpecial` gives each live non-Warthog car
  in an 18 degree heading and pitch cone within 350 one in four checks for 1 damage and fire (Defiance still
  blocks the fire). The cone sweep also tests line of sight from Warthog to the car with `hdLosCsTest` (own car
  ignored; hitting the target car counts as clear) and skips a car behind a wall or another car. A fireball
  (weapon 0x1F) waits 30 steps without a flame hit and then 40 steps after each shot; any car in the flame cone
  pauses the timer that step. Each running step looks the target up again with a 16 degree `GetLockOn`, and the
  fireball goes through the shot callback and `Shot` event, so the flame's own 10 degree target search is
  unchanged.
- **Minion:** length 240 steps, first fireball delay rolled in 20..65 steps, and the flame also runs without a
  target: a fake aim CS 200 ahead along the car's forward axis is seeded before `FireSpecial` (and in
  `UpdateSpecial` if still empty), so the original sets `specialPhase = 1`; a real target overwrites it.
- **Second pass:** online only, retail values stay offline:
  - **Shadow:** the blast leaves Shadow himself out (his car is skipped during `DetonateWeapon`).
  - **Manslaughter's rocks:** damage 8 + age / 30 per rock, up to 5 rocks of a throw do damage, bounce capped
    at 0.4; slope break is 55 degrees (the ground normal z is scaled by `0.707 / cos(55)` inside `RockHD` and
    `UpdateRockTrans`); a rock also damages a live car within 40 (Manhattan distance) and is then killed.
  - **Brimstone:** HAL does 12 damage when it lands on a car and 25 when it blows up (25 from HAL_DAMAGE).
  - **Yellow Jacket:** every spike that hits a car does damage (the salvo hit counter no longer blocks later spikes).
  - **Axel:** rings touching a car do 45 (computer 22).
  - **Fire ball (Warthog, Minion):** 5 damage.
  - **Zoomie launched as kind 1 (+0x18 == 1):** 5 damage.
  - **Sweet Tooth zoomy bonus:** online the salvo hit counter is tested for 10 before the hit is added, so his
    10-missile special does not give the bonus; retail still adds then tests.
  - **Wrecking ball and satellite:** cars in the blast are thrown up (vehicleInitJump type 3).
- **Lock-on (compiled only):** `GetLockOn` and `GetClosestCar` skip hidden cars inside their own loops by
  setting the car's `+0x580` state to 0 around the original call and restoring it after, so the next best car is
  taken and nothing is cleared. Evade is skipped beyond 150; Assassin is skipped beyond 300 when invisible (our
  `g_assassinHidden` and vehicle `+0x49b`) and its speed is exactly 0 in `GetLockOn` or under 1.8333 in
  `GetClosestCar`; distances use `mathfManhattan` (shooter `+0x1D0` to target model position in `GetLockOn`,
  given point to target `+0x1D0` in `GetClosestCar`). Relic Buster sees through Evade in both functions and
  Assassin in `GetLockOn` only. Crazy 8's cone is 55; Mr. Grimm's scythe looked up at weapon creation time uses
  a 13 degree `GetLockOn`; Warthog's fireball uses 16 degrees every step its timer runs. Outlaw's 900 limit is applied in both
  target functions when the selected weapon slot is 1 (his special; cone 180 comes from the rules switch). The
  upward rule matches TMBO: selected weapon slot 5 (the satellite) on any car, or slot 1 on Roadkill and Sweet
  Tooth. Cars outside the original sideways cone or more than 20 degrees above are pre-hidden with the same state
  trick, and the cone passed to `GetLockOn` becomes 180 only when at least one car is left to choose from;
  otherwise the original cone is passed (so the fallback `lockOnPoints` scan cannot pick things behind the car).
  Outlaw's 900 limit does not filter `lockOnPoints`.
- **Blitzkrieg:** a carrier's ordinary weapons (missiles, zoomies, Roadkill's, spikes, ricochet, fire balls,
  mines, Brimstone and rocks) make a 200 radius blast on a hit instead of the direct hit on a car; non-car targets
  still take the direct hit. Damage falls from full up to 50 to `damage * (1.3333 - distance / 150)` at 200;
  rocks always do 6. All living cars in range except the shooter are hit, except another Blitzkrieg carrier is hit
  only if it was the struck car. Everyone hit is thrown up (type 3) and set on fire unless Defiance. The big
  blasts (gas can, satellite, wrecking ball, Shadow, shock wave) use the same 200 radius and falling damage (the
  radius input is halved in level 20 game modes 1 and 4, where the original doubles it, so the effective range
  stays 200). Outlaw's cancelled shots free the new weapon at once and weapon slot 1 ammo is given back at the
  next rule step.
- **Test match note:** `TMB_TEST_MATCH=1` turns the rules switch on at match load. `endMatch()` turns it off
  again, so a configured match can return to the menu (section D below).

## Relics (section 5)

Effects run only while `tmb::rules::online()` is true; the side table is kept in all modes and is cleared when the
match loads and when a car blows up. One relic per car.

```cpp
bool setRelic(int car, int relic); // -1 none, or 0..11; false for an invalid car/relic or no game
int getRelic(int car);            // -1 none or invalid car
```

| No. | Name | Implemented effect |
|---|---|---|
| 0 | Slayer | damage given x2 |
| 1 | Defiance | damage taken x0.42; `SetCarOnFire` is skipped for this car |
| 2 | Evade | skipped beyond 150 inside `GetLockOn` and `GetClosestCar` (next best car is taken); Relic Buster sees through it |
| 3 | Backlash | a hit on a car with its shield up sends the same damage back to the shooter |
| 4 | Relic Buster | a hit clears the victim's relic; sees through Evade in both target functions and Assassin in `GetLockOn` |
| 5 | Demolition | ammo caps 120 / 45 and pickup amounts doubled (except full health 17) |
| 6 | Restoration | max health and health x2 while held, x0.5 and cap restored when lost; heals 0.00015 x max (standing) or 0.000075 x max (moving) per step; re-applied after `vehicleInitDynamics` and `vehicleResetStrength` |
| 7 | Mega Guns | `Vehicle +0x2234` (`megaGunsCheat`) forced to 1; cleared when the relic is lost |
| 8 | Parasite | 70 % of damage dealt is added to the attacker's health (clamped to max) |
| 9 | Assassin | while standing still (speed under 0.05) the model cs and shadow cs draw byte is cleared and vehicle `+0x49b` is set; skipped beyond 300 while invisible when speed is exactly 0 in `GetLockOn` or under 1.8333 in `GetClosestCar` |
| 10 | Special Regen | turbo +0.02 (standing) or +0.01 (moving) per step up to 100; one extra `specialRechargeTimer` tick per step |
| 11 | Blitzkrieg | hits set the victim on fire (unless it has Defiance); weapons use blast range 200 and cars within 200 of the blast are set on fire (unless Defiance) |

Backlash and Parasite use the damage requested by the hit before the original (Retail's shield turns the
victim's own damage to 0). Backlash sends the full damage through the shooter's normal `vehicleTakeHit` path,
with fire and throw; Parasite adds 70 % of the exact float damage after the hit; Relic Buster removes the victim's
relic. Online, in the default mode (`setRelicCallback` not set), these three apply directly only when the deciding
car's owner is Mine or MyBot; otherwise an `EventType::RelicEffect` event is emitted. Once `setRelicCallback` is
set, all three are only reported to that callback on every PC and are not applied here (section D). Evade and
Assassin skip the hidden car inside the target loops of `GetLockOn` and `GetClosestCar`; the next best car is
taken and nothing is cleared afterwards.

## Review 3 A and B fixes

All of these are online-only unless noted; offline keeps retail behaviour.

- **A1:** online special time is written once on the first step only, and only if the game still has its retail
  start value; a later timer 1 (ram hit, freeze, death) is not overwritten.
- **A2:** fractional damage keeps a per-victim remainder: `rest += damage; whole = floor(rest); rest -= whole`;
  the game takes the whole part and the damage callback and `Damage` event see the exact float. The rest is
  cleared in `vehicleInit`.
- **A3:** Backlash is decided before the original hit using the requested damage; with the shield up the full
  damage goes to the shooter via `vehicleTakeHitOverride`, with fire and throw.
- **A4:** Roadkill's damage rule (charge) applies only to our own car; another player's `fireWeapon` uses the
  weapon's `level` as damage (and `fireWeapon` also puts it into the shot event). Outlaw's 10-shot limit never
  cancels a `fireWeapon` shot.
- **A5:** the upward lock-on cone becomes 180 only when at least one car remains; otherwise the original cone is
  used (no fallback to points behind the car).
- **A6:** Crazy 8 shock, Axel 35/17 and Darkside 10 are scoped to their special update functions for the car, so
  other weapons and ordinary hits are unchanged.
- **A7:** Warthog's online fireball uses the muzzle point the flame sets (+0x2760) without moving it.
- **A8:** Blitzkrieg ordinary weapons and big blasts are described in the balance list above.
- **A9:** remote cars are given state 2 around `shadowUpdate` so the simple shadow path is used.
- **B1:** freeze uses the model/shadow switches correctly (no `hierSetSwitch` on cs), second animation uses
  +0x2048 and +0x20a4, Sweet Tooth gets switch 2, Junkyard Dog's special timer is not ended.
- **B2:** every hooked address calls the function found with `Registry::find` before registering, not
  `tmb::original` (including `mathfMulTransVec` / 0x1DA298).
- **B3:** `fireWeapon` leaves the car's pitch and roll and sets heading only.
- **B4:** flag 0x80 reads retail's `+0x23a0` (map weapon running), not TMBO's `+0x218c`.
- **B5:** Minion's fake aim is cleared at match start and checked once before use, with a warning if not 0.
- **B6:** a rock that hits by nearness makes its `CreateWeaponFx` effect (1.0) before it is killed.
- **B7:** `endMatch()` turns the online rules off, so a match can end and the menu can run offline again.

## Online match API (review 3 D)

`runtime/tmb_net_hooks.h` declares the exact names, order and types below; `net/bridge.cpp` compiles against
them (checked with a syntax-only g++ compile). **`TMB_NET_HOOKS` is 4 now** (REVIEW_7, see below); this section
describes the Review 3/4 API that `TMB_NET_HOOKS 2` covered: the bridge compiles with `TMB_NET_HOOKS 4`,
`Bridge::complete()` is true, and `addCar` only has to bring a loaded car back because `net/` always gives
`startMatch` all eight cars (owner `None` for cars not in the match; they load like the others and `net/` calls
`removeCar` at the first step). `showRelic` stores its state and draws its particle visual. The runtime hooks and API
are present and unit-tested; the game itself was not run.

```cpp
struct MatchCar { bool used = false; uint32_t kind = 0; Owner owner = Owner::None; };
bool startMatch(const MatchCar cars[8], int mine, const char *map, const char *mode);
void endMatch();
bool setHold(bool on);
void setMenuCallback(std::function<void()> callback);
bool addCar(int car, uint32_t kind, Owner owner);
bool removeCar(int car);
bool startVolley(int car);
bool startSpecial(int car);
bool endSpecial(int car);
enum class Cause : uint8_t { Ordinary, Shock, Ram };
Cause damageCause();
bool hurtCar(int car, int by, float damage);
struct RelicEffect { int relic = -1, from = -1, to = -1; float amount = 0.0f; };
void setRelicCallback(std::function<void(const RelicEffect &)> callback);
struct ShotChange { int car = -1, tag = 0, what = 0; float x = 0.0f, y = 0.0f, z = 0.0f, angle = 0.0f; };
void setShotChangeCallback(std::function<void(const ShotChange &)> callback);
bool changeShot(const ShotChange &change);
void setObjectCallback(std::function<void(int object)> callback);
bool breakObject(int object);
bool showRelic(int relic, int state, float x, float y, float z, float part);
```

- `startMatch` accepts map names from the shell table (`"SUBURB"`, ...; case-insensitive) and modes
  `"deathmatch"`/empty (mode 6), `"lastman"`/`"lms"` (mode 7), `"coop"` (mode 4), or a numeric mode 0..9. It
  stores the cars and shell settings; callbacks do not run before the level and all cars are loaded (the first
  fixed step is the sign the match can begin). On the MULTIPLAYER page it goes on to the level load by itself as
  `uiGameModes_MP` does after its last choice (no car/level selection, no waiting for a second controller, no
  legal movies): it writes the shell's player car and AI car lists and counts, `backFromGame` = 0,
  `playLegalMovies` (0x4fafbc) = 0 and `exitUi` (0x4fb3e0) = 1; `SelectAICars` applies the shell settings again
  before the load. It also switches the hold on (A8) and clears all old callbacks. `endMatch` clears the rules
  switch, side tables, owners, relics, pending actions, events and **all callbacks** (B4; `net/` relies on this
  and sets them again for each match), switches the hold off, and leaves a running match: if `gameRunning` is set
  it sets `backFromGame` = 1 and calls the game's own return to the shell with reason 3 (`a0` = 3, `a1` = 0)
  directly (not through the hook); the next front-end frame (`uiFilmClutter`, 0x19a710, hooked) is sent to screen 2
  (MULTIPLAYER) once and clears `backFromGame`. While the level still loads (`gameRunning` with no first step yet)
  it clears `stayInGame` (0x1a384) and `gameRunning` (0x1a380); while the menu still waits after `startMatch` it
  clears `exitUi`.
- `setHold(bool on)` returns false when no match is active (`TMB_TEST_MATCH` path without `startMatch` or no
  configured match). `startMatch` sets the hold on by itself and `endMatch` switches it off; while it is on,
  `vehicleUpdate`, `UpdateWeapons` and `gameResolveCollisions` are skipped, and pending Fire, SpecialOn, Jump,
  Hurt and Detonate actions are dropped when the step processes its queue. Cars do not move or steer, weapons,
  machine guns and specials do nothing, bots do nothing and health does not change; steps, both step callbacks,
  camera, sound, picture, other state actions and `placeCar` still run. `setCarInputs`, `fireWeapon` and the other
  queued actions can still be called while held; Fire/SpecialOn/Jump/Hurt/Detonate are dropped, Place goes on.
- `setMenuCallback(callback)`: while a match from `startMatch` runs, START in `rtPauseRT` (0x15ba28, hooked) and a
  lost local controller (`playerUpdateInputs` calling `rtReturnToShell(6, 0)`) call this callback and do nothing
  else: no pause, no leaving the race, no `shellSetPlayerThatPaused`. START is latched per press with the game's
  pad calls (`inputGetPlayerPad` 0x1d8658, `inputGetInput` 0x1d8770, button 8, pauseSelect words at 0x255b00 + 4 * i
  for each view; a null runtime counts as pressed for tests). A lost controller calls the callback once per lost
  sequence, not every step. `endMatch` clears the callback (B4). The game's own ends (`rtReturnToShell` 0x15bb58,
  all reasons, and `gameCheckPlayerHealth` 0x133360) are swallowed while the match runs; `endMatch` calls the
  original return directly for its reason 3. Losing the window focus does not stop the steps or the online pages:
  the window program (`bozo/tmb_window.cpp`, through `tmb::menu::Hooks::keepFramesGoing`) turns `pauseInBackground`
  off and releases `FramePacer::backgroundHold` while the online rules run or an ONLINE / LAN page is open
  (REVIEW_5 part 2: `tmb::multiplayer::onlinePageOpen()`), and puts the setting back after; SPLIT SCREEN and offline
  modes keep the player's setting. The headless host has no window hold.
- **Car numbers everywhere in this API, callbacks and events are match entries 0..7** (the indices of the
  `MatchCar cars[8]` array passed to `startMatch`), not the game's vehicle-record slots. `initPlayers` maps each
  entry to the loaded vehicle slot (`g_entryToSlot` / `g_matchEntryForSlot`); sparse rosters (for example entries
  2 and 5 used) read and write the right game vehicles and events, callbacks, relic effects, shot tags and
  `changeShot` report entry numbers. Internal hooks keep using game slots.
- `removeCar` takes the entry's slot out without an explosion or wreck (state 0, model/shadow hidden, inputs
  cleared, interactive id cleared, side state, owner/relic, weapon tags and matching pending actions dropped; the
  vehicle is taken out of the AI list and its two count words, `+0x1b3dc4` and `+0x1b3dc0`, are decremented).
  `addCar` brings a loaded slot back only when `kind` equals the kind the slot was loaded with (`+0x20a8`); another
  kind returns false before anything changes (A3). It restores the entry mapping, kind, state and owner, and puts
  the interactive id (`game + 0x1b3de8 + 4 * slot`, from `+0x20b0`) back for every owner (A2), not only bots. A
  bot owner (MyBot or HostBot) keeps the game's driver state 2, gets back its saved controller field (+0x2000, 0
  for an AI-loaded car), AI record (+0x2004), driver record (+0x2008), saved player index, camera and view, and
  goes back into the AI list/count; a remote or local owner gets the shared idle controller record (or its loaded
  combo/player role for Mine), has AI record (+0x2004) and driver record (+0x2008) 0, and leaves the AI list;
  switching MyBot <-> HostBot in a running match keeps state 2. `setCarOwner` handles the same bot/remote
  transitions and clears `g_remote` for MyBot/HostBot (B2). `addCar` returns false for an entry that was empty at
  level load (no loaded vehicle record / model; see the limit below).
- **Roles at load (A4):** the game's own loaders set the role fields: `SetPlayerCar` leaves `+0x2000` = `combos[0]`
  (`game + 0x140a00 + player * 0x7e4`) and `+0x2004`/`+0x2008` = 0; `SetAICar` leaves `+0x2000` = 0, `+0x2004` =
  the AI record (`game + 0x142990 + player * 0x620`, 7 x 0x620, never written) and `+0x2008` = the driver record
  (`game + 0x1466d0 + player * 0x2c0`, 7 x 0x2c0, never written). `initPlayers` saves `+0x2000`, `+0x2004`,
  `+0x2008`, `+0x20b4`, `+0x20bc` and `+0x20c0` of every loaded car (state 1 or 2) after the original
  `InitPlayers` bound the cars, before we change their roles; bots get all of them back (so a slot changing
  bot -> player -> bot works). The remaining readers of a controller record (+0x2000) for a car whose inputs and
  combos are skipped only read `Combo::padPort` (+0x7b4) and are inert when it is negative; nothing in the record
  differs between cars, so one shared zeroed 0x7e4-byte record is enough (at `game + 0x140a00 + 0x7e4`,
  `combos[1]`, with pad port -1). All remote cars point their controller field there (A4 finding).
- `showRelic` stores the called state/position/part for all 12 relics and draws a particle marker (kind 0x46, 20
  units above the relic, 12 for state 2 lying). The marker refreshes every 12 rule steps and on a state change;
  its scale follows state and part (appearing 0.35..1.0, lying 1.0, leaving pulses 0.55/0.90, vanishes
  1.0..0.15, flies 0.4..1.0). States 5 (away) and 6 (carried) kill the particle. A slot not called for 30 rule
  steps, `startMatch` and `endMatch` also hide it; the kill runs on the next `onGameUpdate`. A level load
  (`initAfterDbLoad` / `initPlayers`) drops old handles without killing because `particleInit` resets the fx list.
  `particleKillFx` ignores handle 0, so that handle is dropped and left to expire. There is no retail
  relic-pickup visual to drive, so this marker is an added effect, not a game effect.
- `startVolley` writes a new salvo stamp (+0x2504) and clears the hit count (+0x2508). `startSpecial`/`endSpecial`
  set up or end another player's special: start sets active, timer start, phase/aim/fx and Sweet Tooth's armed
  byte without creating weapons; end writes timer 1 and marks the timer so the online rules do not overwrite it.
- `hurtCar` queues the game's `vehicleTakeHit` with final damage: relics and the x0.25/x0.5 special scaling are
  skipped, the damage callback is not asked, and the shield still blocks. The damage callback still sees
  `damageCause()`: Shock inside a Crazy 8 shock, Ram inside Darkside's ram and blast, Ordinary otherwise.
- `setRelicCallback`: once set, Backlash (relic 3, from = shield owner, to = shooter), Relic Buster (relic 4,
  from = attacker, to = victim) and Parasite (relic 8, from = attacker, to = victim, amount = 0.7 x damage) are
  reported on every PC and not applied by the game. `setShotChangeCallback` reports dropped (`what` 1) and
  exploded (`what` 2) shots of Mine/MyBot cars; `changeShot` finds a weapon by car and tag, moves the copy, and
  for `what` 2 queues its detonation.
- `setObjectCallback` reports each breakable interactive object that breaks (type 8 entries in
  `Interactives`, numbered 0..1499 in table order); `breakObject` queues a silent break for that object (no
  callback).
- `Event::tag` and the last `fireWeapon` tag argument keep the shot callback's id with the weapon. Remote
  `CreateWeapon` calls from Other/HostBot cars are dropped unless they are machine guns or come from
  `fireWeapon`; every refused `CreateWeapon` returns 0 in v0 (no stale pointer) and a refused shot frees its
  weapon record and hides its model. `Weapons::CreateWeapon` can be refused without harm for specials.
- **Closed limit (review 4 open point):** `TMB_NET_HOOKS` is 3 now (2 closed this limit). `net/` always gives `startMatch` all eight
  cars with `used` = true; cars not in the match have owner `None`, load like the others, and `net/` calls
  `removeCar` for them at the first step. `addCar` only has to bring a loaded car back (and refuses another kind,
  A3). The game still only loads car `.NGP`, `.RTX` and `.TEX` files at level load, from the shell car lists
  written by `startMatch` or `SelectAICars`, together with `dbInitDb`, `texmResInit` and `texmInit`; those loops
  read the shell lists (4 player cars + 10 AI cars; play mode 7 adds one round list). There is no per-car loader
  during a match, and preloading every car kind at level load is not possible: there are 15 kinds (0x20..0x1e0),
  more than the 4 + 10 shell entries, all car `.TEX` files would have to fit at once in the fixed `0x1b7fff0`
  texture area filled by `texmInit`, and `dbInitDb` relocates and parses every loaded NGP file. An entry that was
  empty at level load still returns false from `addCar`; with all eight cars loaded by every match this is no
  longer a limit for the bridge. `showRelic` draws an added particle marker above the relic, not a retail
  visual. `removeCar` clears the AI list, count words, interactive id and our side tables; the game's vehicle
  table still has the slot at state 0 (lock-on skips state 0) and its radar entry is not separately removed.
  `breakObject` depends on the interactive type-8 table present at level load (up to 1500 objects).

## Review 4

REVIEW_4 was done in the order A, B, C; the game was not run (Ark starts the game, the launcher and the emulators).
All checks are `tests/test_net_hooks.py` (it compiles the real hooks against a small memory block and stand-in
originals, with `TMB_TEST_MATCH=1` set before `install` so both the configured and the test match paths are
compiled in) and a full CMake build of `tmb.exe` and `tmb-headless.exe`; `net/bridge.cpp` was syntax-only compiled
with `TMB_NET_HOOKS 2`.

- **A1:** the D6 refusal in `weaponsCreateWeaponOverride` now sets `pc = ra` (31). The test checks `pc == ra` for
  every hook that can skip its original, including the D6 branch, the pickup refusals, `dispatchHitOverride`'s
  Warthog flame-miss skip and its Blitzkrieg direct-hit skip; the `detonateWeaponOverride` returns are inside a
  lambda and are fine.
- **A2/A3:** see `addCar` above; tests remove and add for Other, MyBot, HostBot and Mine, and refuse another kind
  before any change (active and removed slots).
- **A4:** memory finding and role save/restore are described under `addCar`/Roles at load above. Tests check the
  shared controller (pad port -1), all seven AI records whole, saved controller/AI/driver record restoration on bot
  roles and owner changes, AI/driver fields cleared for non-bots, and Mine's restored loaded role.
- **A5:** `aiUpdateInputs` (0x1014a0, hooked) copies the 18 input bytes from `setCarInputs` for a `HostBot` and
  skips the original; state 2, the AI record and the AI list place stay. MyBot still runs the game's AI; switching
  HostBot -> MyBot -> Other is tested.
- **A6:** `startMatch` drives the load and `endMatch` returns to the MULTIPLAYER page (see `startMatch`/`endMatch`
  above). Tests check the shell settings, `exitUi`/`playLegalMovies`, cancel before the load, stop during the load,
  the reason 3 return mid-race, `backFromGame`, and `uiFilmClutter` forcing screen 2 once. No car/level selection,
  no second controller wait and no legal movies are done by `startMatch` itself.
- **A7:** START and lost-pad menu callback, swallowed returns/health check, and the focus hook are described under
  `setMenuCallback` above. Tests check the callback on START, the swallowed reasons 1, 2 and 6, the health check,
  `shellSetPlayerThatPaused`, one callback per lost sequence and the normal behavior again outside a match. The
  window focus part was compiled (full build) but not tried in a running window.
- **A8:** `setHold` is described above. Tests check hold on from `startMatch`, skipped `vehicleUpdate`,
  `UpdateWeapons` and `gameResolveCollisions`, queued Fire dropped, `placeCar` working while held, release with
  `setHold(false)`, and `setHold` refused outside a match (including after `endMatch`).
- **B1:** Darkside's ram/explosion branch gives `Cause::Ram` to every 10-damage hit in the step and runs the 15
  damage / 87 radius blast only once per step (`blastStep == ruleStep`). The test sends two hits in one step: both
  get cause Ram, the target takes 10 + 10 + 15, the second car takes 15 once.
- **B2:** `setCarOwner` to MyBot or HostBot sets `g_remote` false through the role path; tested with the combo
  skip hook (the skip no longer happens after the owner change).
- **B3:** the test removes, adds, hits, drives (inputs / AI) and shoots (`fireWeapon`) with entry 1 as a player car
  (Other) and entry 2 as a bot (MyBot).
- **B4:** `endMatch` still forgets all callbacks; this is required by `net/` and is written down above. The test
  sets a menu callback and a before-step callback, ends the match, and checks both are gone.
- **C:** the `TMB_TEST_MATCH=1` path is kept working: `testR4C` checks `SelectAICars`'s shell settings, the
  `InitPlayers` remote cars 1 to 7 (shared idle controller, interactive ids, no camera/HUD/pad), the emptied AI
  list, whole AI records and `setCarInputs`. The expected behavior is listed under Test match above.

## Review 5

REVIEW_5 was done in the order 1, 2, 3; the game was not run (Ark starts the game, the launcher and the emulators).

- **1. Fresh build:** the normal `tools/tmb_build.py` build was made first and again after the Review 5 commits.
  `builds/ours/game/built_from.ini` names the commit the game folder holds; the game was not started. Nothing in
  the repository changed for part 1.
- **2. Keep going in the background on the online pages:** `keepOnlineFramesGoing` now asks
  `tmb::rules::online() || tmb::multiplayer::onlinePageOpen()`. `onlinePageOpen()` is true while an ONLINE or LAN
  page is open; the MULTIPLAYER top page (even with ONLINE or LAN selected), SPLIT SCREEN (from selection on
  through the game's own screen 2) and all offline modes are false, so they keep the player's "pause in
  background". The window hook drops `pauseInBackground` and `FramePacer::backgroundHold` and restores the setting
  after, as for a running match. Tests: `tests/test_multiplayer.py` checks the state on the top page (false), during
  an open page (true), after page false (false), after `uiSetScreen`, on Triangle leaving for the title, and for
  SPLIT SCREEN with pages set; `tests/test_net_hooks.py` still passes.
- **3. Pages from outside on the MULTIPLAYER page:** `runtime/tmb_multiplayer.h` has the exact API requested
  (`Button`, `Row`, `Page`, `Pages`, `setPages(Pages)`), plus `pageInputOpen()` / `pageButton()` / `pageText()` for
  the window's event watch. Without `setPages` or when its `page` is empty, ONLINE and LAN still show NOT READY
  YET. With pages set, pressing Cross on ONLINE or LAN plays the accept sound and calls `open(lan)`, then `page`
  every frame; `false` returns to our top page with the same selection (ONLINE / LAN / SPLIT SCREEN) and does not
  call `closed`. Leaving by `uiSetScreen` (or any other way out of screen 2) calls `closed` once. After `startMatch`
  sets `exitUi`, the page is kept, its input is off while the match runs, and when `endMatch` comes back to screen 2
  the page shows again and takes input if `page` still returns true; if it returns false, the top page shows.
  All callbacks run on the game thread with no lock held (`press` can call `tmb::net::startMatch`); after a
  callback sets `exitUi` the frame stops with no further draw or screen-variable write. Drawing (640x480 font
  subpixels): centered title at y=16 px; rows from y=76 px with 28 px spacing, 8 visible and scrolled to keep the
  chosen row; people beside the rows when both exist (or full width alone), scrolled the same way; notice centered
  at y=330 px (`0x14A0`) in the red of NOT READY YET (`0x6C, 0x1A, 0x1C`); help centered at y=440 px; chosen text
  larger (`1.6` rows, `1.5` people) and bright, normal `0x30/0x26/0x1C`, unusable darker, setting rows `< value >`
  with the arrows kept when the value is cut; all texts cut to their column, centered texts cut to the screen
  width. Player names and match titles keep only the font's characters (space, `0x21..0x60`, lowercase a-z) and
  go through `Guest::string` as bytes, never as a format string. Tests in `tests/test_multiplayer.py` compile the
  real `runtime/tmb_multiplayer.cpp` against stubs and cover open (ONLINE `lan=false`, LAN `lan=true`), press
  order and one call per press, page false, type (characters and 8 for delete), text only while open, longer row
  and people lists with scrolling, cutting and right alignment, setting arrows, unusable darkness, strange
  characters (`%S%N`, control/high bytes, UTF-8, `{`) and every drawn string's font characters, `exitUi` after
  press/open with no draw or screen writes, return to the same page after `endMatch`, and `closed` on `uiSetScreen`.
- **Keyboard and controller:** `bozo/tmb_window.cpp` installs an SDL event watch before `runWindow`. While a page is
  open for input it starts SDL text input on the focused window (and stops the same window even if the page closes
  while the game is unfocused); printable keys and Backspace arrive through `SDL_EVENT_TEXT_INPUT` / `pageText`
  (8 = delete, repeats too), arrow keys are page directions, Escape is Back, Enter/WASD/Backspace never turn into
  menu buttons, and `uiGetInput` flags are cleared on open-page frames so keys do not steer the page either.
  Player 1's gamepad follows `input.ini` bindings (buttons and stick axes with edge detection, gamepad places in
  hot-plug order like `DevicePad`; trigger axis motion also matches the virtual `LEFT_TRIGGER_2` /
  `RIGHT_TRIGGER_2` button bindings) and always works while the page is open. `tests/test_multiplayer.py` also
  checks the window source for the watch and keyboard rules; the window/source and the input were not tried in a
  running game.
- **Not done:** no running-game test. The drawing, font output, SDL text input, controller page input, background
  frames and the connection to `net/` were only compiled and unit-tested. `net/` files were left alone and out of
  the commits; `TMB_NET_HOOKS 2` stayed set for Review 5; no launcher or map JSON files were changed.

## Review 6

REVIEW_6 was done in the order 1, 2, 3, then the audit fixes and a fresh full build; the game was not run (Ark starts
the game, the launcher and the emulators). `net/` files were not changed.

- **1. Enter is OK on the pages:** `bozo/tmb_page_keys.h` maps the page keys in one pure function (`pageKeyAction`):
  Enter and keypad Enter send `Button::Ok` (key repeat ignored, not with Alt; letters, space and Backspace unchanged,
  Backspace repeats too, arrows and Escape as before). `bozo/tmb_window.cpp` uses it for the ONLINE / LAN pages.
  `tests/test_multiplayer.py`'s `test_page_enter_is_ok` compiles the helper with a stub `SDL_keycode.h` and checks
  Enter, keypad Enter, repeat, Alt, Backspace repeat, arrows, Escape and letters; the window source check requires
  `pageKeyAction`.
- **2. `net/` in `tmb.exe`:** `cmake/bozo.cmake`, target `tmb` only and only if `net/plug.cpp` exists: all
  `net/*.cpp` except `https_openssl.cpp` on Windows and `https_win.cpp` elsewhere, `net` include, C++20,
  `TMB_HAS_NET=1`; Windows links `ws2_32 winhttp bcrypt crypt32 iphlpapi`, elsewhere OpenSSL SSL/Crypto; `net/tests`
  is not built. `bozo/tmb_window.cpp` constructs one `tw::net::Plug` under `#if TMB_HAS_NET`, after the menu hooks,
  `game`/`host` exist and just before `runWindow`, so it is destroyed after the window closes and before `host`.
  Settings: `--name <name>` (the launcher passes `player_name` when non-empty), `TMB_SERVER` (empty is right: no
  public server yet), `TMB_ONLINE_ALONE=1`, `maps` = absolute `online/maps` beside the ELF, `build` = version and
  commit from `built_from.ini` beside the ELF (`buildStamp()`, fallback `TMB_PORT_VERSION`). The 24 measured JSON
  files from `reference/online/maps/` are committed in `online/maps/`; `tools/tmb_build.py`'s stage step and stamp
  include them and copy the folder into the game folder, and the release source comes from `git archive HEAD`, so
  the tracked maps ship and its build stage copies them too. The build log shows all `net/*.cpp` (except
  `https_openssl.cpp` on Windows) compiled and linked, and `online/maps` with 24 files staged.
- **3. Words on the picture, match input and capture:** `runtime/tmb_net_hooks.h` has `TMB_NET_HOOKS 3` and the exact
  API: `OverlayText { float x = 0, y = 0; float size = 1; uint32_t color = 0xFFFFFFFF; int align = 0; std::string
  text; }`, `setOverlayCallback`, `setMatchInput` and `captureInput`, plus the window-facing `matchInputOpen`,
  `matchButton`, `matchText`, `matchCapturePad` and `matchCaptureKeyboard`. The overlay callback runs on the game
  thread with no lock held for each drawn match frame (also while held) from `timerEndOfRealTimeProcessing`, before
  `native::onFrameEnd` publishes the frame; it also runs on displayDialog's pause / won / lost / results frames at
  the dialog font flush after the darkening, so the overlay is drawn last over the HUD. Text uses the HUD messages'
  font (font 1, `Hud::UpdateMessage` normal paths): size 1 is the font's default size 12 / spacing 1 (153 x 96
  sub-pixels, advance 169), other sizes scale it; `color` is RRGGBBAA (the AA byte goes into the font record's alpha
  and the GIF colour tag is rebuilt); characters are sanitised like the pages (space, 0x21..0x60, a-z), texts are
  cut to 80 characters and at most 64 texts are drawn; x is 640 x 480 with the `(viewW - 640) / 2` offset of the
  middle 4:3 part of a wide view and y scales by `viewH / 480`; the overlay uses the `tmb::twod` overlay-text anchor
  so it stays out of the own-pass HUD shift and view clipping. The font 1 record and gp font state are restored after
  drawing. `setMatchInput` uses the same window event watch as the pages (player 1 gamepad bindings, arrows,
  Backspace = 8 with repeat, Enter = 13, Escape = 27, typed characters via SDL text input); events are queued and
  drained at the top of `onGameUpdate` before the game lock, callbacks are copied under the lock and called without
  it. With nothing captured only T and Enter come, as `type('t')` and `type(13)`; Enter from the keyboard does not
  trigger START while match input is open. `captureInput(true, ..)` routes pad buttons to `button` and removes the
  pad from player 1's car input (the car rolls on); `(.., true)` does the same for the keyboard; the other device
  keeps driving. START from the gamepad/mouse is always kept for `setMenuCallback`. `endMatch` clears the overlay and
  input callbacks, capture flags, queue and open state, as for the other callbacks. Tests in
  `tests/test_net_hooks.py` cover the API, sanitising, 64/80 limits, HUD font metrics, RGBA alpha, middle-4:3
  position, 640x480 y scale, held frames, font record restore, match input order/Enter 13/Escape 27, callback with no
  lock held (another thread calls `setHold`), capture flags and `endMatch` clearing; `tests/test_multiplayer.py` checks
  the window event-watch and capture source and the dialog overlay call.
- **Audit fixes (`61cfded`):** overlay size 1 uses font 1 HUD message metrics (153 x 96, spacing 16, advance 169) and
  restores the font 1 record and colour tag after drawing; the AA byte of RRGGBBAA is applied; the overlay also draws
  on pause/results dialog frames; keyboard Enter opens chat without also firing START (gamepad/mouse START kept).
- **Not done:** no running-game test. The overlay drawing on HUD and pause/results dialogs, font output and alpha,
  SDL text input/event routing, controller capture and START routing, LAN/online play with the compiled `net/` and
  maps were compiled and unit-tested only. Ark starts the game, the launcher and the emulators.

## Review 7

REVIEW_7 was done in the order 1, 2, 3, build, then `TMB_NET_HOOKS 4`, the audit fix and another fresh full build;
the game was not run (Ark starts the game, the launcher and the emulators).

- **1. Missing TMBO balance:** `runtime/tmb_rules.cpp` adds `FREEZE_ENERGY` (0x4fb4c4) 350 and `SEMI_RAM_DAMAGE`
  (0x4fa974) 38 to `g_tunables`. Online only, a frozen car takes full damage: `vehicleTakeHit` is called with
  `+0x483` clear, then the frozen byte is put back and `+0x450` gets the damage the original applies (after shield,
  AI-vs-AI half/zero, Minion shields and tanker handling); `+0x44c = 240` is set past 10. The SkillHD counter is now
  per car slot in `runtime/tmb_net_hooks.cpp` (`g_skillHits`), across all SkillHD hits on cars for that car's life
  and whatever weapon mix; the hit that finds it at 10 on a non-frozen car gets 15 (kind 0x0D) or 5 plus
  `VehicleInitJump(..., 4)`, then the count goes past 10; no messages, count sound or good sound; rocks (0x1C) and
  spikes (0x12) reset it to 0; car death/return and match changes reset it. `+0x2504/+0x2508` are not used for this
  count. `InitWeapon` clears the target's `+0x24b8` lockedOn online for Spectre missiles (kind 0x15), and
  `UpdateWeapons` clears lockedOn on all cars after the original. Gas can bull's-eye is behind `kGasCanBullsEye`
  (`false`): `UpdateGasCanTrans` runs under a flag that drops message 0x36, and its damage is put back to
  `GAS_CAN_DAMAGE` 11. Player-driven Minion fireballs (kind 0x1F from kind 0x1E0 state 1) are created with no target
  or target point. The ricochet bank shot (30) has a comment: it stays as in retail. `InitWeapon` and
  `UpdateGasCanTrans` have new `TMB_PORT_ORIGINAL` markers in `decomp/src/weap.cpp` (the seven REVIEW_7 section 0
  markers are intact).
- **2. TAMED:** `tmb::rules::setTamed(bool)` / `tamed()` in `runtime/tmb_rules.h/.cpp`; `net/bridge.cpp` calls it
  before `startMatch`, and `endMatch` clears it. Online only: Axel takes full damage during his special (no x0.25),
  Crazy 8's first shock is 0 instead of 16, and Warthog's special fires no fireballs. Offline is unchanged.
- **3. Online guards:** `tmb::rules::setOnline(true)` calls `bozo::net::setLive(true)` and clears `FramePacer`
  pause, frame steps and speed; the engine's live guards stop pause, fast forward, frame stepping, the Cheats tab
  and the PC SETTINGS page, and the frame pacer runs at speed 100 without holds. `runtime/tmb_state.cpp` installs an
  `OnlineLoadGuard` (`SyncHooks::allowLoad`) in `bozo/tmb_window.cpp` and `bozo/tmb_headless.cpp`; while online, F7,
  the F2 window, PC SETTINGS and `--load-state` log one line and do nothing, while saving stays. `runtime/tmb_cheats.cpp`
  has `syncOnline`: when online it closes the locks `Unlock everything` opened and stores all Cheats-tab values
  (plus the story start) switched off; after the match it puts them back. All cheat actions, `setValues`, the tab
  drawing, `cheatChange` and the menu guards also check online. Matches end and everything works again.
- **4. Build and hooks 4:** `runtime/tmb_net_hooks.h` has `TMB_NET_HOOKS 4`; the new `net/` files (`hud.cpp`,
  `hud.h` and the changed bridge/plug/online/room/match/pages files) are committed and built into `tmb.exe`; the
  fresh build stages `online/maps` and its `built_from.ini` names the final commit. `tests/test_net_hooks.py` adds
  native hook tests for every REVIEW_7 balance rule and source checks for the guards, and all files in `tests/`
  pass.
- **Audit fix (`11e72ed`):** the frozen counter now uses the damage the original applies after its shield,
  AI-vs-AI half/zero, Minion shield and tanker early-exit rules; tests cover those paths.
- **Not done:** no running-game test. The balance hooks, TAMED, the online guards, the compiled `net/` files and the
  new build were compiled and unit-tested only. Ark starts the game, the launcher and the emulators.

## State

Review 3 (A0, A/B, C, D), REVIEW_4 (A, B, C), REVIEW_5 (1, 2, 3), REVIEW_6 (1, 2, 3), REVIEW_7 (1, 2, 3, 4) and
the audit fixes were compiled and checked with the Python unit tests plus a full `tools/tmb_build.py` build and a
syntax-only compile of `net/bridge.cpp` with `TMB_NET_HOOKS 4`; none of it was tried in a running game.
`TMB_NET_HOOKS 4` is set in the header, so the bridge compiles with `TMB_NET_HOOKS 4` and `Bridge::complete()` is
true. Ark starts the game, the launcher and the emulators. The fresh full build after the Review 7 audit fix stages
`online/maps` (24 files) and the new `net/` files (`hud.cpp`, `hud.h` included) in `builds/ours/game`, and its
`built_from.ini` names commit `11e72ed780ae63151a4439d4112b1dc3479e76fb`; the game was not started.
`tests/test_port_original.py` checks A0, `tests/test_net_hooks.py` compiles the real hooks against a small memory block
and stand-in originals for A1-A6, D, REVIEW_4 A1-A8, B1-B4, C, REVIEW_6 part 3 and REVIEW_7 (frozen car, SkillHD
counter/bonus/jump/reset, Spectre marks, gas can switch, Minion, TAMED), and `tests/test_multiplayer.py` compiles the
real MULTIPLAYER page against stubs for REVIEW_5 parts 2 and 3 and tests the REVIEW_6 part 1 Enter mapping and window
source; none of the tests run the game.

| Part | Commit | Tested in running game | Only compiled / unit-tested |
|---|---|---|---|
| 1 Test match, owners, remote slots | `7ebe8cd` | No | Yes |
| 2 Fixed steps, offline unchanged | `f84347f` | No (the one-minute offline step log was not run) | Yes |
| 3 Hooks, actions, pickup control, weapon data | `ed2a78d` | No | Yes |
| 4 Online balance extras | `a158727` | No | Yes |
| 5 Relics | `e6b977a` | No | Yes |
| Review 2 A1, B1-B6, C and section 4 second pass | `0e5c37b` | No | Yes |
| Required gaps and exact lock-on (Warthog 350, Minion forward flame, Blitzkrieg 200, rock slope 55, Evade/Assassin, Outlaw 900, upward cone) | `53f8271` | No | Yes |
| Section 4 bug fixes (Roadkill rules without specialActive, Warthog 1-in-2/1-in-4 and fireball lock-on 16, Minion flame start, Crazy 8 machine gun excluded, Outlaw slot 1 check, satellite upward rule, Mr. Grimm scythe lock-on 13) | `a814ad5` | No | Yes |
| Section 4 audit fixes (Warthog fireball 30/40 timing, pause on flame hit, per-step 16 degree lock, Shot callback/event; cone sweep line of sight) | `3ed3cf9` | No | Yes |
| Review 3 A0 (39 `TMB_PORT_ORIGINAL` markers and A0 test) | `053a489` | No | Yes (A0 test) |
| Review 3 A/B/C/D fixes, exact D API and native hook tests | `83382e0` | No | Yes (hook test and build) |
| Review 3 audit fixes (entry/slot map for sparse rosters, removeCar AI/count/tag cleanup, addCar bot list restore, D6 refusal return 0, sparse + D6 tests) | `0b21cab` | No | Yes (hook test and build) |
| Review 3 D showRelic particle visual (state/part scaling, 12-step refresh, hidden/killed states, stale/start/end cleanup, test) | `a932e1e` | No | Yes (hook test and build) |
| Review 3 D audit fixes (drop relic particle handles on level load, ignore handle 0 which `particleKillFx` ignores, shared hide/reset helpers and named constants, expanded visual lifecycle tests, docs add preload limits) | `b53690d` | No | Yes (hook test and build) |
| Review 4 A and B fixes and `TMB_NET_HOOKS 2` (D6 returns to ra, addCar interactive id/kind check, saved roles and shared idle controller, HostBot inputs, startMatch load and endMatch return, menu callback and swallowed ends, focus hook, setHold, Darkside second hit cause, tests) | `ef27e10` | No | Yes (hook test and build; bridge.cpp syntax-only with `TMB_NET_HOOKS 2`) |
| Review 4 C (Test match expected behavior and review 4 notes in NET_HOOKS.md; `testR4C` is in `ef27e10`) | `99edab0` | No | Yes (hook test and build) |
| Review 4 audit fixes (actual `#define TMB_NET_HOOKS 2`, real A4 layout +0x2000/+0x2004/+0x2008 with driver record restore, zero-view rtPauseRT, Warthog/Blitzkrieg dispatchHit skip tests) | `2b527be` | No | Yes (hook test and build; bridge.cpp syntax-only with `TMB_NET_HOOKS 2`, header defined check) |
| Review 5 part 2 (frames keep going on ONLINE/LAN pages: `onlinePageOpen()`, keepFramesGoing, window comment, `test_multiplayer.py`) | `f004d5b` | No | Yes (multiplayer + hook tests and build) |
| Review 5 part 3 (`setPages` API, drawing, scrolling, sanitising, SDL event watch keyboard/controller input, page after `endMatch`, tests) | `494105c` | No | Yes (multiplayer + hook tests, build; bridge.cpp syntax-only with `TMB_NET_HOOKS 2`) |
| Review 5 audit fixes (`onlinePageOpen()` only while a page is open; controller trigger remaps; docs/tests) | `0c91dd0` | No | Yes (multiplayer + hook tests and build) |
| Review 6 parts 1-3 (Enter/Keypad Enter Ok on pages; `net/` in `tmb.exe`, `--name`, `TMB_SERVER`, `online/maps`, build stamp; `TMB_NET_HOOKS 3` overlay text, match input, capture input) | `ccc82c1` | No | Yes (multiplayer + hook tests, full build with `net/` and 24 maps; bridge.cpp syntax-only with `TMB_NET_HOOKS 3`) |
| Review 6 audit fixes (overlay HUD message font metrics, RRGGBBAA, font record restore, overlay on pause/results dialogs, keyboard Enter vs START) | `61cfded` | No | Yes (multiplayer + hook tests, full build; bridge.cpp syntax-only with `TMB_NET_HOOKS 3`) |
| Review 7 parts 1-4 (TMBO balance misses, TAMED, online guards, new `net/` files in `tmb.exe`, `TMB_NET_HOOKS 4`) | `aa2e229` | No | Yes (all seven `tests/test_*.py` files pass; hook tests for frozen, SkillHD, Spectre, gas can, Minion, TAMED; full build; bridge.cpp syntax-only with `TMB_NET_HOOKS 4`) |
| Review 7 audit fix (frozen +0x450 counts the damage the original applies after shield, AI-vs-AI half/zero, Minion shields and tanker early exit; regression tests) | `11e72ed` | No | Yes (all seven `tests/test_*.py` files pass; full build, `built_from.ini` names `11e72ed780ae63151a4439d4112b1dc3479e76fb`) |

Audit fix commit: `0e6da81` (saved hook arguments, Assassin visibility re-applied every step, Outlaw ammo returned
next step, Evade/Assassin lock point cleared, `setCar` special state unified).

Second audit fix commit: `624037f` (offline shot callback writes/cancels nothing, B2 death check in both modes, B6
controller records packed without overwriting `drivers[0]`, `placeCar` clears `fieldsSinceSpawn`, online shot rules
applied to `fireWeapon`/Warthog fireballs, rock proximity hits use the 5-rock salvo cap, SkillHD message ids
deshifted).

Required-gaps audit fix commit: `2e9d6f2` (rock ground-probe pointers saved before the originals, upward cone
allows any downward pitch, Outlaw's 900 limit gated on his special being active, Blitzkrieg's effective blast
range stays 200 in level 20 game modes, docs updated).

Section 4 bug fix commit: `a814ad5` (Roadkill rules no longer wait for `specialActive`; Warthog aimed hit is one in
two with fire skipped on a miss, cone sweep is one in four, fireball lock-on 16 is looked up when fired; Minion
fake aim is seeded before `FireSpecial` at 200; Crazy 8 shock hook skips machine gun damage; Outlaw 900 and upward
lock-on use the selected weapon slot as TMBO does; Mr. Grimm's scythe gets a 13 degree lock-on).

Section 4 audit fix commit: `3ed3cf9` (Warthog's fireball timer waits 30 steps then 40, pauses while a car is in
the flame, refreshes the 16 degree lock each elapsed step and emits the Shot callback/event; the cone sweep tests
line of sight with `hdLosCsTest`, counting only a hit on the target car as clear).

Review 7 audit fix commit: `11e72ed` (frozen-car +0x450 counts the damage `vehicleTakeHit` applies after shield,
AI-vs-AI half/zero, Minion shield and tanker early-exit rules; regression tests added).
