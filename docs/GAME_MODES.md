# Retail game modes (research for online play)

Read from `decomp/src` and `SCUS_971.01` on 2 Jan 2027. No game was run. Addresses are the USA
executable (`SCUS_971.01`, mapped at `0x00100000`). Field names come from `decomp/src/records/*.h`.

Offsets: `shellHi = shell + 0x18000`; `TheGame *game = sdata->game`. The shell's play kind is
`ShellInfo::gameMode` at `shellHi+0x235c` (`shell+0x1a35c`), copied by `Shell::InitRTState`
(`0x15f618`) to `TheGame::gameMode` at `game+0x1ae650`. Player count is `shellHi+0x2360`
(`shell+0x1a360`), copied to `game+0x1b3db8`.

## 1. Menu and play-kind numbers

The main menu (screen 2, `uiTitle_Main` `0x1900f8`) opens the multiplayer menu with
`uiGameModes_MP` (`0x195408`). Its choice word is `shellHi+0x1bec` (screen 2's `menuChoice`;
`menuChoice[]` is at `shellHi+0x1be4`). Only choices 2, 3 and 4 are valid; Up/Down wraps in
2..4 and calls `hierSetSwitch` on the selected entry's switch (`shell+0xa0+choice*4`).

The one-player menu `uiGameModes_1P` (`0x195140`) uses `shellHi+0x1be8` (screen 1) with the same
choices 2..4. `printGameDescription` (`0x19c940`) prints the text for play kinds 1..7 from the
table at `0x4ec640`; play kind 5 prints nothing.

| Play kind (`shellHi+0x235c`) | Menu | Name (description string) | Players | Notes |
|---:|---|---|---:|---|
| 0 | — | attract / demo | 1 (demo) | `TheGame::Update` tail-calls `gameAttractModeUpdate`; HUD prints `DEMO`. |
| 1 | 1P choice 2 | Story | 1 | `printGameDescription` text at `0x4ec468`: "CHOOSE A CAR AND ADVANCE THROUGH THE ARENAS TO UNLOCK THE STORY." |
| 2 | 1P choice 3 | Challenge | 1 | text at `0x4ec4b0`: "CHOOSE A CAR AND ARENA, THEN CHALLENGE AI OPPONENTS TO A FIGHT TO THE FINISH." |
| 3 | 1P choice 4 | Endurance | 1 | text at `0x4ec500`: "FIGHT AN ENDLESS SERIES OF OPPONENTS USING A SINGLE CAR." + high score (`printHighScore` `0x19cb20`). |
| 4 | MP choice 3 | 2P CO-OP | 2 | text at `0x4ec5b8`: "TWO PLAYERS FIGHT AS A TEAM." `uiGameModes_MP`: `numPlayers=2`, `gameMode=4`, `nextScreen=3` (car select), `nextMovie=0x45`. |
| 5 | — | (no text; one-view kind) | — | Not reachable from a retail menu. `EvaluateGameStatus` does nothing for it; `printGameDescription` prints nothing. Used as a temporary one-view play kind by our own online hooks (`runtime/tmb_net_hooks.cpp`). |
| 6 | MP choice 2 | Deathmatch | 2, 3 or 4 | text at `0x4ec560`: "TWO TO FOUR PLAYERS CHOOSE CARS AND AN ARENA, THEN BATTLE EACH OTHER TO THE FINISH." `uiGameModes_MP`: `gameMode=6`, `nextScreen=0x16` (deathmatch options). |
| 7 | MP choice 4 | Last Man Standing | 2 | text at `0x4ec5d8`: "TWO PLAYERS CHOOSE AN ARENA AND IDENTICAL LISTS OF CARS. THE FIRST PLAYER TO RUN OUT OF CARS LOSES." `uiGameModes_MP`: `numPlayers=2`, `gameMode=7`, `nextScreen=5` (level select), `nextMovie=0x45`, `firstLSMovieHasPlayed=0`, `currentLevel=0`. |
| 8 | — | internal 4-player no-AI kind | 4 | `SelectAICars`: type 8 sets `numPlayers=4` and `numAiCars=0`. `InitPlayerLives`: first player 1 life. No `EvaluateGameStatus` case. |
| 9 | — | front end / menus | 0 | Set by `main` (`0x15e5f8`) in the front-end loop. `Shell::getVramAddr` (`0x162d00`) returns `0x82a00` for mode 9, `0x69840` otherwise. |

`uiGameModes_MP` sets `whichModeDescription`: choice 2 -> 6, choice 3 -> 4, choice 4 -> 7.
`uiTitle_Main` choice 3 (MULTIPLAYER) sets `numPlayers=2`, `gameMode=4`, screen 2 choice 2,
`whichModeDescription=6`; this is only the entry state before `uiGameModes_MP` changes it.
`uiGameModes_MP` choice 3 (2P CO-OP) sets `numPlayers=2` explicitly; for Deathmatch the options
screen sets the player count; for Last Man Standing `uiGameModes_MP` sets `numPlayers=2`.

The retail multiplayer menu therefore has **three modes**:

- menu choice 2 -> play kind **6**, Deathmatch (2-4 players; 3/4-player options and teams);
- menu choice 3 -> play kind **4**, 2P CO-OP (2 players against AI);
- menu choice 4 -> play kind **7**, Last Man Standing (2 players, identical car list).

The rest of this file gives each mode's rules and data, then the places that assume four local
players, then the online authority split.

## 2. Shared shell flow

- `Shell::SelectAICars` (`0x15ea48`): selects cars and AI cars by play kind before loading.
  - kind 0: no players, 4 AI opponents;
  - kinds 1 and 4: level's AI count `aiCountByLevel[level]` (`shellHi+0x19ddc+level*4`);
    kind 4 subtracts one AI (`aiCountByLevel - 1`) except level `0x0e` (one AI, `0x1e0`) and
    level `0x14` (one AI: `aiCar[0]=0x220`, `aiCar[1]=0x200`), then `RandomlySelectAI`
    (`0x15ebc0`);
  - kind 2: one AI; kind 3: 8 AI (later re-selected by endurance);
  - kind 6: `numAiCars=0`, no opponents;
  - kind 7: `numPlayers=2`, both `playerCar[0]` and `playerCar[1]` set from `aiCar[0]`
    (`shellHi+0x1db4`), `numAiCars=0`;
  - kind 8: `numPlayers=4`, `numAiCars=0`.
  If a level was selected on the command line, `numAiCars=0` for every kind except 4.
- `Shell::InitPlayers` (`0x15eeb0`): copies `shellHi+0x2360` to `game+0x1b3db8`,
  calls `TheGame::initTypeOfVehicles`, binds each player's car with
  `TheGame::setPlayerCar(game, i, playerCar[i], occurrence, i)` (resetting the player's camera
  `game+0x14c0d0+i*4` in mode 6), binds AI cars with `TheGame::setAICar`, then
  `TheGame::InitializeFodderCars` (`0x131600`).
