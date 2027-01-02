# Level options: pedestrians, traffic, destroyed things (REVIEW_8 part 5)

Research only. Addresses are from the USA executable and `decomp/src`; `game` is `sdata->game`,
the `TheGame` base (`GameData::theGame` at `GameData + 0x22e50`; `game + 0x1b0000` is the high
block inside `TheGame` that the decomp records call `gameHigh`).

## 1. Pedestrians

### Where they are made

- Level data: the `.ped` file is read by `PedPTool::readPointsFromDisk` (`0x153a20`) into the
  `PedWorldManager` at `game + 0x19e2d0` (record `decomp/src/records/PedWorldManager.h`):
  20 `PedAttractGroup`s of `0x670` bytes from `+0x10` (points, spawn points, boxes), 96
  `AttractPed`s of `0x90` bytes from `+0x80d0`, their free list at `+0xb6d0`/`+0xb730`, per-group
  ped counts `+0xb740`, ped ids `+0xb754`, active groups `+0xb934`/`+0xb938`, and the run flag
  `on` at `+0xb944`. Called from `TheGame::InitAfterDbLoad` (`0x12f258`, `kPedReadPointsFromDisk`).
- `PedWorldManager::init` (`0x10d538`, called from `TheGame::InitBeforeDbLoad` via
  `kPedWorldManagerInit`) clears the counts and free list, sets `on = 1` and marks all 96
  `AttractPed` slots free.
- The actual pedestrian objects are the 96 `Pedestrian`s of `PedPimp` (`_7PedPimp$s_ped`,
  `0x8c` bytes each, `PedPimp::init` `0x1533f0`), allocated by `PedPimp::allocPedType` (`0x153568`)
  and turned into a db record by `allocPedDbId` (`0x153548`).
- `PedWorldManager::activateGroup` (`0x10d800`) takes a free `AttractPed` (only while the free
  count is under `0x60`), allocates a ped type (or steals one with `stealPedFromOldGroup`
  `0x10d960`), and calls `AttractPed::init` (`0x10b1b0`). `deactivateGroup` (`0x10db38`) shuts
  the group's `AttractPed`s down and returns them to the free list.

### Where they are updated

- `TheGame::Update` (`0x12fe28`) calls `PedWorldManager::update` (`0x10d5b0`, `kPedWorldManagerUpdate`)
  every unpaused frame, after `HealthStands::update`.
- `PedWorldManager::update`: returns at once unless `on != 0`; then calls
  `managePedGroups` (`0x10d6c8`). `managePedGroups` checks every group box (`PedAttractGroup::isIn`
  `0x10b120`) against the positions of the game's players (`game + 0x1504b0` players, each
  player's vehicle index at `game + 0x1b3dd4 + 4*i`, vehicle at `game + 0x1b28b0 + index*0x2d00`,
  its model record at `+0x2018`, position at `+0x10`). A group with a player inside is activated
  if not active; a group with none is deactivated if active.
- Each active group's ped ids are looked up (`PedPimp::getPedPointer` `0x153678`) and the ped's
  strategy (`ped + 0x88`) virtual update is called: `AttractPed::update` (`0x10b2c8`) for
  `AttractPed`s (behaviour update, animation, model), or `BurnMan` for burning pedestrians.
  `AttractPed::takeHit` (`0x10ced0`) is the damage entry (called through the interactives table,
  type 2 `fodderTakeHit`), and `AttractPed::updateDeath` (`0x10d1a8`) / `killPed` (`0x10d220`)
  handle death.

### Cleanest switch-off

- The game already has an "off" switch for this manager: `PedWorldManager::on` (`game + 0x19e2d0
  + 0xb944`). `PedWorldManager::init` sets it to 1. `TheGame::InitAfterDbLoad` (`0x12f258`)
  itself sets it to 0 in its `clearWord` branch when `TheGame::playerCount` (`game + 0x1b3db8`)
  is 3 or more, or when `TheGame::gameMode` (`game + 0x1ae650`) is 4; in that case it also leaves
  `plightActivate` uncalled. When `on == 0`, `PedWorldManager::update` returns immediately:
  no groups are activated, no peds are spawned or updated.
