<div align="center">

<img src="docs/branding/twisted_launcher.png" alt="The Twisted Engine launcher: a tyre in front of a fire" width="85%">

# Twisted Engine

**[Join our Discord](https://discord.gg/565gwZAJtU)** for playtests, help and news.

**_Twisted Metal: Black_ as a real PC game: single player, split screen and, in the making, online for up to eight players, in one package.**

A fork of [TMB_Recomp](https://github.com/TheBozos/TMB_Recomp) by **The Bozos**, on their [BozoEngine](https://github.com/TheBozos/BozoEngine).

![Platform](https://img.shields.io/badge/platform-Windows%20%7C%20Linux-d9662a)
![Status](https://img.shields.io/badge/status-in%20development-d9662a)
![Licence](https://img.shields.io/badge/licence-MIT-d9662a)

</div>

> [!IMPORTANT]
> **No game files are here, and none will be.** You need your own copy of the game: the USA release, PS2 ID `SCUS-97101`. The launcher builds
> the game on your PC from your own disc.

> [!NOTE]
> **There is no Twisted Engine download yet.** Online does not work yet either. If you want to play single player or split screen today, use
> [The Bozos' releases](https://github.com/TheBozos/TMB_Recomp/releases): that is the port everything here stands on.

## What this is

The Bozos turned *Twisted Metal: Black* into a native PC program: the game's code as C++, with PC graphics, sound, input and movies, and no PS2
emulator. Single player, story and split screen come from their work.

Twisted Engine adds what the PS2 had on a second disc: online. It should play the way *Twisted Metal: Black Online* did, with the balance, rules and
maps people remember, and with eight real players.

## What we are adding

✅ in the code &nbsp;·&nbsp; 🔧 being worked on &nbsp;·&nbsp; 📋 planned

| | |
|---|:---:|
| **Launcher** with its own look and your player name | ✅ |
| **MULTIPLAYER menu**: ONLINE, LAN and SPLIT SCREEN, opens with one controller | ✅ |
| **Two balances**: the online game's values online and on LAN, the original disc's offline | 🔧 |
| **Online map set-ups**: pickups, start points and respawn times | 🔧 |
| **Online matches** for up to 8 players, nobody waits for a slow player | 🔧 |
| **LAN matches** without a server, an account or an address to type | 🔧 |
| **Host migration**: the host leaves or crashes, the match goes on | 🔧 |
| **Smoother cars** of other players than the original online had | 🔧 |
| **Relics**, pickups and respawns run by the match's host | 🔧 |
| **Chat** in the lobby and in the match | 🔧 |
| Bots to fill up small online matches | 📋 |
| Team deathmatch and more online modes | 📋 |
| The story with friends | 📋 |

The network code is written and tested with simulated players. Connecting it to the game is the current work, so none of it can be played yet.

**Offline stays as it is.** Story, challenge, endurance and split screen keep the original disc's balance.

## Playing and building

- **Requirements:** Windows 10 (1903) or newer, or 64-bit Linux; a processor with AVX2 and FMA; OpenGL 3.3; about 10 GB free; your own USA disc as
  an image (`.iso`, or `.bin` with `.cue`).
- **Building from this repository**, options, controls and how it all works: [docs/BUILDING.md](docs/BUILDING.md).
- **What changed in the port itself:** [CHANGELOG.md](CHANGELOG.md).

## Credits

- **[The Bozos](https://github.com/TheBozos)** (boubou666 and Arzaroth): [TMB_Recomp](https://github.com/TheBozos/TMB_Recomp), the PC port, and
  [BozoEngine](https://github.com/TheBozos/BozoEngine), the engine under it. Without them there would be nothing to add to. Please give them a star.
- **Arkada64**: Twisted Engine and everything in the table above.
- **Incognito Entertainment** made *Twisted Metal: Black* and its online version, and **Sony Computer Entertainment** published them.
- [PS2Recomp](https://github.com/ran-j/PS2Recomp) by ran-j and contributors (GPL-3.0), on which The Bozos' earlier port was built. None of its code
  is in use here any more.
- Everybody whose libraries, fonts and tools are used: [THIRD_PARTY.md](THIRD_PARTY.md).

## Licence

The code is under the [MIT licence](LICENSE): © 2026 The Bozos (boubou666, Arzaroth) and TMB_Recomp contributors; changes and additions © 2026 Arkada64
and Twisted Engine contributors. Parts made by others keep their own licences, listed in [THIRD_PARTY.md](THIRD_PARTY.md).

*Twisted Metal* and *Twisted Metal: Black* are trademarks of Sony Interactive Entertainment. The game, its characters, art, music and data belong to
their owners and are not covered by any licence here. This is an unofficial fan project, free of charge, not made, supported or approved by Sony,
Incognito Entertainment or The Bozos.