- `Shell::InitPlayerLives` (`0x160eb0`) sets `ShellInfo::playerLives[4]` at `shellHi+0x2370`
  by play kind (table at `0x4e7c20`):
  - kind 1 and 2: first player 3 (`kThree1`/`kThree2`);
  - kind 3 and 8: first player 1;
  - kind 4: `playerLives[0]=1`, `[1]=1`, `[2]=3` (the shared co-op count is `[2]` at
    `shellHi+0x2378`);
  - kind 5: `[0]=[1]=3`;
  - kind 6: all four = 1;
  - kind 7: `[0]=[1]=lastManStandingRounds` (`shellHi+0x238c`);
  - kind 0 and above 8: nothing.
  If `numPlayers >= 3` and `fourPlayerDmMode` (`shellHi+0x230c`) is 1, all four words are set
  from `livesPerTeam` (`shellHi+0x2314`) and `losingTeam` (`shellHi+0x2350`) is -1.
- `Shell::InitRTState` (`0x15f618`) copies level, game mode and player count into the game;
  `TheGame::InitBeforeDbLoad` (`0x12eaa8`) builds views and HUDs; `gameInitFirstFrame`
  (`0x130578`) shows the first-frame message: play kinds 1, 2 and 4 call
  `AddMessage(game, 0x30, 0, 0, 0)` and (outside level 20) `AddMessage(..., game+0x1b3dd0+15, 1, 0, 0)`.
- `Shell::EvaluateGameStatus` (`0x15f680`) is called with the reason returned by `rtMain`
  (see `rt.cpp`, `0x15b450`). It dispatches by play kind:
  0 -> stop sounds/return; 1 -> `EvaluateOnePlayerStoryStatus` (`0x15feb0`);
  2 -> `EvaluateOnePlayerChallengeStatus` (`0x160100`); 3 -> `EvaluateEnduranceStatus`
  (`0x15f860`); 4 -> `EvaluateTwoPlayerCoopStatus` (`0x160248`); 5 -> nothing;
  6 -> `Evaluate34PlayerBattleStatus` (`0x160a18`) when `playerCount >= 3`, else
  `EvaluateMultiPlayerBattleStatus` (`0x160610`); 7 -> `EvaluateMultiPlayerLastManStatus`
  (`0x15fb20`); 8 and above -> nothing.
  Reasons 2 and 6 show dialogs 0 and 0x10 directly; reason 3 is used by evaluators to clear
  `gameRunning`/`stayInGame`. Common reasons: 1 = a player vehicle's `+0x478` death sequence
  finished (`gameCheckPlayerHealth` `0x133360`); 0 = no active AI / win; 5 = endurance wave
  trigger (`gameUpdateAIFlags` `0x132498`, only kind 3); 2/6 = pause/unplug.
- Shell stats: `ResetMultiPlayerGameStats` (`0x160fe0`) clears four `playerScore[4]` words
  (`shellHi+0x2330`), four `playerDeaths[4]` words (`shellHi+0x2340`), and sets
  `losingTeam = -1`. `ResetShellStats` (`0x161028`) clears `lastManRounds[2]`
  (`shellHi+0x1e40`), `enduranceAiIndex/Kills` (`shellHi+0x1e34/0x1e38`) and
  `lastManStandingRounds` (`shellHi+0x238c`).

## 3. Single-player modes (not retail multiplayer menu, for reference)

- **Story (1)** and **Challenge (2)** use the first player's own `playerLives[0]`. On a life
  loss (`how=1`) the evaluator decrements it, resets the camera, and restarts the car with
  `Player::init` while lives remain; at 0 it shows dialog 1 (`lostLevelOverlay`, `0x166590`).
  Win paths show dialogs 2 (`wonLevelOverlay`, `0x167278`) / 3 (`wonStoryOverlay`, `0x1660d8`)
  (challenge: dialog 4, `wonChallengeLevelOverlay`, `0x167418`). No scores or teams.
- **Endurance (3)** uses one life (`playerLives[0]=1`). `EvaluateEnduranceStatus`
  (`0x15f860`): `how=1` takes the life and shows dialog 0x0c (`lostEnduranceOverlay`,
  `0x166ea8`); `how=5` (an opponent killed / no active AI) increments
  `enduranceAiIndex` (`shellHi+0x1e34`, wraps 0 from 8, selects the next car in
  `aiCar[0..7]` at `shellHi+0x19db4`) and `enduranceKills` (`shellHi+0x1e38`, capped at
  0xffff), rolls the unlock messages at 10/15 kills and calls `TheGame::setAICar`.
  `wonEnduranceOverlay` (`0x167130`) and the HUD `KILLS:%d` line are mode 3 only.
  `HealthStands::InitAfterDbLoad` (`0x137378`) makes every health stand spent and inert in
  mode 3.

## 4. Play kind 4: 2P CO-OP

**Setup.** `uiGameModes_MP` choice 3: `numPlayers=2`, `gameMode=4`, then car select
(`uiCarSel` `0x1963b0`, two players), level select (`uiLvlSel` `0x1976b0`), no AI selection
screen. `SelectAICars` picks `aiCountByLevel[level]-1` AI cars (boss levels 0x0e and 0x14
have one AI); `InitializeFodderCars` (`0x131600`) forces traffic count 0 in mode 4. The game
is two players against AI.

**Lives (shared).** `InitPlayerLives` sets the shared count `playerLives[2]` (`shellHi+0x2378`)
to 3. `EvaluateTwoPlayerCoopStatus` (`0x160248`):
- `how=1`: for each of the two player vehicles (`viewVehicle[0/1]` at `game+0x1b3dd4/8`,
  health `+0x3f4 <= 0`), a dead player costs one shared life (`shellHi+0x2378--`), its camera
  is reset if in POV 6. With lives left, that player is restarted (`Player::init`) and
  `gameRunning=1` (`shellHi+0x2380`); with no lives left, both cameras are reset
  (`setCameraPOV(...,i,2)`), `playerLives[0]` or `[1]` is cleared and dialog 1
  (`lostLevelOverlay`) is shown. On level 20 a loss counts only while
  `game+0x1a8000+0x343c > 0`.
- `how=0` (won): dialog 2 (`wonLevelOverlay`) unless level 20, otherwise the level-dependent
  end table at `0x4e7bc0`; with `storyBeaten` (`game+0x1a308`) set it sets `backFromGame=1`
  and clears `gameRunning`/`stayInGame`.
- `how=3`: clears `gameRunning` and `stayInGame`.

**Scores, teams, points.** None. There is no per-player score, kill table or team assignment.
The only outcome is shared lives remaining and win/lose.

**Mode-4 code changes that affect the level.**
- no traffic cars (`InitializeFodderCars`, mode 4 sets `fodderCount=0`);
- one fewer AI than the level's AI count (except boss levels);
- `Pickups::InitPickupsAfter` (`0x153e98`) scales every pickup min/max regeneration time by
  0.75;
- unlockable pickups (kinds 10..16) are only created in play kinds 1 and 4
  (`Pickups::CreatePickup` `0x1553e0`);
- destructibles on level 20 (`0x14`) and the final boss use the extra mode 1/4 handling
  (`Destructible::GenericTakeHit` `0x125028`; `Destructible::DoEffect` `0x121dc0` also
  treats modes 1/4 specially);
- AI cars have 1.75x max health in mode 4 (`Vehicle::aiInit` `0x1000c0`; kind `0x220` gets
  100); tanker blast range is 425 instead of 450 (`Vehicle::tankerTakeHit` `0x1adf68`);
  the level-20 boss ricochet bomb gets +2 damage (`Weapon::InitWeapon` `0x1b77d0`);
  `Vehicle::vehicleRestoreHealth` (`0x1ae0c8`) / `vehicleResetStrength` (`0x1aee40`)
  use different shield strengths for the `0x1e0` vehicle in mode 4;