- For a per-player setting, set `PedWorldManager::on = 0` after `InitAfterDbLoad` (or at the end
  of `PedWorldManager::init`) in a match, and restore it for attract mode/menus (gameMode 0)
  if that mode uses peds. If groups are already active when the setting is switched off, call
  `PedWorldManager::deactivateAllGroups` (`0x10dce0`) once: it calls `deactivateGroup` for every
  active group, which shuts down and frees the `AttractPed`s. Doing only `on = 0` without this
  leaves the active `AttractPed`s' models in the world; they stop updating.
- This setting is local to each PC: `PedWorldManager` and `AttractPed` are visual/level actors
  driven only by local player positions, not by the vehicle simulation. It does not need a host
  decision or a network message (unless a mode later makes peds scoring targets).
- Peds outside `PedWorldManager` are **not** covered by `on`:
  - `BurnMan` (three at `game + 0x1aace0`, see `gameUpdateBurningMan` `0x134ca8` and the
    `BurnMan` record): burning pedestrians spawned by `vehicleBlowUpCar`; allocated through
    `PedPimp::allocPedDbId` (`0xbc8`).
  - `ElectrocutionPeds` in PRISON (`Prison + 0xd4`, `initAfter` `0x1597b8`, `update` `0x1592f0`):
    three peds from the db (`0xc10`, `0xc08`, `0xc08`).
  To turn off *all* pedestrian actors, gate those too, not only `PedWorldManager::on`.

## 2. Traffic

There are two traffic systems in the USA build.

### Fodder traffic (street cars on all levels)

- Made at level load by `TheGame::InitializeFodderCars` (`0x131600`), called from
  `Shell::InitPlayers` (`0x15eeb0`, `kInitializeFodderCars`).
  - Vehicles with kind `0x7d0..0xbb7` (2000..2999) in the vehicle list (`game + 0x1b28c0`,
    count `game + 0x1b3db4`, stride `0x2d00`) are candidate fodder. Kinds below 2288 are
    highway fodder (counted in `sdata->numHighwayFodder`), the rest street fodder.
  - The first is stored at `TheGame::firstFodderCar` (`game + 0x1b28e8`). Up to 15 cars (33
    when `playerCount == 1`) are enabled through `TheGame::SetFodderCar` (`0x131848`), which
    stores the slot/model and calls either `Vehicle::highwayFodderInit` (`0x12adf0`) or
    `Vehicle::fodderInit` (`0x12b380`).
  - The resulting count is `TheGame::fodderCount` (`game + 0x1b3dc8`), also
    `sdata->newNumFodder` / `maxNumFodder`. On level 2 (FREE WAY) it then calls
    `TrafficDirector::trafficDirectorInit` (`0x18cd68`, `game + 0x154e30`, highways at
    `game + 0x15057c`, first car, highway count).
  - The game already has zero-traffic branches here: mode 2 (`game + 0x1b3db0`? level word used
    in this routine, see code) with 2+ players sets `fodderCount = 0` and calls
    `trafficDirectorInit(director, highway, 0, 0)`; game mode 4, or 3+ players with no first
    fodder car, sets `fodderCount = 0`.
- Updated:
  - Each live fodder car is a normal `Vehicle` in state 3; its `vehicleUpdate` (`0x1a83a8` =
    `Vehicle::update`) calls `fodderUpdateInputs` (`0x12b560`), `highwayFodderUpdateInputs`
    (`0x12af88`), `fodderUpdateCheapMode` (`0x12ae20`) and, when far from players,
    `fodderRespawn` (`0x12b418`, random spawn point from `game + 0x1591b0`).
  - `TheGame::gameUpdateFodderFlags` (`0x133420`) each frame measures each state-3 car against
    the game's player list, sets its nearest distance `+0x208c` and its near flag `+0x2110`
    (used for cheap mode/detail culling), and cycles the frame counter `game + 0x1b3fc8`.
  - `TheGame::gameCheckNumFodder` (`0x131a10`) enables or disables cars to match
    `sdata->newNumFodder` via `vehicleEnable(..., 3)` / `vehicleDisable`; on level 2 it also
    calls `TrafficDirector::changeFodder` (`0x18cfa0`).
