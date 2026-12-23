# Changelog

## [0.2.1] - 2026-12-23

### Added

- Euro Truck Simulator 2 and American Truck Simulator take head tracking on Linux, through Proton
- Euro Truck Simulator 2 and American Truck Simulator take head tracking in their own Linux versions
- a truck simulator started from Steam offers to restart with head tracking

### Fixed

- on Linux, HeadStart sees a game in front whose window doesn't name its process, like the truck simulators' Linux versions
- the offer to restart a truck simulator with head tracking comes up 5 seconds after the game is in front, not 20
- on Linux, HeadStart's window in front of a game fits what it says, with no empty strip under it
- the offer to restart a truck simulator with head tracking reads like a person wrote it
- the tick box on the offer to restart a truck simulator remembers the answer, not just the silence
- quitting while the webcam tracker measures the camera's tilt or looks for a face no longer crashes
- a truck simulator started from Steam gets head tracking as it starts, with no restart
- the offer to set up a truck simulator comes up 2 seconds after the game is in front, and a yes while it loads needs no restart
- the auto aim test works out the shot's direction in double precision, which clears two CodeQL alerts

## [0.2.0] - 2026-12-21

### Added

- recentering the webcam also measures the camera's tilt again, in case it was moved
- the RAGE backend can draw the game's first-person camera from further back
- Titanfall 2's Titan cockpit turns with the head, so you look out of it and not round the inside of it
- Titanfall 2 leaves pre-release
- add an AnvilNext backend, for Assassin's Creed Unity in pre-release
- the webcam's pose can be shaped by a sensitivity and a response curve on each axis before it is sent
- a Webcam response card on the Tracker page sets each axis's sensitivity and curve
- the webcam's response takes headshot-runtime's presets and can be reset, one axis or all six
- the Webcam response card has a Preset row and Reset this axis and Reset all axes buttons
- the webcam's response curves can shape player 1's other trackers too, with a switch on the Tracking response card
- Red Eclipse leaves pre-release
- The Painscreek Killings leaves pre-release
- Dying Light leaves pre-release
- an Unreal profile can read the held weapon's FOV from a material parameter collection
- RoboCop: Rogue City leaves pre-release
- a RenderWare game's object culling and light glows can follow the view as it is drawn
- a game's page warns when part of its head tracking did not start, and says what goes wrong
- the Dunia vehicle camera search also finds Far Cry 6's cameras
- a game's page names the vehicle cameras feature in the player's language
- a game's page names the use prompt feature in the player's language
- Resident Evil 7 leaves pre-release
- the field of view setting works in Dying Light
- Euro Truck Simulator 2 and American Truck Simulator take head tracking through a plugin the game loads
- HeadStart offers to set the truck sims' plugin up when the player opens the game
- Euro Truck Simulator 2, American Truck Simulator and Resident Evil 5 leave pre-release
- Auto update and Start with Windows are switches at the top of the sidebar

### Changed

- the native backends are built without cameraunlock-core's /GL and /LTCG, so a link no longer generates core's code again

### Fixed

- L.A. Noire stays in its window when it runs windowed, instead of covering the monitor
- Red Dead Redemption 2's first-person view is drawn 8 cm behind the game's eye, and stops short of a wall
- the first-person step back eases past walls at the player's collision smoothing, and a fast train is not taken for a camera cut
- the message about an old head tracking mod says it is in the way and where to take it out, without the paragraph on tracker ports
- the update, key clash, Defaults.ini and patched game file messages say what is wrong and what to do, without HeadStart's internals
- Thief's crosshair stays on the aim on screens wider than 16:9
- a game HeadStart supports by its exe no longer says Unknown engine, it says head tracking is off
- the Webcam response card's per-side shortcut is called 1:1 and its row This side, so it is not taken for the Even preset
- a RenderWare game can have its HUD and its messages pulled in to 4:3 when they are drawn by two functions
- the Unreal dev console's bones command prints every bone instead of stopping at about 80
- first person can hide the head from its own player only, on a character that is one mesh
- a game its anti-cheat closes to HeadStart says so on its page, not "Access is denied"
- head tracking goes on when the crosshair, aim or held gun part of a game is not found
- Fallout 4's shot picks its auto-aim target under the clean aim with the head turned
- Far Cry 5 and 6 keep head tracking on foot when the vehicle cameras cannot be hooked
- the lean is held at zero while a Dunia vehicle camera is in use, instead of passing through walls
- Far Cry 6 keeps head tracking on while a vehicle's camera is in use
- Cyberpunk's car weapon lock markers no longer move with the crosshair
- an Unreal profile can keep named bones out of the first person body turn
- what the use key takes in the Metro Redux games no longer follows the head
- a shot in the Metro Redux games keeps to the clean aim when the camera moves on while its eye is read
- the use prompt in the Metro Redux games is drawn where the game is aiming
- a lean no longer carries the crosshair and the gun off a near target in the Metro Redux games
- Dying Light's gun stays on the crosshair at any field of view
- no pieces of shadow flicker in a first person player's view in A Way Out
- the truck sims' plugin is in the game only while it is played from HeadStart
- head tracking works in the truck sims on a PC with opentrack installed
- on Linux, HeadStart does not offer the truck sims, which it sets up only on Windows