- point lights are not activated: `TheGame::InitAfterDbLoad` (`0x12f258`) calls
  `plightActivate()` only when `playerCount < 3` **and** `gameMode != 4`;
- `TheGame::CleanUpVehicles` (`0x12fca8`) cleans mode-4 cars also while the shared co-op
  count (`shellHi+0x2378` when `gameMode==4`, else `playerLives[0]`) is above 0.

**HUD and views.** Two players: two views (`InitBeforeDbLoad` `0x12eaa8` creates the 2-player
pair; `gameReestablishViews` `0x135580` keeps two). Two-player HUD layout (`Hud::Update`
`0x13d908` takes the `<3 players` branch, `Hud::BuildRadarStuff` `0x13eb40`). The lives dial
reads the shared `shellHi+0x2378`; the second (`enemiesLeft`) dial reads
`TheGame::aliveAiCount` (`game+0x1b3dd0`), not the player count. `Hud::updateCounters` (`0x13b880`) special-cases `gameMode==4` for the shared count.
Spectre lock-on warning is active in modes 1, 2 and 4 (`Hud::updateHUDPosition` `0x13cc90`).

## 5. Play kind 6: Deathmatch

**Menu and options.** `uiMP_DeathMatch_Options` (`0x195678`) is the options screen; it uses
`whichDeathMatchmodeFocus` and the shell switches, warns if no multitap (`inputIsMtapConnected`,
warning 5), and writes:
- focus 0: `numPlayers=2`, `twoPlayerBestOf` (`shellHi+0x2398`) = best-of value 3, 5 or 7;
- focus 1: `numPlayers=2`, `twoPlayerBestOf = 0` (continuous play);
- focus 2: 3 players, `fourPlayerDmMode` (`shellHi+0x230c`) = 0 (kills), `killsToWin`
  (`shellHi+0x2310`) = chosen 3P kills, `numPlayers=3`;
- focus 3: 3 players, `fourPlayerDmMode = 1` (lives/teams), `livesPerTeam`
  (`shellHi+0x2314`) = chosen 3P lives - 1, `numPlayers=3`;
- focus 4: 4 players, `fourPlayerDmMode = 0`, `killsToWin` = chosen 4P kills, `numPlayers=4`;
- focus 5: 4 players, `fourPlayerDmMode = 1`, `livesPerTeam` = chosen 4P lives - 1,
  `numPlayers=4`.
Values step 3..7 for best-of, 1..7 for the others, wrapping. `killsToWin` defaults to 3,
`livesPerTeam` to 3 in the `Shell` constructor (`0x15f270`); `resetMultiPlayerGameStats`,
`initUINonPersistantGlobalVars` (`0x19c240`) and `uiMP_DeathMatch_Options` keep the
`livesPerTeam` convention "stored = chosen - 1" (`livesPerTeamNum_* = +0x2314 + 1`).
`nextChooserRule` (`shellHi+0x239c`) is the next-level chooser rule: 0 survivor, 1 random
other than survivor, 2 random, 3 rotate.

For 3/4 players with teams, `ui4P_DM_Choose_Teams` (`0x195d58`) lets each player flip
`teamName0..3` between 0 and 1. It refuses all-one-team (sum of team names 0 or player count),
warns if a pad is missing, and writes `ShellInfo::playerTeam[0..3]` at `shellHi+0x2320`
(3 players: `teamName3` is 2 and unused). `uiCarSel`/`uiLvlSel`/`uiAiSel` are skipped or used
as for normal modes; `SelectAICars` sets `numAiCars=0` for mode 6.

**Scoring and death records.** Per-car fields in `Vehicle` (record at `game + 0x2d00*i`):
`kills` byte `+0x2108`, `deaths` byte `+0x2109`, damage halfword `+0x210a`, `ownerId`/team
`+0x20b0`. In `Vehicle::vehicleTakeHit` (`0x1ad208`):
- when health falls to 0, `vehicleBlowUpCar` runs; if the attacker is a vehicle with a
  different `ownerId` (+0x20b0), `attacker.kills++` and `AddMessage(...,0xe7,1,view,0)`;
  same-owner hits do not score;
- `deaths++` and the model/shadow are hidden (`model+0xc=1`, `Shadow2ndOnOff(this,0)`);
- in mode 6 with `numPlayers >= 3` (checked as a word at `shellHi+0x2350+0x10` =
  `shellHi+0x2360`), a car that dies with `kills > 0` loses one kill
  (`vehicleTakeHit` `0x1ad208` and the pending-blow-up path in `Vehicle::vehicleUpdate`
  `0x1a83a8`), with message `0xe7`; `deaths` still increments.
Team kills and friendly fire: `vehicleTakeHit` checks `ownerId`; with teams, different team
scores a kill; same-team hits in mode 6 with 3+ players apply the kill loss/message path.

**2 players (`EvaluateMultiPlayerBattleStatus` `0x160610`).** `ShellInfo::playerScore[4]`
(`shellHi+0x2330`, wins) and `playerDeaths[4]` (`shellHi+0x2340`, losses) are the round
record. On `how=1`:
- saves scores and deaths of the `numPlayers` entries to the stack, then for each player
  (loop over `numPlayers`):
  - dead (vehicle health <= 0): if lives (`playerLives[i]`, `shellHi+0x2370+i*4`, 1 by
    default) > 0: decrement lives, increment `playerDeaths[i]`; reset the camera if POV 6;
  - alive (health > 0): increment `playerScore[i]`; note the sole survivor; reset its
    camera if POV 6;
- if exactly one survivor: wins needed from `twoPlayerBestOf` (`shellHi+0x2398`):
  3 -> 2 wins, 5 -> 3 wins, 7 -> 4 wins, other -> 9999. If neither player reached wins
  needed, choose who picks the next level by `nextChooserRule` (`shellHi+0x239c`: 0 =
  survivor, 1 = random player other than survivor, 2 = random, 3 = `(roundWinner+1) %
  numPlayers`), store it in `roundWinner` (`shellHi+0x23a4`), and show dialog 7
  (`twoPBattleEnd` `0x164eb8`, "PLAYER %d SELECT NEXT GAME"); if either reached wins needed,
  show dialog 5 (`finishedBestOfBattleLevel` `0x163bc0`, the series end table);
- no survivor (all dead): restore scores and deaths from the stack and show dialog 6
  (`allDeadMultPlayBattleLevel` `0x163f18`, "TIE BATTLE");
- `how=3`: clear `gameRunning` and `stayInGame`.

End screens:
- `finishedBestOfBattleLevel` (`0x163bc0`): winner is player whose `playerScore` is higher
  (player 1 if player 0's wins are below player 1's), title `%s WINS SERIES!!!`, table
  `PLAYER / WINS / LOSSES` for each `numPlayers` row; selection 0 goes back to dialog 7
  (`overlay=7`) and resets multi-player stats; selection 1 clears `gameRunning`/`stayInGame`;
- `allDeadMultPlayBattleLevel` (`0x163f18`): "TIE BATTLE", REPLAY restarts players (and game
  on non-level-3), QUIT clears `gameRunning`/`stayInGame`;
