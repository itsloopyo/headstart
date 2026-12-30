# Starting games from HeadStart

Click a game on the Games page to start it with head tracking. This works whether Auto head tracking is on
or off.

## What happens when you press Play

HeadStart starts the game through its store, waits for the game's window, and turns head tracking on.
It waits past launchers that come up first, like Ubisoft Connect, the EA app or Rockstar's.

This only counts for that one start. If you start the game outside HeadStart later, Auto head tracking
decides.

- **Nothing after 60 seconds?** The store may be waiting for you, or updating the game. The Games page
  says so and offers Play again. If the game does come up, head tracking still turns on.
- **Nothing after 10 minutes?** HeadStart gives up, and says so on the Games page.
- **PunkBuster games** ask you first.
- **Euro Truck Simulator 2 and American Truck Simulator** load HeadStart's plugin only as they start.
  Once you've set the game up, starting it outside HeadStart works too with Auto head tracking on: HeadStart
  puts the plugin in as the game starts. If it is too late for that, because HeadStart or Auto head tracking
  came on after the game, a window offers to restart the game with head tracking or to play on
  without. Restarting closes the game, so save first. If you haven't set the game up, a window offers
  to a couple of seconds after the game comes to the front. Say yes before the game has loaded
  a game profile and head tracking comes on in that run; after that, HeadStart offers to restart it. None of this
  happens with TruckersMP in the game.
- **Games that might ban you online** ask you first too, before the game starts: start with head
  tracking or without. Your answer stands for that run, so nothing asks again in front of the game.
- **Easy Anti-Cheat and BattlEye games** start without head tracking, unless their profile has a way
  to start them without the anti-cheat. See [anti-cheat.md](anti-cheat.md).

## Games you haven't installed

Click one to see the stores that have it. **Install** opens that store's app, if you have it.
**Store page** opens the game's page on Steam or GOG, or searches the Microsoft Store for it.

"You own it here" comes from GOG Galaxy, if you use it. Galaxy knows about your GOG games, and your
Steam and Epic ones if you've linked those accounts. HeadStart doesn't look anywhere else, so a game
you own might not be marked. Ubisoft Connect games never are, because Galaxy uses different ids for
most of them.

## Box art

HeadStart uses the box art Steam has already saved on your PC. If any is missing, it asks once whether
to download it, and downloads nothing if you say no. A game with no art shows its name.

Downloaded art goes in `%LocalAppData%\com.cameraunlock.desktop\box-art`. It comes from:

- **Games with a `steam` id:** Steam, or GOG's games database if Steam has no portrait for it.
- **Games with only a `microsoft` id:** the Microsoft Store, which only works while the game is
  installed.
- **Games with a `gamesdb` id:** GOG's games database.

Art that's only Steam's stand-in (the wide banner across a tall picture) counts as missing.

The only other thing the Games page itself asks the internet for is a GOG game's address, when you
open its store page. Packages and updates are separate: see [packages.md](packages.md) and
[updates.md](updates.md).

## Favourites and settings

Press the heart on a game to make it a favourite. Favourites come first, installed or not. They're
saved as `favourite_games` in `settings.toml`, each as `"<backend>/<game name>"`.

The settings button on a game's art, or a right-click, opens its settings even when it isn't running.
A few games only have settings on their page under Running games. Those are the ones HeadStart
recognises by a Java program, a Source mod folder or an executable name pattern.

## For profile authors

A profile's `[game]` table names the game in each store. Every key is optional.

```toml
[game]
name = "Trepang2"
exe = "CPPFPS-Win64-Shipping.exe"
steam = 1164940                            # Steam app id
gog = 1599916752                           # GOG product id
epic = "AppName"                           # the AppName in Epic's install manifests
microsoft = "Team17DigitalLimited.Trepang2" # package identity name; add !<app id> if it has several
ubisoft = 5266                             # Ubisoft Connect game id
```

If the game isn't in any of these stores, `gamesdb` finds its box art. You can't use it with a `steam`
or `microsoft` id.

```toml
gamesdb = 55958606455284348                # https://gamesdb.gog.com/games/<id>
```

### How each store is found and started

HeadStart uses the first store in this list that has the game installed.

| Store | Where HeadStart looks | How it starts the game |
|---|---|---|
| Steam | Library folders and app manifests | `steam://rungameid/<id>` |
| Epic | `%ProgramData%\Epic\EpicGamesLauncher\Data\Manifests` | The address Epic's own shortcuts use |
| GOG | The GOG games and GOG Galaxy registry entries | `GalaxyClient.exe /command=runGame` |
| Microsoft | The current user's installed packages | `shell:AppsFolder\<family>!<app>` |
| Ubisoft | `HKLM\SOFTWARE\WOW6432Node\Ubisoft\Launcher\Installs\<id>`, if its `InstallDir` exists | `uplay://launch/<id>/0` |

If HeadStart can't read a store's records, the Games page says which store, and you can't start its
games from there. The same goes for a game you only have on GOG or Ubisoft Connect when that store's
app isn't installed. A Ubisoft game bought on Steam starts through Steam.

Install uses `steam://install/<id>`, `com.epicgames.launcher://apps/<AppName>?action=install`,
`goggalaxy://openGameView/<id>` or `uplay://install/<id>`. GOG store pages come from
`api.gog.com/products/<id>`. "You own it here" is read from
`%ProgramData%\GOG.com\Galaxy\storage\galaxy-2.0.db`, and HeadStart doesn't change its records.

### Running the executable directly

HeadStart only does this in two cases: a profile with `[game.no_anticheat]`
([anti-cheat.md](anti-cheat.md)), or one that skips a launcher in a game with no Easy Anti-Cheat or
BattlEye:

```toml
[game.direct_start]
exe = "Binaries/Win64/Game.exe"              # the game's own executable, from the install folder
skips = "Binaries/Win64/Launcher.exe"        # the launcher it goes around; it must be there
evidence = "why the game runs started this way"
# args = [...] and dir = "..." are optional, as in [game.no_anticheat]
```

Either way, a Steam copy gets `SteamAppId` and `SteamGameId` set to its app id, as Steam would do.