## [0.1.15] - 2026-12-18

### Added

- the Tracker page shows a QR code that connects Headcam to this PC

### Fixed

- a game started outside Play gets the newest version of its head tracking, as Play does

## [0.1.14] - 2026-12-16

### Added

- System Shock 2: 25th Anniversary Remaster leaves pre-release

### Fixed

- on Linux, Install and Play open the Steam whose library HeadStart reads
- on Linux, HeadStart reports a sandboxed game's files it cannot read instead of guessing

## [0.1.13] - 2026-12-16

### Added

- on Linux, the loader can enter a game's sandbox when it has process ids and a /tmp of its own
- on Linux, head tracking loads into games from Snap and Flatpak Steam
- the Flatpak access message shows across the top of every page

### Fixed

- on Linux, HeadStart finds a game started by its Linux path
- DOOM Eternal's ability icons stay beside the crosshair when the head turns

## [0.1.12] - 2026-12-16

### Added

- a button beside the sidebar's webcam picker looks for webcams again
- Dead Space's head tracking covers the crosshair dot, aiming, walls, Isaac's head, death and cutscenes
- Dead Space leaves pre-release
- Aliens: Colonial Marines leaves pre-release
- Far Cry 5 leaves pre-release
- a game can ask players to leave head tracking off for its online versus mode
- Hogwarts Legacy leaves pre-release
- Far Cry 5 stops head tracking in menus, loads and Arcade PvP
- DOOM Eternal leaves pre-release
- the Getting started card can be dismissed and sits above the new games

### Fixed

- Restart to update shows a warning and holds its button while a game blocks the update
- Dead Space's flashlight beam follows the head instead of staying on the gun
- on Linux, HeadStart finds a Proton game whose window is not on the X display
- Dead Space's gun no longer shimmers in first person while walking
- MudRunner's side mirrors are seen through the cab's dirty windows
- MudRunner's sun glow no longer flickers when the truck's mirrors are on screen
- Colonial Marines' gun no longer drags with the head when aiming on an ultrawide screen
- DOOM Eternal's gun no longer swings further than the world when the head turns
- Far Cry 5 and 6 no longer pull the aim to your gaze when the sights come up
- Metro Redux's crosshair stays where the shot lands at 32:9 when the head turns
- DOOM Eternal's objective markers stay on what they mark when the head turns
- Colonial Marines shows more at the sides on an ultrawide screen instead of zooming in
- spells in first person fly from the eyes to the reticle in Hogwarts Legacy

## [0.1.11] - 2026-12-15

### Fixed

- on Linux, a webcam whose own auto exposure leaves the picture dark gets HeadStart's shutter instead

## [0.1.10] - 2026-12-15

### Fixed

- head tracking turns on in Proton games when HeadStart is installed from the .deb or .rpm

## [0.1.9] - 2026-12-14

### Changed

- Performance and stability improvements

## [0.1.8] - 2026-12-14

### Added

- the switch that shows your webcam in OBS or Discord is now called Webcam passthrough, and sits on the Tracker page's Webcam card

## [0.1.7] - 2026-12-14

### Added