- `twoPBattleEnd` (`0x164eb8`): title "FINISHED BATTLE %d of %d" when `twoPlayerBestOf != 0`
  and at least one round was played, else "CONTINUOUS PLAY"; same WINS/LOSSES table;
  selection 0 replays (or restarts game), selection 1 opens dialog 8
  (`selectNextMultPlayBattleLevel` `0x1652b8`, the winner in `roundWinner` picks the next
  arena), selection 2 quits;
- `selectNextMultPlayBattleLevel` (`0x1652b8`): 19 arena entries plus back; locked levels
  from `levelLocked` (`shell+0x1a1cc+level*4`); winner's pad selects; back returns to dialog
  7; confirm sets level, calls `InitPlayers`, `TheGame::InitForReplay`,
  `InitPlayerLives`, `stayInGame=1`, `gameRunning=0`.

**3/4 players (`Evaluate34PlayerBattleStatus` `0x160a18`).**
- *Free-for-all kills* (`fourPlayerDmMode == 0`): on `how=1` or `how=4`, loop the
  `numPlayers` players; a player whose `Vehicle::kills` (`+0x2108`) is below
  `killsToWin` (`shellHi+0x2310`) is remembered as not finished. If nobody reached the
  limit, `how=1` restarts every dead player with `Player::init` (sets `gameRunning=1`, resets
  camera if POV 6). If any player reached the limit (or `how=4`), show dialog 9
  (`display34PlayResults` `0x1647b8`).
- *Teams / lives* (`fourPlayerDmMode != 0`): team is `playerTeam[i]` (`shellHi+0x2320+i*4`),
  two teams 0/1. For each dead player whose team is not already out: decrement that player's
  `playerLives[i]`; if it goes below 0, store its team in `losingTeam` (`shellHi+0x2350`).
  Every other living teammate loses one life and is healed to full with
  `Vehicle::restoreHealth(1.0f)` (`0x1ae0c8`). After the loop: if any team went out, reset
  every player camera in POV 6 and show dialog 0x0a (`display34TeamResults` `0x164078`);
  otherwise restart dead players as above. `how=3` clears `gameRunning` and `stayInGame`.
- *Results tables*:
  - `display34PlayResults` (`0x1647b8`): rows `"%d-%s"` (player number and car name), rank,
    kills, hit points (damage halfword `+0x210a`), deaths; ranks from `rank34Players`
    (`0x164ba8`): per player score = `(damage/totalDamage + kills/totalKills +
    (1-deaths/totalDeaths)*10)/3` (a term is 0 when its total is 0); order by most kills
    first, ties by higher score. Menu: selection 0 restarts (`InitPlayers`,
    `InitPlayerLives`, `gameRunning=1`, `stayInGame=0`, clear kills/deaths/hit points);
    selection 1 goes to dialog 0x0b (`selectNext34PlayLevel` `0x165ae8`); selection 2 quits.
  - `display34TeamResults` (`0x164078`): sums each player's kills `+0x2108`, deaths
    `+0x2109`, hit points `+0x210a` into its team (`playerTeam[i]`); kills and deaths are
    capped at `livesPerTeam + 1` (`shellHi+0x2314`). Equal deaths is a tie, then the team
    with more hit points ranks first (`TIE GAME!!!`); otherwise `losingTeam` chooses the
    title: 0 -> `WHITE TEAM WINS!!!`, else `GREEN TEAM WINS!!!`; rows list `White Team` and
    `Green Team` (winner first), rank, kills, hit points, deaths. Menu: 0 restart, 1
    dialog 0x0b (`selectNext34PlayLevel`), 2 quit.
    **Naming check:** `Evaluate34PlayerBattleStatus` stores the *out* team (the team whose
    lives went below 0) in `losingTeam`, while `display34TeamResults` prints "WHITE TEAM
    WINS!!!" for value 0 and puts that team first. Either the two team labels are swapped
    relative to the stored index, or the field is effectively the winner index; verify in a
    running match before relying on the team colour/name mapping.
  - `selectNext34PlayLevel` (`0x165ae8`): 10 arena entries plus back; back returns to dialog
    10 when `fourPlayerDmMode` is set, else dialog 9; exit maps selection to level
    (`0..10 -> 8,10,12,20,16,7,9,11,14,15,13`), calls `InitPlayers`,
    `TheGame::InitForReplay`, `InitPlayerLives`, `stayInGame=1`, `gameRunning=0`.

**Mode 6 level and HUD details.**
- no traffic: `SelectAICars` sets `numAiCars=0`; `InitializeFodderCars` (`0x131600`) forces
  `fodderCount=0` when `gameMode == 4` or (`playerCount >= 3` and no first fodder car).
  Mode 6 has no AI cars, so no fodder kind 2000..2999 is present to seed traffic either.
- 3/4 players: `TheGame::InitBeforeDbLoad` (`0x12eaa8`) creates 4 views
  (`viewCreate(0xa..0xd, 0..3)`) and 4 HUD structs (`game+0x1abe50+0xa00*i`, i 0..3).
  2 players: two views and two HUDs. `gameReestablishViews` (`0x135580`) repeats the same
  1/2/4-view table.
- `Hud::Update` (`0x13d908`): with `<3` players (`game.playerCount`), takes the
  two-player layout: `BuildRadarStuff` (`0x13eb40`) plus the per-screen-display weapon/ammo
  line. With `>=3` players it uses the 4-player layout: `BuildRadarStuff`,
  `Build4PTurboBar` (`0x141338`), `Build4PEnergyBar` (`0x1418a8`),
  `Build4PHealthBar` (`0x1415a0`), `Build4pSeparater` (`0x13e838`, no separator on view 3),
  prints `weaponAmmo[0]` at (0xfa,0x3e), then:
  - `fourPlayerDmMode == 1` (teams): prints `playerLives[viewerPlayer]`
    (`shellHi+0x2370+i*4`) at (0x122,7), green (0x1a,0x8e,0x28) when `playerTeam[i]==0`,
    grey (0x96,0x96,0x96) when `playerTeam[i]==1`;
  - otherwise (kills mode): prints `Vehicle::kills` (`+0x2108`) at (0x122,7).
- `Hud::BuildRadarStuff` (`0x13eb40`): loops every vehicle for radar blips and health bars.
  In team modes (`playerCount >= 3` and `fourPlayerDmMode == 1`) the blip colour is green
  (0x1a,0x8e,0x28) for team 0 (White) and white (0xff) for team 1 (Green); otherwise
  `getIdColor`. `UpdateClosestEnemyInfo` and the under-3-player radar threshold logic run
  only when `numPlayers < 3`. Spectre lock-on warning is off in mode 6 (only modes 1,2,4).
- `Hud::updateCounters` (`0x13b880`): the first dial n reads the viewer's lives: shared
  `shellHi+0x2378` in mode 4, else `playerLives[vehicle.playerIndex]`
  (`shellHi+0x2370+index*4`). The second dial m:
  - modes 5, 6 and 7: counts how many of the `numPlayers` (`shellHi+0x2360`) entries of
    `playerLives[]` (`shellHi+0x2370`) are > 0, subtracts 1 (others with lives left);
  - other modes: `TheGame::aliveAiCount` (`game+0x1b3dd0`);
  - mode 0: m = 1.
  Online mode 6 must not use this loop past four entries; our `updateCountersOverride`
  already replaces the dial with the number of alive non-local cars in an online match.

**Team naming / colours.** `playerTeam[i]` 0 is rendered as "White Team" and radar green
(0x1a,0x8e,0x28); 1 is "Green Team" and radar white. Team 0 gets green blips and green text;
team 1 gets white/grey. This is the retail code's colour choice, not a mistake to fix here.