- Freeway only (`HighwayDirector`, two per `TrafficDirector` at `game + 0x154e30`, records
  `HighwayDirector`/`TrafficDirector`):
  - `TrafficDirector::update` (`0x18d030`) is called from the level-2 branch of
    `TheGame::Update`; it drives the toll gates and calls `HighwayDirector::update` (`0x18d9c8`
    or `0x18dcc0` with two cars).
  - `HighwayDirector::populateSegment` (`0x18e648`) spends a spawn credit per lane at the
    `HighwayDirector::density` float (`+0x1ec`, set by `HighwayDirector::setTrafficDensity`
    `0x18d768`: 0.13 one player, 0.06 two players) and calls `spawn` (`0x18e768`) to pop a
    disabled vehicle, place it, call `Vehicle::highwayFodderInit` and enable it.
  - `HighwayDirector::pruneSegment` (`0x18e890`), `clearSegment` (`0x18e378`),
    `pruneAllVehicles` (`0x18e7e8`) and `HighwayDirector::disable` (`0x18d008` / `0x18e320`)
    push cars back on the free stack (`+0x28`, depth `+0x1b8`).

### Cleanest switch-off (host setting)

Traffic cars are simulated vehicles and affect collisions, RNG (`mathfRand` in `fodderRespawn`
and `spawn`) and other PCs in a lockstep/online match. The host must choose traffic on/off
before the level is loaded, and every PC must be told and take the same branch:

1. At level load, take the game's own zero-fodder path in `TheGame::InitializeFodderCars`
   (`0x131600`): leave `firstFodderCar`/candidates unconverted, set `fodderCount = 0`,
   `sdata->newNumFodder = 0`, `sdata->maxNumFodder = 0`; on level 2 call
   `TrafficDirector::trafficDirectorInit(director, highways, 0, 0)` (this is exactly what the
   built-in "mode 2, 2+ players" branch does). The cleanest hook point is therefore inside or
   around `InitializeFodderCars` (or `Shell::InitPlayers` just before
   `kInitializeFodderCars`), not in every vehicle update.
2. If traffic is switched off mid-level: set `sdata->newNumFodder = 0` and call
   `TheGame::gameCheckNumFodder` (`0x131a10`), which disables every fodder car (state no longer
   3, so `fodderRespawn` is not called), and on FREE WAY call
   `TrafficDirector::changeFodder(director, firstFodderCar, 0)` (or
   `HighwayDirector::pruneAllVehicles` on both directors) so `populateSegment` cannot re-spawn
   them. `HighwayDirector::setTrafficDensity` can additionally set density to 0, but
   `changeFodder`/`populateSegment` still need the vehicle list count at 0; setting density
   alone is not enough.
3. Broadcast the boolean host decision before the load (same place the host sends the level
   and rules); clients apply the same `InitializeFodderCars` branch. Do not let each client
   decide locally, and do not let a client change it during a match.
4. The freeway toll gates live in the same `TrafficDirector`; starting it with count 0 keeps
   its gate state machine working (it updates gates independently of spawned cars), but
   `AmbientTrafficSound`/toll-gate sound may still be active unless also gated.

## 3. Destroyed things and how their state is kept

### Registries

- `Interactives` (`sdata->interactives`, shell data `0x426720`; `decomp/src/interact.cpp`):
  `objects[2048]` at `+0`, `types[2048]` at `+0x2000`, `count` at `+0x4000` (init starts at 1,
  slot 0 is none). `Interactives::Add(type, DbInteractive*, pos)` (`0x142d40`) appends and
  stores the position pointer on `DbInteractive::position` (`+0`); `SetInteractive`
  (`0x142d70`) replaces an entry; `DispatchHit` (`0x142d98`) routes damage by type (1 vehicle,
  2 fodder/AttractPed, 3 object virtual, 4..7 helicopter/envheli/junkjet/blimp, 8 Destructible,
  9 none, 10 GasTank, 11 LoopTank, 12 FinalBoss). `GetInteractive` is `0x142d88`.
- `Destructibles` (`GameData::shellDestructibles` at `GameData + 0x1f5a40`, i.e.
  `game + 0x1d2bf0`; symbol `0x42a740`; record `decomp/src/records/Destructibles.h`): up to 1500
  `Destructible` entries of `0x40` bytes, count at `+0x1bd54`, plus `initCleared` `+0x1bd58`.
  One `Destructible` entry holds: health `+4`, startHealth `+8`, damageTaken `+0xc`, node
  `+0x10` (hierarchy node: opcode 31 staged or opcode 6), interactive index `+0x18`, hit point
  `+0x20`, angles/direction `+0x30`.
