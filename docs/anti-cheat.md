# Anti-cheat and multiplayer

## The short version

- **Easy Anti-Cheat and BattlEye:** Headstart never runs alongside them.
- **PunkBuster (F.E.A.R.):** you have to turn head tracking on yourself, and you get a warning every
  time. Don't join an online server until you've closed the game.
- **Games that might ban you online:** you get a warning before head tracking turns on. Only play
  those offline or on private servers.
- **PvP:** Headstart turns head tracking off in PvP only in games where it can tell. In the others
  it stays on.

The rest of this page is the detail, including the profile keys behind each rule.

## Easy Anti-Cheat and BattlEye

If a game has either one's files, Headstart leaves it alone. The same goes for a game whose profile
says `[game] anticheat = ["eac"]` or `["battleye"]`. Auto inject skips it and you can't turn it on by
hand. If a backend gets into a game like that some other way, it stops before it hooks anything.

### Starting a game without its anti-cheat

Some games have their own supported way to start without anti-cheat. A profile can describe it in
`[game.no_anticheat]`: which executable to run, with which arguments and folder, which launcher that
goes around, the evidence that it works, and what happens to online play.

You have to start these games with Play in Headstart. If you start one from Steam, its launcher or
anywhere else, Auto inject, "Turn on" and `headstart-cli inject` all refuse it.

Headstart and the backend both check these things before loading, and every two seconds after:

- No Easy Anti-Cheat or BattlEye module is loaded in the game.
- No anti-cheat process or driver is running.
- The EasyAntiCheat, EasyAntiCheat_EOS and BEService services aren't running.
- Headstart's Play started the game, not an anti-cheat launcher. They check the game's parent
  process and a mark that Play leaves on it.

If a check fails, or can't be read, Headstart doesn't load. If it has already loaded, tracking stops
until you restart the game, and Headstart tells you why. The backend's hooks stay in the game, but
they pass its own view through untouched.

## PunkBuster

A profile with `[game] anticheat = ["punkbuster"]` (F.E.A.R.) is never turned on by Auto inject. Its
tile and page say "PunkBuster: turn on by hand".

When you turn it on from its page or the tray, or start it with Play, you get a warning to accept:

- PunkBuster may detect Headstart.
- Headstart stays loaded until the game closes, even with tracking off.
- Don't join an online server that session.

Cancel leaves the game alone. If you were starting it with Play, it starts without head tracking.
`headstart-cli inject` needs `--accept-warning`.

## Games that might ban you online

Some games might ban players for using outside tools online. A profile says so with
`[game] online_warning`, along with the evidence: an anti-cheat, a ban policy, or a check found in
the game. `[game] online_advice` can add a line of its own, like a mode to stay out of.

However you turn head tracking on, the warning comes up in front of the game first. **OK** turns head
tracking on. **Cancel** leaves the game alone until you restart it.

- You see it once each time you run the game. If you restart Headstart while the game is open, it
  asks again before it loads.
- Your other games keep their head tracking while the warning is up.
- If Windows won't let the warning come to the front, Headstart minimises the game until you answer.
- `headstart-cli inject` and `play` need `--accept-online-warning`.

The warning never replaces the anti-cheat checks above. A game they refuse stays refused, and you
don't get an OK button for it.

## PvP

Headstart can only turn head tracking off in PvP if the game's profile or backend has a check for it.

- **Profile gates marked `pvp`** apply unless the profile says the game has no anti-cheat
  (`[game] anticheat = []`, with evidence). Leaving the `anticheat` key out counts as having
  anti-cheat, because VAC and server-side checks leave nothing on disk to find. Some gates can't tell
  co-op from versus, so they turn tracking off in any multiplayer session.
- **Minecraft Bedrock** has its own check, with the same exception. It turns tracking off when PvP is
  on and another player is there, or when someone else is hosting the world.
- **These always apply**, whatever `anticheat` says:
  - Red Dead Redemption 2's online check, which keeps Headstart out of online sessions.
  - LithTech games' separate multiplayer executable.
  - The online checks the CryEngine and Source backends use for a game with no profile.