## 6. Play kind 7: Last Man Standing

**Setup (strictly 2 players).** `uiGameModes_MP` choice 4 sets `numPlayers=2`,
`gameMode=7`, `nextScreen=5` (level select), `nextMovie=0x45`, clears
`firstLSMovieHasPlayed` and `currentLevel`. `uiLvlSel` (`0x1976b0`) uses the
`TwoP_Levels` table (`0x486a58`) for mode 7. `uiCarSel` (`0x1963b0`) selects the cars.
`uiAiSel` (`0x1986a8`) is reused as the alternating car-list picker:
`lastManStanding_whoseChoice` alternates the picking player; each X adds the chosen car to
`chosenAI`/`aiCar[]` (`shellHi+0x1db4`) and logs `AItoChoose`; when all are chosen,
`lastManStandingRounds` (`shellHi+0x238c`) is set to the number of chosen cars, and the
level loads. `Shell::RandomlySelectAI` (`0x15ebc0`) in play kind 7 strikes out any car id
whose unlock flag (`shell+0x1a18c+j`) is set. `SelectAICars` type 7 sets both
`playerCar[0]` and `playerCar[1]` from `aiCar[0]` and `numAiCars=0`.
`LoadLevelResTexture` (`0x1615a8`), `LoadLevelTexture` (`0x161a28`) and `LoadCarsDB`
(`0x162040`) load both rounds' cars from `aiCar[]` (`shellHi+0x19db4`), count
`lastManStandingRounds` (`shellHi+0x238c`).

**Rules (`EvaluateMultiPlayerLastManStatus` `0x15fb20`).**
- State: `lastManRounds[2]` (`shellHi+0x1e40`, `+0x1e44`) = round losses of players 0 and 1;
  `lastManStandingRounds` (`shellHi+0x238c`) = number of rounds/cars to win (also initial
  `playerLives[0..1]`, `shellHi+0x2370/0x2374`); `roundWinner` (`shellHi+0x23a4`) = winner.
