# Changelog

## [0.0.5] - 2026-12-09

### Added

- let the webcam recenter key work whichever app is in front

### Fixed

- label the Windows installer's and uninstaller's version info English, not Czech

## [0.0.4] - 2026-12-09

### Added

- warn in a Headstart window in front of the game, and ask before Play starts a game that may ban online
- track player two in Resident Evil 5's split screen and move each player's crosshair by their own view
- Easy Delivery Co, Wolfenstein: The New Order and both S.T.A.L.K.E.R. Enhanced Editions leave pre-release
- call the app HeadStart, with a capital S, everywhere a player reads its name

### Changed

- look at open programs that are no game every 2 min once settled, not every 15 s, for the tray's Attach menu

### Fixed

- rewrite the Support me page so it says what support pays for, in every language
- log a lean's wall contact only once it holds, and the head pose at most once a minute in release
- log Creation's weapon, ship and lock-on tallies once a minute in release, not every 10 s
- build the RE backend's dev build, which does not define UNICODE, by asking for the version resource by its wide name
- put RE games' reticle where their lens distortion draws the aim, not where the plain projection puts it
- tell Resident Evil 5's crosshair sprites their player in split screen, and keep a missed split-screen find from taking the crosshair away
- lay out and unease each Resident Evil 5 crosshair build by the cockpit that built the sprite, not the last cockpit run
- lay out a Resident Evil 5 crosshair sprite with no recent builder by the one cockpit run in single player, and make the cockpit choice testable
- fall back only to a Resident Evil 5 cockpit that ran in the last 250 ms, so a load's freed cockpit never anchors the crosshair
- put Resident Evil 4's reticle where its lens distortion draws the aim
- look up RE4's lens parts inside the Hud's try, so an ambiguous overload leaves the plain projection instead of holding the head pose
- stop logging RE4's lens state after 16 changes, as the game reticle's log does

### Other

- revert: take the lens-distortion reticle mapping off main until it is proven in RE4 and checked in RE2, RE3 and RE9

## [0.0.3] - 2026-12-09

### Added

- show Headstart's version in the title bar
- show the installer's progress window while Headstart updates itself
- start and stop the webcam from a button on the sidebar's Tracker row

### Fixed

- find Cyberpunk's code by what it does, so the Dec 9 update (exe linked at 6B0DCF48) loads again
- put Cyberpunk's head pose on the camera where the params builder reads it, so the view moves again
- log when the lean's world query runs again, not only when it fails

## [0.0.2] - 2026-12-09

### Added

- pick the filter that smooths a moving head after Hold, and its amount
- smooth a moving head with Accela by default

### Fixed

- find Minecraft Bedrock's camera, world and block code in 1.26.7003
- find Minecraft's crosshair, hand and camera methods by what they do, so 26.4 and 26.1 work

## [0.0.1] - 2026-12-08

First release.