- Registered while the level database is parsed: `dbProcInteractive` calls `AddDestruct`
  (`0x1212d0`, from `db.cpp` `kAddDestruct`) for destructible nodes, and
  `AddVehicleDestruct` (`0x1253e0`) for vehicle destructibles. `AddDestruct`:
  - appends to the `Destructibles` array;
  - calls `Interactives::Add(8, entry, &entry->position)` and stores the returned interactive
    index in the node's word bits 7..17 and in entry `+0x18`;
  - picks starting health from the id table (ids `0x1770..0x28e8`; values 1, 2, 3, 4, 5, 10,
    25, 30, 40, 60, 75, 100, 150 or 1800; default 30) into `+4` and `+8`, and the node's `+0xa`
    for opcode 31;
  - records some node interactive indices in level-block words (`game + 0x1a8000 + 0x2974..
    0x2984` etc.), and resets a few ids' animations to frame 0.
- `Destructibles::Init` (`0x121298`) initialises `RigidDebris` and clears the count;
  `Destructibles::Update` (`0x121bc8`) just tail-jumps to `RigidDebris::updateAll` (`0x15a3a0`).
  `ResetDestructs` (`0x125470`) walks all entries, copies `startHealth +8` back to `health +4`,
  and clears byte `+8` of opcode `0x1f`/6 nodes (used by `TheGame::InitForReplay` `0x12f828`).

### How destruction happens

- `Interactives::DispatchHit` type 8 calls `Destructible::TakeHit` (`0x121bd0`). A direct
  vehicle hit calls `Destructible::VehicleTakeHit` (`0x125430`), which copies the hit point and
  direction to `+0x20`/`+0x30` and jumps to `Destructible::GenericTakeHit` (`0x125028`).
  - `TakeHit` checks opcode: opcode 31 staged nodes take damage through `GenericTakeHit`;
    opcode 6 etc. require stage byte `+0xb >= 2`, drop health, and call `DoEffect(at, damage,
    by, node, id, 1)`.
  - `GenericTakeHit` walks the staged parts (hier node `+0x10`: stage byte `+8`, stage count
    `+9`, 20-byte stages from `+0xc`, damage per stage at `+0xa`), applies per-stage rules
    (some ids ignore hits below speed 1.22222, some only break for vehicles in level 20, etc.),
    starts the stage animation (`animationGetHandle`/`animationStart`), and calls `DoEffect`
    for each broken part.
- `Destructible::DoEffect` (`0x121dc0`) is the single place that plays destruction. Its effect
  is selected by the id binary search (`0x1770..0x2b20`): thrown/rigid debris
  (`RigidDebris::rigidDebrisTakeHit` `0x159ce0`, `TheGame::BlowDebris` `0x10de38`,
  `TimberDebrisPool::BlowDebris` `0x189650`), audio (`playDestructibleSound` `0x185f90`,
  city lamp/light pole/level-specific sounds), particle effects (`particleCreateFx` `0x1e6610`,
  `particleCreateFxMatrix` `0x1e67d0`, `particleCreateFadingFlame` `0x1e8e88`), node switches
  (`hierSetSwitch` `0x1d4ff8`), level events (`gameOpenAsylum` `0x134a58`,
  `gameOpenCityCorridor` `0x1346c0`, `prisonTriggerCraneDestruct` `0x159010`,
  `prisonGuardTowerDestroyed` `0x125730`, bridge dust/destruction, `blowUpCar` `0x12e390`,
  `startShockingPed` `0x125740`, secret door, kill ball, unlocks with messages for prison /
  suburb / junkyard, timed fires, ambient stream state), counters and interactive chains in
  the level block (`game + 0x1a8000 + 0x2940..0x2b20`), `DispatchHit` chains, and animations
  started by handle (`0x2909..0x2912`, `0x2849`, `0x27e2`, `0x27e3`, `0x28a5`). At the end it
  settles the node's health and damage (`+4`, `+0xc`) and marks the hit blocked in
  `TakeHitDat` (`0x150560`).

### How to begin with things already destroyed, without noise, explosion or points

The clean rule is: **register normally, then write the post-destruction state directly; never
call `TakeHit`/`GenericTakeHit`/`DoEffect`/`DispatchHit` for the pre-destroyed objects.**
`DoEffect` is all-or-nothing: it always runs the sound/fx/debris/message/level-event code for
the id, and those paths can also call `DispatchHit` (`0x142d98`) or `blowUpCar`, which is where
explosions, messages and any score/points come from. There is no silent flag on `DoEffect`.

