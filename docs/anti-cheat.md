# Anti-cheat and multiplayer

## The short version

- **Easy Anti-Cheat and BattlEye:** HeadStart never runs alongside them.
- **PunkBuster (F.E.A.R.):** you have to turn head tracking on yourself, and you get a warning every
  time. Don't join an online server until you've closed the game.
- **Games that might ban you online:** you get a warning before head tracking turns on. Only play
  those offline or on private servers.
- **PvP:** HeadStart turns head tracking off in PvP only in games where it can tell. In the others
  it stays on.

The rest of this page is the detail, including the profile keys behind each rule.

## Easy Anti-Cheat and BattlEye

If a game has either one's files, HeadStart leaves it alone. The same goes for a game whose profile
says `[game] anticheat = ["eac"]` or `["battleye"]`. Auto head tracking skips it and you can't turn head
tracking on in it by hand. If a backend gets into a game like that some other way, it stops before it hooks anything.

### Starting a game without its anti-cheat

Some games have their own supported way to start without anti-cheat. A profile can describe it in
`[game.no_anticheat]`: which executable to run, with which arguments and folder, which launcher that
goes around, the evidence that it works, and what happens to online play.

You have to start these games with Play in HeadStart. If you start one from Steam, its launcher or
anywhere else, Auto head tracking, "Turn on" and `headstart-cli inject` all refuse it. With Auto head tracking on,
HeadStart says so in a window in front of the game: head tracking is off for this run, and starting
the game with Play in HeadStart starts it with head tracking on.

HeadStart and the backend both check these things before loading, and every two seconds after:

- No Easy Anti-Cheat or BattlEye module is loaded in the game.
- No anti-cheat process or driver is running.
- The EasyAntiCheat, EasyAntiCheat_EOS and BEService services aren't running.
- HeadStart's Play started the game, not an anti-cheat launcher. They check the game's parent
  process and a mark that Play leaves on it.

If a check fails, or can't be read, HeadStart doesn't load. If it has already loaded, tracking stops
until you restart the game, and HeadStart tells you why. The backend's hooks stay in the game, but
they pass its own view through untouched.

## PunkBuster

A profile with `[game] anticheat = ["punkbuster"]` (F.E.A.R.) is never turned on by Auto head tracking. Its
tile and page say "PunkBuster: turn on by hand". With Auto head tracking on, starting the game outside
HeadStart brings up a window in front of it that says HeadStart left the game alone, with the
warning below and a button to turn head tracking on.

When you turn it on from its page or the tray, or start it with Play, you get a warning to accept:

- PunkBuster may detect HeadStart.
- HeadStart stays loaded until the game closes, even with tracking off.
- Don't join an online server that session.

Cancel leaves the game alone. If you were starting it with Play, it starts without head tracking.
`headstart-cli inject` needs `--accept-warning`.

### The window in front of the game

The window Auto head tracking brings up for these games shows once each time you run the game, and only for
the game in front. If Windows won't let it come to the front, HeadStart minimises the game until you
answer, and the window says so. Tick "Don't tell me again" to stop it for that game. The game's page
still says why Auto head tracking left it alone, and Settings lists the games you stopped it for, each with
a button to bring the window back.

## Games that might ban you online

Some games might ban players for using outside tools online. A profile says so with
`[game] online_warning`, along with the evidence: an anti-cheat, a ban policy, or a check found in
the game. `[game] online_advice` can add a line of its own, like a mode to stay out of.

Press Play in HeadStart and the warning comes up in HeadStart before the game starts. **Start with
head tracking** starts it and turns head tracking on, with no question in front of the game.
**Start without head tracking** starts it, and nothing loads into that run, Auto head tracking included.

Start the game any other way and the warning comes up in front of the game before head tracking turns
on. **OK** turns head tracking on. **Cancel** leaves the game alone until you restart it.

- You see it once each time you run the game. If you restart HeadStart while the game is open, it
  asks again before it loads, in front of the game.
- Your other games keep their head tracking while the warning is up.
- If Windows won't let the warning come to the front, HeadStart minimises the game until you answer,
  and the warning says so.
- `headstart-cli inject` and `play` need `--accept-online-warning`.

The warning never replaces the anti-cheat checks above. A game they refuse stays refused, and you
don't get an OK button for it.

## TruckersMP

Euro Truck Simulator 2 and American Truck Simulator have no anti-cheat of their own, and HeadStart
injects nothing into them. The game loads a small plugin that HeadStart puts in its folder. On Linux
that works in the game's own Linux version, and in its Windows version run through Proton.
TruckersMP, a separate multiplayer client, can ban players who use tools that change the game, and
it loads the same folder. Never play on TruckersMP with HeadStart's
plugin in the game.

- You see that warning and accept it before HeadStart sets either game up.
- The plugin goes in when you press Play. With Auto head tracking on, it also goes in when you start a game
  you've set up any other way, or set one up while it is starting,
  unless TruckersMP is in the game by then. HeadStart moves it out of the way once the game has loaded
  it, and removes it after the game closes.
- The plugin does nothing when TruckersMP is running, and stops tracking if it turns up later.
- If HeadStart or your PC stops before the plugin is out, the game's settings on the Games page say
  so. Click Remove there before you start TruckersMP.

## Games with a mode to leave head tracking off for

A game with no known ban risk can still have an online player versus player mode. Its profile names
the mode with `[game] online_mode`. HeadStart then asks you to leave head tracking off for that mode,
at the same point and with the same buttons as the warning above.

## PvP

HeadStart can only turn head tracking off in PvP if the game's profile or backend has a check for it.

- **Profile gates marked `pvp`** apply unless the profile says the game has no anti-cheat
  (`[game] anticheat = []`, with evidence). Leaving the `anticheat` key out counts as having
  anti-cheat, because VAC and server-side checks leave nothing on disk to find. Some gates can't tell
  co-op from versus, so they turn tracking off in any multiplayer session.
- **Minecraft Bedrock** has its own check, with the same exception. It turns tracking off when PvP is
  on and another player is there, or when someone else is hosting the world.
- **These always apply**, whatever `anticheat` says:
  - Red Dead Redemption 2's online check, which keeps HeadStart out of online sessions.
  - LithTech games' separate multiplayer executable.
  - The online checks the CryEngine and Source backends use for a game with no profile.