- On `how=1` (a player's vehicle died): both player vehicles are `viewVehicle[0/1]`
  (`game+0x1b3dd4/0x1b3dd8`), health `+0x3f4 <= 0`.
  - *Both dead at once:* both `lastManRounds` increment. If either reaches
    `lastManStandingRounds`, set `roundWinner = -1` if both reached (tie) or the one that
    reached, and show dialog 0x0e (`wonLastManStandingLevelOverlay` `0x1661c0`). Otherwise
    a new round starts: `gameRunning=1`, `stayInGame=0`; both players get the next car from
    `aiCar[lastManRounds[i]]` (`shellHi+0x1db4+choice*4`) via `TheGame::setPlayerCar`,
    `playerCar[i]` is updated, and each camera is reset if POV 6.
  - *One dead:* the dead player's `lastManRounds` increments. If still below
    `lastManStandingRounds`: `playerCar[i] = aiCar[rounds]`, `setPlayerCar` puts the next
    car in, `gameRunning=1`, `stayInGame=0`, camera reset if POV 6. If it reached
    `lastManStandingRounds`: `playerLives[i]--` (`shellHi+0x2370+i*4`), camera reset if
    POV 6, `roundWinner` = 1 when player 0 is the dead one, or 0 when player 1 is dead and
    player 0 is alive, or `mathfRand(0,1)` when both are dead; show dialog 0x0e.
- `how=3`: clear `gameRunning` and `stayInGame`. Other reasons do nothing.
- `wonLastManStandingLevelOverlay` (`0x1661c0`): title `PLAYER %d WINS!` (winner +1) or
  `TIE GAME` when negative; winner's pad picks. REPLAY clears `lastManRounds[0..1]`, resets
  `playerCar[0/1]` from `aiCar[0]`, cleans every active player vehicle
  (`Vehicle::vehicleCleanUp`) and calls `TheGame::CleanUpForLastMan` (`0x135838`), saves
  player state, then restarts players (and game on non-level-3); QUIT clears
  `gameRunning`/`stayInGame`.
- `Hud::updateCounters` (`0x13b880`) for mode 7: n = viewer's `playerLives[playerIndex]`;
  m = count of `numPlayers` entries of `playerLives[]` > 0, minus 1 (shows 1 while the
  opponent still has cars). Two-player HUD layout and two views (`Hud::Update`,
  `InitBeforeDbLoad`).

**Level contents.** No AI opponents; no traffic (no AI/fodder cars in `SelectAICars`, and
`InitializeFodderCars` finds no kind 2000..2999 to seed). Ordinary arena pickups and
destructibles remain (mode 7 is not mode 1/4, so unlockable pickups are refused and the
mode-4 pickup/AI changes do not apply). Spectre lock-on warning is off (only modes 1,2,4).
Both players use the same `aiCar[]` list in the same order; each round both start in the
same car model, chosen by the alternating car-list screen.

## 7. What each mode makes or keeps in the level

| Item | 1 Story | 2 Challenge | 3 Endurance | 4 CO-OP | 6 Deathmatch | 7 LMS |
|---|---|---|---|---|---|---|
| AI cars | level count | level count | 8-car cycle (`aiCar[0..7]`), wave via `enduranceAiIndex` | level count - 1 (boss levels 1) | 0 | 0 |
| Traffic/fodder | normal | normal | normal | 0 (`InitializeFodderCars`) | 0 (no AI and/or 0 for 3+ players) | 0 (no AI) |
| Other players | 0 | 0 | 0 | 2 | 2-4 | 2 |
| Views / layout | 1P (2 views: game + rear) | 1P | 1P | 2 views, 2P HUD | 2 views for 2P; 4 views and 4P HUD for 3/4P | 2 views, 2P HUD |
| Lives | `lives[0]=3` | `lives[0]=3` | `lives[0]=1` | shared `lives[2]=3` | 2P: `twoPlayerBestOf` 3/5/7 or 0; 3/4P FFA: `killsToWin`; 3/4P teams: `livesPerTeam` stored -1 | both `lastManStandingRounds`; per-round loss counters |
| Score/points | none | none | kills count `enduranceKills`, high score | none | 2P: `playerScore[]` wins and `playerDeaths[]` losses; 3/4P FFA: `Vehicle::kills` per car; teams: team kills/deaths/hit points | round winner only; total-round wins determine match winner |
| Health stands | normal (charges by difficulty) | normal | spent and inert (`0x137378`) | normal | normal | normal |
| Pickups | normal + unlockables | normal | normal | min/max regen x0.75; unlockables allowed | normal | normal |
| Point lights (`plightActivate`) | on (1 player, mode != 4) | on | on | off (mode 4) | on for 2P; off for 3/4P (`playerCount>=3`) | on (2 players) |
| HUD dials | lives + alive AI | lives + alive AI | lives + alive AI | shared lives + alive AI | 2P: own lives + (others with lives - 1); 3/4P: own lives, second dial = others with lives - 1 | own `playerLives` (cars left) + (others with cars - 1) |
| End overlay | 1 lost / 2 won / 3 story | 1 lost / 4 challenge | 12 lost / 13 won | 1 lost / 2 won (3 story flag on level 20) | 2P: 5 series end, 6 tie, 7 battle end, 8 next arena; 3/4P: 9 FFA results, 10 team results, 11 next arena | 14 LMS end |

Note: `gameMode` is distinct from `TheGame::level` (`game+0x1b3db0`). Some decomp comments say
"game mode" when they mean the level number (`game+0x1b3db0`), for example HealthStands,
prison, elevator and many boss/level switches. The online play-kind checks are the
`game+0x1ae650` / `shellHi+0x235c` checks listed above.

## 8. Places that count split-screen players or assume four

These are the places found where game code indexes player arrays or counts
`numPlayers`/`playerCount` with room for at most four local players. They matter if a
retail multiplayer mode is carried to online play with up to eight cars/players.

| Place | Address | What it does / limit |
|---|---:|---|
| `ShellInfo` record (`decomp/src/records/ShellInfo.h`) | — | `playerCar[4]` `+0x1da4`, `lastManRounds[2]` `+0x1e40`, `playerTeam[4]` `+0x2320`, `playerScore[4]` `+0x2330`, `playerDeaths[4]` `+0x2340`, `playerLives[4]` `+0x2370`, `losingTeam` `+0x2350`, `numPlayers` `+0x2360`. No room for more than 4 player slots; `lastManRounds` only 2. |
| `TheGame` record (`decomp/src/records/TheGame.h`) | — | `vehicles[8]` (car records, 0x2d00 each) but `combos[4]` `+0x140a00`, `huds[4]` `+0x1abe50`, `playerVehicles[4]` `+0x1b28b0`, `viewVehicle[4]` `+0x1b3dd4`, `controls[4]` `+0x1ae658`, `savedPlayers[4]` `+0x1b28ec`; `aiRecords[10]` `+0x142990`, `aiVehicles[10]` `+0x1b28c0`. Only the 8 vehicle records and `vehicleInteractiveId[8]` have room for 8. |
| `Shell::ResetMultiPlayerGameStats` | `0x160fe0` | clears exactly 4 words at `shellHi+0x2330` and 4 at `+0x2340`, sets `losingTeam=-1`. |
| `Shell::InitPlayerLives` | `0x160eb0` | writes `playerLives[4]`; mode 7 two words; 3+ team mode writes all four from `+0x2314`; no >4 path. |
| `Shell::SelectAICars` | `0x15ea48` | type 8 hard-sets 4 players; `numAiCars` / `playerCar` indices assume <=4; `RandomlySelectAI` loops `numPlayers` player cars. |
| `Shell::EvaluateGameStatus` | `0x15f680` | mode 6 chooses the 3/4-player evaluator when `playerCount >=3`, else the 2-player one; modes >=8 no evaluator. |
| `Shell::EvaluateMultiPlayerBattleStatus` | `0x160610` | loops `numPlayers` over `playerScore[4]`, `playerDeaths[4]`, `playerLives[4]`, `viewVehicle[4]` and cameras; saves/restores `numPlayers` score and death words to stack slots sized for the 4 local players. 2P-only logic (`playerScore` 0/1, `winsNeeded`, `roundWinner`). |
| `Shell::Evaluate34PlayerBattleStatus` | `0x160a18` | loops `numPlayers` over `playerLives[4]`, `playerTeam[4]`, `viewVehicle[4]`, cameras; two teams (0/1) only; team-out flags on stack. |
| `Shell::EvaluateMultiPlayerLastManStatus` | `0x15fb20` | hard-coded 2 players: `viewVehicle[0]`/`[1]`, `lastManRounds[2]`, `playerLives[0..1]`, `playerCar[0..1]`, loop `<2`, `roundWinner` 0/1. |
| `Shell::EvaluateTwoPlayerCoopStatus` | `0x160248` | hard-coded 2 players `viewVehicle[0/1]`, shared `playerLives[2]`. |
| `EvaluateOnePlayerStoryStatus` / `Challenge` / `Endurance` evaluators | `0x15feb0`, `0x160100`, `0x15f860` | single-player `viewVehicle[0]` and `playerLives[0]` (plus co-op check in Story/Challenge `gameMode==4`). |
| `Shell::InitPlayers` | `0x15eeb0` | loops `game+0x1b3db8` players: `playerCar[4]`, `setPlayerCar(game, i, car, count, i)` and camera reset `game+0x14c0d0+i*4`; `savedPlayers[4]`. |
| `Hud::updateCounters` | `0x13b880` | modes 5/6/7 count `numPlayers` entries of `playerLives[]` (`shellHi+0x2370`) and subtract 1; mode 4 reads shared `+0x2378` for n; m uses `numPlayers` loop, not the 8 car slots. (Our `updateCountersOverride` replaces this for online mode 6.) |
| `Hud::Update` | `0x13d908` | `<3 players` branch vs 4-player layout; 4-player layout indexes viewer's `playerTeam[4]`/`playerLives[4]`, uses 4-player bars and separator; `Hud` record is 0xa00 bytes, array of 4. |
| `Hud::InitAfterDbLoad` | `0x13d660` | uses `numPlayers !=1` and `gameMode`; HUD counts/offsets are for 4 HUDs (`game+0x1abe50+0xa00*i`); HUD hierarchy parser uses `numPlayers <3` to map player index `player` vs `player-2`. |
| `Hud::ParseHudElements` | `0x13acb0` | player index for HUD elements is `player` or `player-2` when `numPlayers >=3`; radar/weapon CS arrays `hudRadarCS`/`hudWeaponCS` hold 4 slots (plus 4P weapon slot `0x1f43`). |
| `Hud::updateHUDPosition` | `0x13cc90` | loops all `numPlayers` players over HUD records and per-player objects (`game+0x1a8000+0xa00*i`); camera array `game+0x14c0d0+4*i`; view<4 (`viewGetScreenDisplay` `0x1fe510` has layouts 0..16). |
| `Hud::BuildRadarStuff` | `0x13eb40` | team colours only when `game+0x1b3db8>=3` and `fourPlayerDmMode==1`, indexing `playerTeam` (`shell+0x1a320+i*4`) by car index; `UpdateClosestEnemyInfo` and under-3-player radar only when `numPlayers<3`; health-bar/blip loop covers all cars (8 slots). |
| `Hud::BuildHealthBar` | `0x141af0` | per vehicle, no 4-player limit (health / max, colour thresholds; level 20 boss special case). |
| `TheGame::InitBeforeDbLoad` | `0x12eaa8` | view setup by mode: mode 6 with >=3 players creates 4 views (`viewCreate(0xa..0xd, 0..3)`) and 4 HUDs (`game+0x1abe50+0xa00*i`, i 0..3); modes 4/7/6 with <3 players create 2 views; all other modes 1 or 2 views. `Camera` `+0x43e0` view count. |
| `TheGame::gameReestablishViews` | `0x135580` | one view for 1P (plus rear), split screen >=3 players = four views (`10..13` for views `0..3`), else two; no >4 path. |
| `TheGame::InitAfterDbLoad` | `0x12f258` | sets each player's HUD active word `game+0x1abe50+0xa00*i=1` over the players; HUD array is 4. |
| `TheGame::CleanUpVehicles` | `0x12fca8` | loops vehicle states; mode 6 with 3+ players and mode 4 use the shell life counts; not player-array bounded beyond the 8 vehicles. |
| `view.c` accessors | `1fd...`/`1fe...` | "split-screen views: one per player, up to four" (file header); `viewGetScreenDisplay` `0x1fe510` maps layouts 0..16; `viewGetNumViews` `0x1fdb80`. |
| `main` / `TheGame::InitBeforeDbLoad` HUD loop | `0x15e5f8` | `main` initialises `Hud` records for `shellHi+0x2360` players in the 4-element `huds[4]` array. |
| `TheGame::gameInitFirstFrame` | `0x130578` | per-player camera/matrix loops; `game+0x1b3db8` players, 4 HUD/player slots. |
| `Shell::InitPlayers` + `Shell::LoadCarsDB` / `LoadLevelResTexture` / `LoadLevelTexture` | `0x15eeb0`, `0x162040`, `0x1615a8`, `0x161a28` | car loading loops `numPlayers` (`playerCar[4]`) in kinds other than 7; mode 7 loops `lastManStandingRounds` over `aiCar[10]`; `dbsDisableNodeMask` by play kind uses `<3 players` boundary. |

Not limited to four: the vehicle list itself (`TheGame::vehicles[8]`, `vehicleCount`
`game+0x1b3db4`, `vehicleInteractiveId[8]`), `Hud::BuildRadarStuff`'s loop over all
vehicles, `Vehicle::*` per-car functions, and `EvaluateGameStatus`'s vehicle health checks
(`gameCheckPlayerHealth` loops `game+0x1b3db8` players into `playerVehicles[4]`, which
overflows if `playerCount > 4`). Online mode 6/7 with more than 4 human cars therefore needs
either a new per-owner rule layer outside these arrays or widened records; the existing
`runtime/tmb_net_hooks.cpp` already uses its own external car table (`kCarLimit = 8`) and
replaces the HUD counter for online mode 6 instead of changing the shell arrays.

## 9. Online division of decisions and events

Retail has one console; online has one PC per car (and bots on the host). The rules below
follow `net/rules.h` and `reference/online/MATCH.md`: each car belongs to its owner (the
player's PC, or the host for bots), only the owner changes its health and declares it dead;
shots are announced and the victim decides what hit; pickups and world objects belong to the
host. For the retail modes, the same split gives the following authority.

### 9.1 Per-rule authority

| Rule / decision | Who must decide | Why / retail source |
|---|---|---|
| Players in the match, slot/car kinds, car owners | Host | `SelectAICars` (`0x15ea48`), `InitPlayers` (`0x15eeb0`), `game+0x1b3db8`; host sets roster/mode/map before load. |
| Mode selection and options: mode 4/6/7, `twoPlayerBestOf` (`+0x2398`), `nextChooserRule` (`+0x239c`), `fourPlayerDmMode` (`+0x230c`), `killsToWin` (`+0x2310`), `livesPerTeam` (`+0x2314`), `numPlayers`, `playerTeam[4]`, level | Host | `uiMP_DeathMatch_Options` (`0x195678`), `ui4P_DM_Choose_Teams` (`0x195d58`), `uiGameModes_MP` (`0x195408`), `uiLvlSel` (`0x1976b0`); same values must be on every PC before load. |
| Mode 7 car list (`aiCar[]` order and count = `lastManStandingRounds`) and car choice | Host (or the two owners with the host applying) | `uiCarSel` (`0x1963b0`), `uiAiSel` (`0x1986a8`), `SelectAICars` (`0x15ea48`), `RandomlySelectAI` (`0x15ebc0`); both players use the identical list, so the order and count must be the same on all PCs. Car ownership remains with the car's owner. |
| Car movement, inputs, controller bytes, health, weapons/ammo, states (frozen/cloaked/special) | Car owner | `net/rules.h`: each car is owned by its PC (host for bots); `vehicleUpdate` (`0x1a83a8`), `vehicleTakeHit` (`0x1ad208`). |
| A car died / killer / where; its `deaths` and `kills` tally for score | Car owner (victim's PC) reports death with killer and its own tally; shooter's PC reports its fired shots; host never guesses health | `vehicleTakeHit` (`0x1ad208`) increments attacker.kills on the local victim's copy; online the victim owner must report `killed by` + damage rows so every PC can add the same totals; `net/scores.*` (`Tally`, event 36). |
| Ordinary weapon hits (missiles, machine gun, etc.), damage to own car, death | Victim/car owner decides what hit; shooter announces fire/shot-change; specials per MATCH.md section 5 | `Weapons::CreateWeapon` hook, `vehicleTakeHit`; see `net/rules.h`, `reference/online/MATCH.md` sections 5-6. |
| Pickups (present, taken, respawn, contents) | Host | `Pickups::TakeHit`/`UpdatePickups`/`CreatePickup`; `net/rules.h` and MATCH.md section 7. |
| Mode 4 shared lives, respawn-vs-loss dialog, AI wave / level end | Host owns shared life count and wave/AI list; each player owner reports its own death; host announces life spent, respawn or `lostLevelOverlay`, and win when AI cleared | `InitPlayerLives` sets shared `playerLives[2]=3`; `EvaluateTwoPlayerCoopStatus` (`0x160248`) decrements on each dead player; AI cars are host-owned bots (`aiInit` `0x1000c0`, `setAICar`), so host decides their deaths/waves; `aliveAiCount` drives HUD/wave. |
| Mode 6 2P round wins/losses, best-of series, next-level chooser | Host owns `playerScore[2]`, `playerDeaths[2]`, `playerLives[]`, `twoPlayerBestOf`, `roundWinner`; car owners report own deaths; host announces round result, next chooser, series end and arena | `EvaluateMultiPlayerBattleStatus` (`0x160610`), `finishedBestOfBattleLevel` (`0x163bc0`), `twoPBattleEnd` (`0x164eb8`), `selectNextMultPlayBattleLevel` (`0x1652b8`). |
| Mode 6 3/4P free-for-all kill limit and results | Host owns match end check (`killsToWin`); each car owner is authoritative for its `kills`/`deaths`/damage and reports its tally; host sums and announces first to limit | `Evaluate34PlayerBattleStatus` (`0x160a18`) checks `Vehicle::kills` (`+0x2108`) against `shellHi+0x2310`; `vehicleTakeHit` credits kills on the victim's copy, so owner reports are required for a shared scoreboard. `display34PlayResults` (`0x1647b8`), `rank34Players` (`0x164ba8`). |
| Mode 6 3/4P team lives, team-out, team results | Host owns `playerTeam[]`, `playerLives[]`, `losingTeam`; each car owner reports own death; host applies team life losses, team heal, team-out and announces results/next arena | `InitPlayerLives` (`0x160eb0`) sets team lives from `+0x2314`; `Evaluate34PlayerBattleStatus` (`0x160a18`); `display34TeamResults` (`0x164078`), `selectNext34PlayLevel` (`0x165ae8`). |
| Mode 6/7 match end screen, restart/replay/quit, next arena selection | Host (with the chooser's input forwarded: winner pad in 2P `twoPBattleEnd`/next-level, any pad in 3/4P results; host validates and broadcasts) | `displayDialog` (`0x163500`) overlay handlers: `finishedBestOfBattleLevel` `0x163bc0`, `allDeadMultPlayBattleLevel` `0x163f18`, `twoPBattleEnd` `0x164eb8`, `display34PlayResults` `0x1647b8`, `display34TeamResults` `0x164078`, `selectNextMultPlayBattleLevel` `0x1652b8`, `selectNext34PlayLevel` `0x165ae8`. |
| Mode 7 `lastManRounds[2]`, round winner, next car index, match winner | Host owns round-loss counters, `roundWinner`, `lastManStandingRounds` and car index; each car owner reports its own death; host announces round result, next car, tie/winner and match end | `EvaluateMultiPlayerLastManStatus` (`0x15fb20`); `wonLastManStandingLevelOverlay` (`0x1661c0`). |
| Traffic / map objects / relics / breakable objects | Host (bots/map objects); each owner reports own car effects; see `net/rules.h` and `net/relics.*` | `InitializeFodderCars` (`0x131600`), relic/object hooks in `runtime/tmb_net_hooks.cpp`. |
| Own HUD values (local lives, kills, rounds, score) | Each PC computes from replicated events, or host sends its authoritative value for shared counters (team lives, shared co-op lives, LMS rounds) | `Hud::updateCounters` (`0x13b880`), `Hud::Update` (`0x13d908`); mode 6 online override in `runtime/tmb_net_hooks.cpp` already computes others-alive from its own 8-slot table. |

### 9.2 Events the others need

Every match needs the following information in addition to the existing online protocol
(`net/wire.h`, `net/match.h`, `runtime/tmb_net_hooks.cpp`):

1. **Match setup (host -> all, reliable, before level load)**
   - play kind 4/6/7, level, rules/options (`twoPlayerBestOf`, `nextChooserRule`,
     `killsToWin`, `livesPerTeam`, `fourPlayerDmMode`, `numPlayers`, `lastManStandingRounds`),
     teams `playerTeam[0..n-1]`, slot -> car kind and owner, host identity, start time/seed.
   - mode 6 options: whether 2P best-of is 0 (continuous) or 3/5/7; 3/4P mode 0 kills or
     1 teams; kills/lives limits; mode 7 ordered `aiCar[]` list and count.
   - On `InitPlayers`/load and on every replay/restart: the same values or a confirmed
     `replay`/`nextArena` message.

2. **Car state (owner -> all, periodic / newest-only)**
   - position, heading, speed, turning speed, health, max health, vehicle state
     (`+0x580`), `states` bits (special/shield/frozen/invisible/etc.), visible/dead flags,
     chosen weapon/ammo, controller bytes, weapon fire announcements (existing protocol).
   - On death: victim owner sends death event `{car, killer, where, cause}`; existing
     `Match::death`/`vehicleTakeHit` hook; kill tally row/event (event 0x2B/0x36 pattern in
     MATCH.md) so every PC adds the same kill/death/score numbers.

3. **Weapons/specials**
   - fire/announce shot, target, speed, position/angle, weapon kind/level/mode/tag;
     shot-change events (gas can dropped/exploded, homing, remote); owner-side damage
     decisions for its own car; special-damage events (Crazy 8, Darkside ram, Axel special,
     etc. per MATCH.md section 5). Victim's PC reports death; shooter's PC does not need to
     tell other PCs their missiles exploded (existing rule).

4. **Mode 4 CO-OP**
   - owner -> host: own death (player car), own respawn ready, own score/kills if shown (no
     shared score in retail).
   - host -> all: shared lives left (`playerLives[2]`), which player restarts, shared-life
     loss (`dialog 1` at zero), AI wave/bot deaths (`aliveAiCount`), first-frame messages,
     win (`how=0`) / level end (`wonLevelOverlay`/`wonStoryOverlay`), replay/quit.
   - all need the same AI roster and host events for AI movement/damage (bots are
     host-owned in the existing rule system).

5. **Mode 6 Deathmatch**
   - owner -> all: own death event (killer, where), own kill/death/damage tally row;
     shots and pickups through the existing protocol.
   - host -> all: round result (`playerScore`/`playerDeaths` or team life values), team
     life loss/heal, `losingTeam`/team-out, `gameRunning`/`stayInGame` end flags, round
     number, `roundWinner` (chooser), next arena selection, series result / match end,
     replay/quit; `lives`/`killsToWin` values in setup.
   - 2P: round win/loss increments and `twoPlayerBestOf` / `nextChooserRule` decisions; 3/4P:
     FFA kill totals reaching `killsToWin` or team lives going below 0, then results table
     rows and next-arena choice.
   - Each PC needs enough to draw its own HUD (own lives, others alive count, team lives,
     kills) and the results tables; the `Hud::updateCounters` dial must not rely on local
     split-screen `numPlayers` (see section 8).

6. **Mode 7 Last Man Standing**
   - owner -> host: own death event (only two cars).
   - host -> all: round-loss counters / `lastManRounds[2]`, round result (`roundWinner`),
     next car index and car kind per player (`playerCar[0/1]` from `aiCar[]`), respawn
     positions/headings (existing respawn host rule), match winner (`roundWinner` / tie),
     end overlay, replay/quit.
   - both PCs need the identical ordered `aiCar[]` car list (or the host's selection) and
     the per-round car index so both render the same car every round.

7. **Common host events (already in `net/`)**: pickups ask/grant/deny/back/gone, relic
   pickup/drop/take/state, breakable object destroyed, map object state (traffic, blimp,
   helicopter, Ferris wheel, etc.), late join world state, host migration state. If host
   migration is supported for modes 6/7/4, the new host must inherit shared lives/round
   counters/car-list index/score table (currently the `Match` layer keeps these in its own
   state; the retail shell fields must be rebuilt from it).

## 10. Open points / uncertainties

- `display34TeamResults` (`0x164078`) prints `WHITE TEAM WINS!!!` when `losingTeam`
  (`shellHi+0x2350`) is 0 and `GREEN TEAM WINS!!!` otherwise, while
  `Evaluate34PlayerBattleStatus` (`0x160a18`) stores the team whose lives went below 0 in
  that same word. The team label/index relation is internally inconsistent in the decomp
  reading above (or the stored word is the winner); check one 3/4-player team match on
  hardware/emulator before using it for online team names.
- `killsToWin`/`livesPerTeam` defaults: the `Shell` constructor (`0x15f270`) writes
  `+0x2310 = 3` and `+0x2314 = 3` (as `aiCountByLevel` array words), and `ShellInfo.h`
  documents `livesPerTeam` as "livesPerTeamNum minus 1"; the options screen sets
  `livesPerTeam = lives - 1` and `initUINonPersistantGlobalVars` (`0x19c240`) documents
  `livesPerTeamNum + 1`. The exact number of lives per team for the default should be
  checked against a running options screen.
- `timeLimitB` (`+0x2318`) and `timeLimitA` (`+0x231c`) are set to `0xe10` (3600) with
  kills/lives values in `main`/init, but no reader was found in the decomp. If a 3/4-player
  deathmatch timer exists it is not visible in the read routines.
- `Evaluate34PlayerBattleStatus` is called for status 1 or 4; the exact source of status 4
  (`rtReturnToShell` reason 4) was not found in the decomp files read. Status 1 is the
  normal death path (`gameCheckPlayerHealth`). The same check runs in both cases.
- `InitializeFodderCars` (`0x131600`) under 3 players and not mode 4 can place traffic if a
  fodder car (kind 2000..2999) exists; modes 6/7 load no AI cars (`numAiCars=0`) and no
  such vehicles, so traffic is normally empty there. Verify if a custom map packs fodder
  cars anyway.
- `uiTitle_Main` has a compile-time override `kMultiplayerNeedsPad2 = false` in our
  decomp/runtime so MULTIPLAYER opens with one controller for online/LAN; split screen
  checks the other pads itself. This does not change the retail play-kind rules above.