After `AddDestruct` and the level's db init:

1. For each chosen `Destructible` entry, set `health +4 = 0` (and `damageTaken +0xc` if the
   level checks it; `startHealth +8` can stay or be set to 0 if the level should reset to
   destroyed).
2. Put the hierarchy node in the same visual state the effect would leave: use
   `hierSetSwitch(node, 1)` / switch children for switch-based objects, or set the node's
   animation handle with `animationSetToFrame` (`0x1bdf90`) to the broken/final frame, or
   clear its `drawMe`/visibility. For staged opcode-31 nodes, set each stage's byte/damage and
   the node's stage byte `+8` so it reads as broken (and so later `GenericTakeHit` does not
   re-run a stage).
3. Reproduce only the non-noisy bookkeeping that the id's `DoEffect` branch would set:
   level-block flags/counters (`game + 0x1a8000 + 0x2940..0x2b20`), unlock/noise flags,
   switch nodes, and any interactive-chain state. Do not call the sound/particle/debris
   entries.
4. Do this after the database is parsed and `AddDestruct` has run (so the interactive table is
   complete) and before the first rendered/updated frame, so the intact object is never shown.
   If `ResetDestructs`/`InitForReplay` runs after this point, apply the overrides after it.
5. Guard future hits: a zero-health entry is still registered in `Interactives`. A later
   `TakeHit`/`GenericTakeHit` could run `DoEffect` again. Keep a pre-destroyed/ignore-hit flag
   in the port or make the relevant `TakeHit` path no-op for those entries (or remove/disable
   their interactive entries), otherwise a car bumping the already-destroyed object can still
   produce debris/sound/points.

## 4. First case: PRISON SHIP already docked at the prison

Level 3 (`PRISON`, `TheGame::level == 3`) has a `Prison` object at `game + 0x162ee0`
(record `decomp/src/records/Prison.h`, routines in `decomp/src/prison.cpp`). Its "boat" that
moves during the opening is the island/ship hierarchy node (`islandNode`, node id 10200; a
`hiertranslate` whose height is float `+0x14`). Level 15 (`PRISON SHIP`, `prisonShip.cpp`) is a
separate level that only animates bow waves and rocks its ship node (`prisonShipUpdate`
`0x159aa0`, `skyRocking` from `prisonShipParseNode` `0x159950`); docking belongs to level 3.

The Prison level state is `Prison::state` (`+0xf8`, 0..5, jump table `0x4e77b0`):

| State | Meaning | Routine called by `Prison::prisonUpdate` (`0x1580b8`) |
|---|---|---|
| 0 | inner doors closed | `prisonUpdateInnerDoorsClosed` (`0x158228`), then `prisonUpdateBowWaves` (`0x157fc0`) |
| 1 | drawbridge closed; island lowering | `prisonUpdateDrawBridgeClosed` (`0x158438`) |
| 2 | drawbridge open; island lowering to dock | `prisonUpdateDrawBridgeOpen` (`0x158688`) |
| 3 | gates open, bridge up; ship docked | `prisonUpdateGatesOpenBridgeUp` (`0x1588c8`); when done, clears `game + 0x19e0c0` and calls `Pickups::hidePickupsOutsideOfBoat(..., true)` |
| 4 | gates open, bridge moving down | `prisonUpdateGatesOpenBridgeMovingDown` (`0x158908`) |
| 5 | gates open, bridge down | `prisonUpdateGatesOpenBridgeDown` (`0x1589f8`) |

Setup: `prisonInitBefore` (`0x157a60`) clears state to 0, all handles and `innerDoorClock`, and
sets `islandSpeed = 4/3`; `prisonAddNode` (`0x157e80`) records `islandNode`, `dockSwitchNode`
(node 10208), `aiCarsSwitchNode` (10213), `doorSwitchNodeA/B` (10215/10216) and switches the
latter four off; `prisonInitAfter` (`0x157c58`) gets animation handles of model `0x1450`
(+0x14 anim 1, +0x20..+0x5c anims 3..8, +0x68 anim 9, +0x74 anim 10, +0x80..+0xbc anims
11..16, +0xc8 anim 20), puts the bridges, ramp and inner-door handles on frame 1, runs
`Prison::InitForReplay` (`0x157b00`: bow-wave particles, clearing state/handles), sets up
`ElectrocutionPeds`, shows pickups (`hidePickupsOutsideOfBoat(..., false)`) and initialises
the prison sound.

