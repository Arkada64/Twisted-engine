<div align="center">

<img src="docs/branding/twisted_launcher.png" alt="The Twisted Engine launcher: a tyre in front of a fire" width="85%">

# Twisted Engine

**[Join our Discord](https://discord.gg/565gwZAJtU)** for playtests, help and news.

**_Twisted Metal: Black_ as a real PC game: single player, split screen and online for up to eight players, in one package.**

A fork of [TMB_Recomp](https://github.com/TheBozos/TMB_Recomp) by **The Bozos**, on their [BozoEngine](https://github.com/TheBozos/BozoEngine).

![Platform](https://img.shields.io/badge/platform-Windows%20%7C%20Linux-d9662a)
![Status](https://img.shields.io/badge/status-playtest-d9662a)
![Licence](https://img.shields.io/badge/licence-MIT-d9662a)

</div>

> [!IMPORTANT]
> **No game files are here, and none will be.** You need your own copy of the game: the USA release, PS2 ID `SCUS-97101`. The launcher builds
> the game on your PC from your own disc.

> [!NOTE]
> **The first playtest is out: [download the latest version](https://github.com/Arkada64/Twisted-engine/releases/latest)** (Windows). Online is being
> tested with a small group: you need the tester role from [our Discord](https://discord.gg/565gwZAJtU), where you also get the server line, and the
> server is on only at agreed times. Single player, split screen and LAN need neither. Expect bugs, and please tell us about them on Discord.

## What this is

The Bozos turned *Twisted Metal: Black* into a native PC program: the game's code as C++, with PC graphics, sound, input and movies, and no PS2
emulator. Single player, story and split screen come from their work.

Twisted Engine adds what the PS2 had on a second disc: online. It should play the way *Twisted Metal: Black Online* did, with the balance, rules and
maps people remember, and with eight real players.

## What we are adding

✅ done &nbsp;·&nbsp; 🧪 in the playtest, may still have bugs &nbsp;·&nbsp; 🔧 being worked on &nbsp;·&nbsp; 🗓️ planned

| | |
|---|:---:|
| **Launcher** with its own look, a settings window, and updates that install themselves | 🧪 |
| **Discord log-in** for online, your name comes from there | 🧪 |
| **MULTIPLAYER menu**: ONLINE, LAN and SPLIT SCREEN, opens with one controller | ✅ |
| **Online matches** for up to 8 players, nobody waits for a slow player, joining a running match | 🧪 |
| **LAN matches** without a server, an account or an address to type | 🧪 |
| **Online balance and map set-ups**: the online game's cars, pickups, start points and respawn times online and on LAN | 🧪 |
| **"Tamed" balance**: a second choice for the host, with Axel, Crazy 8 and Warthog toned down | 🧪 |
| **Host migration**: the host leaves or crashes, the match goes on | 🧪 |
| **Smoother cars** of other players than the original online had | 🧪 |
| **Chat** in the lobby and in the match | 🧪 |
| **Bots** to fill up small matches; a player who joins takes a bot's place | 🧪 |
| **Dog Eat Dog** and other ways to score a deathmatch | 🧪 |
| **Traffic** that is the same for everybody in a match | 🔧 |
| **Relics** | 🔧 |
| More online modes, team deathmatch among them | 🗓️ |
| Voice chat | 🗓️ |
| The story with friends | 🗓️ |

Matches run directly between the players' PCs; our server only keeps the log-in and the list of games.

**Known problems of this version:** street lights, trees and cars can flicker; the middle part of Shadow's special is not drawn; a bot can stand
still for some seconds after the start. The full list is in the [release notes](https://github.com/Arkada64/Twisted-engine/releases/latest).

**Offline stays as it is.** Story, challenge, endurance and split screen keep the original disc's balance. Fixes that help everybody go back to The
Bozos.

## Playing and building

- **Requirements:** Windows 10 (1903) or newer, or 64-bit Linux (built from source, without online for now); a processor with AVX2 and FMA; OpenGL 3.3; about 10 GB free; your own USA disc as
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
