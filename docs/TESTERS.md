# Testers' page

This page is for the people who test the Twisted Engine build of Twisted Metal: Black (PC). It tells you what you need, how to start, how to log in and how to send a useful report.

## What you need

- A PC with Windows 10 (version 1903 or newer) or Windows 11.
- An Intel or AMD CPU with AVX2 and FMA, and graphics that support OpenGL 3.3.
- Your own disc image of the USA release of Twisted Metal: Black (SCUS-97101): a `.iso`, or a `.bin` with its `.cue`. The European disc does not work. We do not send game files.
- About 10 GB of free disk space.
- The tester zip (for example `TMB_Recomp-<version>-bozo.zip`).
- A Discord account to play online (LAN play does not need one). To join the online test you need the **tester role** on our Discord server, and your account must be at least 30 days old. The launcher says which one is missing.

## Start

1. Unzip the whole zip in a folder of your choice, for example `D:\Games`. It makes `D:\Games\TMB_Recomp_Bozo`. A folder with spaces in its path works too. Keep `TMB Launcher.exe`, `source\` and `kit\` together. Do not put it in `Program Files`: the launcher writes the game next to itself.
2. Double-click `TMB Launcher.exe`.

**Windows warns about this program.** The launcher is not signed by a publisher, so Windows Defender SmartScreen can say "Windows protected your PC". Click "More info", then "Run anyway". This is normal for this test build.

3. Click "Select your disc image..." and pick your USA disc image.
4. Click "Prepare the game". This builds the game on your PC from your own disc. It takes a few minutes and happens only once. It needs no internet: the kit in the zip holds everything it uses. You can stop it; it continues later.
5. (Online) Log in with Discord (see below).
6. Click "Play".

## Log in with Discord

The launcher shows an **Online** line under the player name.

- If there is no server yet, it says "There is no server yet". Story, split screen and LAN play work.
- To log in, click **LOG IN WITH DISCORD**. Your browser opens the Discord log-in page. We never see your Discord password: Discord gives the launcher a code through your browser.
- While the launcher waits, it says "Waiting for your browser". You can click **CANCEL**.
- When you are in, it says "Logged in as NAME", where NAME is your Discord name. The launcher keeps you logged in on this PC (a file `login.bin`, encrypted for your Windows account, in `%APPDATA%\TwistedEngine`).
- Click **LOG OUT** to log out and delete that file.
- If the server does not answer, the launcher shows the reason and **TRY AGAIN**.
- If the server says to join our Discord server, a **JOIN OUR DISCORD SERVER** button opens the invite.
- When you are logged in, the Settings player-name field shows your Discord name, greyed. The typed name is still used for LAN when you are logged out.

**Play** asks for a pass for this run. If the pass does not come in 5 seconds, the game starts without it, so story, split screen and LAN still work. The pass is given to the game process only and is removed from the game's environment at start. It is not written to any log or file.

## The server line

The download holds no server address. You get one line in our Discord. In the launcher open **Settings**, paste it under **Server** and click **Use this line**. Do not pass the line on.

## Updates

The launcher looks for a newer version when it starts. Click **Update** on the Play page: it downloads and installs it, starts itself again and builds the changed parts of the game. Everybody in a match needs the same version.

## Play online

In the game, open **MULTIPLAYER**, then **ONLINE**. A new game asks only for a name and a password; the rest (mode, level, car) is in the lobby. The online server lets nobody in without the Discord log-in. **LAN** works without a log-in.

Online matches run between the players' PCs: our server keeps only the list and the log-in. Before you play online:

- Our server is on only at agreed times. "The server does not answer" mostly means that the server is off. Ask in Discord for the next test time.
- The first test matches are with **TRAFFIC off**.
- Switch **UPnP** on in your router if it is off. The game then asks the router to open the port it needs.
- When **Windows Firewall** asks, allow the game in the network it asks for. If you click "Cancel", other players may not reach you.
- Players of one match can find out each other's IP address, because the game sends its data directly between the PCs. Play only with people you trust.

Known problems:

- Street lights, trees and fires can flicker.
- Two players who both have strict routers without UPnP may not reach each other when nobody else is in the match.

If our server address changes, you can paste the new line in the launcher's **Settings**, under **Server**. The launcher checks it, keeps it for you as "your own line", and uses it before the line in the zip. **Use the package's line** goes back to the line in the zip. The launcher shows only "from the package" or "your own line", never the address. A line for another server forgets your log-in (`login.bin`), so you log in again.

Linux: ONLINE needs Windows for now (the Discord log-in is Windows only). LAN works.

## Where the logs are

- In the launcher, open the **Maintenance** tab, then click **Open game logs**. This opens `%APPDATA%\TwistedEngine\logs`. The main file is `TwistedEngine.log`.
- Crash reports are in `%APPDATA%\TwistedEngine\crashes` (files `crash-YYYYMMDD-HHMMSS.txt`). After a crash, the launcher shows an "Open crash report" button.
- Build logs (one file per prepare step) are in `<release folder>\build\logs`. The Maintenance tab has **Open build logs** for this folder.

## What a report must have

Send reports in Discord or as an issue at our repository. Write:

1. What you did, step by step, and the time it happened (local time).
2. What you expected and what happened instead.
3. The mode and level (for example "Online, JUNKYARD, 2 players"), your car, and the number of players.
4. Your Windows version, and the version and commit from the launcher footer (it also stands in `game\built_from.ini`).
5. The log file `TwistedEngine.log`, and the crash report when there is one.
6. A screenshot or a short video when the problem is visual.

Do not write your Discord password, the pass, or other private data in a report.

## What the logs contain

We checked the log and crash report code before this test:

- No Discord password, log-in token or game pass is written to the log, to a crash report, to the command line or to an unencrypted file. The game removes `TMB_PASS` from its own environment at start.
- No other player's address is written to the log. The network code does not write addresses.
- Paths in the log and in crash reports use `%APPDATA%` and `%USERPROFILE%` in place of your user folder, so your Windows account name is not written there. Your release folder path is written as you placed it: if it is under your user folder, check the path before you share the log.
- The log has the game and engine version, build options, level and match events, and the lines of the game's own code. It can have the names you chose (player name, match title).
- The launcher's build logs (`build\logs`) and the launcher selftest log can hold full paths of your release folder.

## Two builds must be the same to meet online

The game sends its build stamp (version and commit, from `game\built_from.ini`). The launcher checks it, and the server and the other players refuse a different build. Every tester who builds from the same tester zip gets the same stamp, also when each one builds on his own PC: the zip carries one `source\release.ini` with that version and commit, and the build copies it to `built_from.ini`. A different zip (another version or commit) gives a different stamp, and players of the two builds do not meet. Do not change files in `source\`.