`prisonUpdateDrawBridgeOpen` (`state 2`) is the docking branch: when the island height
(`islandNode + 0x14`) is `<= 0` it writes 0, sets `state = 3`, calls
`HealthStands::prisonShipHasDocked` (`0x1375e8`, which sets
`normalLevelOrPrisonShipDocked = 1` so the health stands update), starts animations
`+0x2c`, `+0x38`, `+0x44`, turns on switch node `+4` (`dockSwitchNode`), calls
`prisonUpdateTransitionPoints` (`0x158a00`), handles AI car slots 4+ (`SetAICar`
`0x131360` when exactly 4 cars are in play, else `vehicleEnable(car, 2)`), turns on switch
node `+8` (`aiCarsSwitchNode`), and pauses the gate animations `+0x50`/`+0x5c` once the side
gates' animation (`+0x20`) has stopped.

To begin with the boat already docked, skip states 0..2:

1. Let the level load and run `prisonInitBefore`/`prisonAddNode`/`prisonInitAfter` normally
   (handles, nodes, bow waves, db entries must exist).
2. Put the island down: set float `+0x14` of `islandNode` to 0, and `Prison::islandSpeed`
   (`+0xfc`) to 0 so `prisonUpdateIslandTrans` (`0x158578`) does not move it.
3. Set `Prison::state` (`+0xf8`) to 3 for docked/bridge up, or 5 for docked with the bridge
   fully down (state 4 is only the transition). Set the animations to their docked end poses
   (`+0x20` side gates, `+0x2c` guard gate, `+0x38`/`+0x44` docked anims, `+0x50`/`+0x5c`
   gates, `+0x68`/`+0x74` bridges, `+0xc8` ramp) with `animationSetToFrame` or by setting the
   handle's frame/time to the final pose, instead of starting them.
4. Reproduce the switch/bookkeeping side of `prisonUpdateDrawBridgeOpen`: switch
   `dockSwitchNode` (`+0x4`) and `aiCarsSwitchNode` (`+0x8`) on with `hierSetSwitch`; enable
   the AI cars the same way (set car slots 4+ with `SetAICar` if `aiCarCount == 4`, otherwise
   `vehicleEnable(car, 2)` for slots 4..count); call `HealthStands::prisonShipHasDocked`
   (`0x1375e8`); for state 3+ call `Pickups::hidePickupsOutsideOfBoat(game + 0x19be40, true)`
   and clear `HealthStands::healthStandCount` (`game + 0x19e0c0 + 0x60c0`) as state 3 does;
   call `prisonUpdateTransitionPoints` (`0x158a00`) once with the final state so path records
   and nodes match the docked layout. For state 5, also apply state 4's switch to state 5
   (`prisonUpdateGatesOpenBridgeMovingDown` starts the bridges/ramp and sets state 5; setting
   the final animation poses and state 5 directly is enough).
5. If first-room doors are considered already open, switch `doorSwitchNodeA/B` (`+0xc`/`+0x10`)
   on as `prisonUpdateDrawBridgeClosed` would after the door animation stops.

With state 3 or 5 set and the island at 0, `Prison::prisonUpdate` (`0x1580b8`) runs the
docked state's sound/gate/ramp update, `prisonUpdateCraneDestruct` (`0x159128`),
`ElectrocutionPeds::update` (`0x1592f0`) and `CarUnlock::update` (`0x125530`) normally, with
no opening sequence, particle burst or message from the docking transition.

### Uncertainties

- The exact end frames/time values of the prison animation handles are asset data and not
  named in the decomp; capture them from a save/state after normal docking or from the
  animation handle's length and set them with `animationSetToFrame`.
- `prisonUpdateDrawBridgeOpen`'s AI-car branch depends on `game + 0x1ae650` and
  `TheGame::aiCarCount` (`game + 0x1b3dc0`); reproduce that condition exactly for the mode
  being played.
- The review's phrase "PRISON SHIP" can mean level 15's arena (`prisonShip.cpp`) or the ship in
  level 3 PRISON; level 15 has no docking state in the decomp, so this document treats level 3's
  island/dock state as the case. If level 15 is meant, its only state is the rocking node and
  the two bow-wave particles created by `prisonShipInitAfter` (`0x159970`).
