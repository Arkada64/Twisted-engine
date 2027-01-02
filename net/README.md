# Online play

Matches over the internet and in the local network. No PC waits for another one during a match. Plain C++20 and sockets: nothing in here knows the game.

| Files | What |
|---|---|
| `link` | Signed packets to up to 7 other players: straight to their PCs. The server only says where they are; when two cannot reach each other a third player passes their packets on |
| `upnp` | Asks the router to let the others in on our port, and closes it again |
| `wire`, `session` | A running match: checked messages, events that arrive for sure, the shared clock, the next host |
| `ghost` | The other players' cars between two of their messages. `Smooth` is in use, `Classic` is TMB Online's own way; one switch |
| `pickups`, `relics` | The host's rules: who gets a pickup, when it comes back; relics; where a car starts |
| `lobby`, `https*`, `json` | Matches, joining and the host, with the server |
| `login` | For the launcher: the log-in with Discord, and the pass it gives to the game. Needs `json address https_win` and nothing else of `net/` |
| `lan` | The same in the local network, without a server |
| `maps` | Reads the maps' pickups, starts and relic spots (`online/maps/*.json`) |
| `match` | The rules of a running match: who decides what, dying and coming back, a new host, bots, score |
| `scores` | Kills, deaths and damage for every car, the six ways to count them, the limits |
| `room` | From the lobby into the match and back; keeps the connection alive while the game loads |
| `bridge` | The only file that knows the game: `runtime/tmb_net_hooks.h` on one side, `match` on the other |
| `chat`, `pages` | Chat and the menu pages, without drawing |
| `hud` | The words on the picture during a match (waiting, clock, score, chat, result) and the menu on START, without drawing |
| `online` | ONLINE and LAN from the menu to the match: connection, pages and room together |
| `plug` | What the game's program calls. Sets the pages of `runtime/tmb_multiplayer.h` and ties `online` to `bridge` |

**State (1 Jan 2027):** in the build of `tmb.exe`, never run with the game so far. Needs `TMB_NET_HOOKS` 3 for the words on the picture and 4 for the TAMED balance; without them a match runs all the same.

How the game uses it: `tw::net::Plug plug(settings)` (`plug.h`), once, before the window runs; it lives until the window is closed. Everything else comes through the pages and the
hooks. Nothing is opened or sent before the player chooses ONLINE or LAN. `Room::Options::way` is the switch back to TMB Online's own way of moving the other cars.
`Settings::alone`: a LAN match starts without a second player, for a test with one PC.

**Every match loads eight cars**, the same on every PC (`Garage`, from the host): the game cannot load one while it runs. Who comes into a running match drives the car of his slot.

**The start and the end** (Ark, 1 Jan 2027): in every mode all players are held until everybody has loaded, as with TMB Online's synchronous entry (`Loaded`, `Go`); after 60 s it begins without
the slow one, who comes in later. Joining a running match always works (`JOIN WHILE PLAYING` can switch it off). Scoring: TMB Online's own five, and DOG EAT DOG, the points for kills and assists of Twisted Metal (2012) (`Match::reward` says what to show).

**Rule for every change:** whatever comes from the network is checked first (length, range, sender) and only then used. Nothing in here may write to the game's
memory with a number from a packet.

**Who gets in** (Ark, 1 Jan 2027): with our server only who is logged in with Discord, in the launcher. The launcher keeps the log-in, encrypted for the Windows user; for each start of the game it asks for
a pass (good for a day) and hands it over as `TMB_PASS` in the game's environment: `Online::Settings::pass`. The name is the one the server gives. LAN needs none of it.

## Tests

`test_login.py <server> <login_pc> <pc>`: the whole way in with an imitation of Discord (`login_pc.cpp` is the launcher without its window). Linux.

`test_online` goes the whole way with the menu's buttons (like `test_room`, plus `online.cpp pages.cpp hud.cpp`). They need neither the game nor a disc. From the repository's folder:

    g++ -std=c++20 -O2 net/tests/test_session.cpp net/session.cpp net/wire.cpp net/ghost.cpp net/pickups.cpp net/relics.cpp -o test_session
    g++ -std=c++20 -O2 net/tests/test_rules.cpp net/relics.cpp net/pickups.cpp net/pages.cpp net/chat.cpp net/lobby.cpp net/address.cpp net/lan.cpp net/link.cpp net/json.cpp net/https_win.cpp net/wire.cpp -lws2_32 -lwinhttp -lbcrypt -lcrypt32 -o test_rules

    g++ -std=c++20 -O2 net/tests/test_match.cpp net/match.cpp net/scores.cpp net/maps.cpp net/session.cpp net/wire.cpp net/ghost.cpp net/pickups.cpp net/relics.cpp net/json.cpp -o test_match
    g++ -std=c++20 -O2 net/tests/test_room.cpp net/room.cpp net/match.cpp net/scores.cpp net/maps.cpp net/chat.cpp net/session.cpp net/wire.cpp net/ghost.cpp net/pickups.cpp net/relics.cpp net/lobby.cpp net/address.cpp net/lan.cpp net/link.cpp net/json.cpp net/https_win.cpp -lws2_32 -lwinhttp -lbcrypt -lcrypt32 -o test_room

`test_match <folder with the maps> <number>` also reads the real map files; the number changes what happens by chance.
On Linux `https_openssl.cpp` with `-lssl -lcrypto -lpthread` instead. `pc.cpp` is a player without a game; `test_lan.py`, `test_lobby.py` and `test_net.py` run several of it
(the last two need the server and, for `test_net.py`, Linux). `sh net/tests/fuzz.sh 60` is the attack test (clang, Linux): made-up and twisted input for everything that comes from outside.