- the Tracker page finds and fixes a Windows Firewall block on a phone's tracking
- player one's ammo panel in The Ascent moves to the bottom left while the couch co-op screen is split for first person
- every player in The Ascent's couch co-op first person has their own radar and ammo panel in their part of the screen
- HeadStart warns on every page as it opens when another program has the tracking port or Windows Firewall may block it

### Fixed

- HeadStart Camera keeps sending pictures after an app closes it or changes its size, so OpenTrack no longer shows black
- The Ascent's first person keeps the body facing the view in safe areas, and hides the mouse pointer until there is something to use
- The Ascent's enemy markers no longer show in front of you for enemies that are behind you
- zooming into The Ascent's first person looks where the character's gun and torso point, and the character holds that direction while the camera moves
- an unsigned HeadStart release builds its own webcam pack instead of reusing the signed one from v0.1.6

## [0.1.6] - 2026-12-13

### Fixed

- The Ascent's crosshair stays on the shot when the head turns on an ultrawide screen
- Cyberpunk's AIM LOCK box stays on the enemy when the head turns on a bike or in a car

## [0.1.5] - 2026-12-13

### Added

- the uninstaller says when a PC restart finishes removing HeadStart Camera
- HeadStart finds the webcam's field of view by itself, so leaning moves the view the right distance

## [0.1.4] - 2026-12-12

### Added

- a virtual camera's media source and the pipe its frames come down, for HeadStart Camera on Windows 11
- the webcam session can share its colour picture with other apps, and never lists its own camera
- HeadStart Camera on Linux, over a v4l2loopback device of its own
- headstart-cli sets HeadStart Camera up on Linux and takes it out again
- headstart-cli puts HeadStart Camera's DLL under Program Files and registers it, and takes both out again
- headstart-cli sets up only the HeadStart Camera DLL it was built with, and loads no DLL put beside it
- Share my camera lets OBS, Discord and other apps show the webcam HeadStart tracks with
- L.A. Noire offers an ultrawide monitor's own resolutions however late HeadStart comes in, and keeps the one chosen

### Fixed

- a self-update no longer sits for 35 seconds while Windows tries to close HeadStart
- L.A. Noire shows more at the sides on an ultrawide screen instead of cutting off the top and bottom

## [0.1.3] - 2026-12-11

### Added

- the Unreal 2 backend reads sights from a number and moves a second crosshair clip with the aim
- BioShock 2 and BioShock 2 Remastered leave pre-release

### Fixed

- BioShock 2's gun no longer swings further than the world when the head turns

## [0.1.2] - 2026-12-11

### Added

- add a hidden Test updates switch that updates HeadStart to a pre-release, for trying an update before it is out

### Fixed

- running a newer installer by hand updates HeadStart in place, so the webcam tracker is not deleted

## [0.1.1] - 2026-12-11

### Added

- rename the webcam's Hold smoothing to Headlock

### Fixed

- keep the crosshair on the aim in BioShock 2, and in BioShock 2 Remastered on ultrawide screens

## [0.1.0] - 2026-12-11

### Added

- ship an .rpm for Fedora and Nobara, and start where there is no tray
- tell a player when a supported Steam game runs its Linux version, which HeadStart cannot load into
- BioShock 2 Remastered goes back to pre-release
- add a pack format for downloading many files as one brotli stream
- read the content release for this system from the catalog
- build a set of profiles and engines from a content release, and use it in headstart-cli
- download new profiles and engines in the background and use them without a restart
- release game support between versions with pixi run release-content, and promote it
- download the webcam tracker once instead of carrying it in every release
- carry the webcam tracker in the installer people download, and leave it out of the one updates take

### Fixed

- find a Wine game started by a relative path, such as Blue Estate on Linux
- load head tracking into 32-bit games under Wine, such as BioShock Remastered on Linux
- catch faults in the backends' guarded reads and writes of game memory in the Linux build
- catch a fault part way through MT Framework's image search in the Linux build
- find Wreckfest 2's view matrix and race start again after its December 2026 update
- stop a game's page showing an error while the game is closing
- rename the Unity host's OnPreRender and OnPostRender so Unity does not take them for its own camera messages
- stop the PDB backend aborting a game under Proton, and refuse what Wine's dbghelp cannot read
- find a static instance whose initializer takes its frame down before tail-jumping to the constructor
- drop BioShock 2 Remastered's localised names now that it is back in pre-release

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
