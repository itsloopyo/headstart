# Changelog

## [0.3.1] - 2027-01-01

### Added

- draw both eyes and a separate HUD for Dying Light on 3D displays
- draw Dying Light from the headset pose and send each eye and the HUD to HeadStart
- list Project Zomboid in 3D and VR for both released and development builds

### Fixed

- show Project Zomboid's two first-person views on a 3D display
- find Dying Light 2's crosshair when the game reads its GUI manager from a global
- capture Dying Light's eye views before the first headset presentation changes DrawIndexed
- only disable WebKit DMA-BUF on NVIDIA driver 580.173.02 so the Linux window stays visible

## [0.3.0] - 2026-12-31

### Added

- let players get pre-release versions of a game's head tracking, with a switch under the game's cog
- treat a package version out for testing as a pre-release until it is promoted
- choose the tracker's own curves or HeadStart's from the sidebar
- pack two eyes into side by side, top and bottom, row interleaved or red/cyan pictures on Direct3D 11
- Unity games on Direct3D 11 draw a second eye for 3D
- 3D switch beside Auto inject, with display type, depth, pop-out, HUD depth and swap eyes in Settings
- 3D draws the mouse pointer for each eye, and brings the eyes together when the player is up against something
- 3D in full width, on a window of its own, and shared with HeadStart for a VR headset
- show a game's 3D picture in a SteamVR headset and track the head with it
- 3D takes a Unity game's picture before the HUD is drawn, and handles URP and HDRP
- 3D uses SMAA in place of a Unity game's temporal anti-aliasing, and turns its motion blur off
- 3D for games on Direct3D 12, from an engine that draws both eyes into one picture
- the VR headset is centred by HeadStart itself, and SteamVR's library is loaded only while SteamVR runs
- the 3D settings say what the VR headset shows, and have a "Follow the headset" switch
- 3D for Unity games that draw with Direct3D 12
- the VR headset gives way to another tracker, as the webcam does
- a VR headset that was not worn when it was centred is centred once more when it is put on
- HeadStart goes ahead of the game while a VR headset supplies the head movement
- a first-time tip points out the 3D switch
- a Unity IL2CPP profile can say how far off 3D's screen is, or why its game has no 3D
- Unity IL2CPP games are drawn in 3D on Direct3D 11
- Unity IL2CPP games are drawn in 3D on Direct3D 12 too
- 3D keeps the HUD a Direct3D 11 game draws into its back buffer in a layer of its own
- 3D keeps the HUD a Direct3D 12 game draws into its back buffer in a layer of its own
- 3D works in Direct3D 12 games that draw into frame generation's pictures and blur behind the HUD
- Unreal Engine 4 and 5 games can be played in 3D, on Direct3D 11 and Direct3D 12
- Unreal Engine 3 games say why they have no 3D
- HeadStart offers 3D for Unreal games
- a player in an OpenXR headset is inside the game's picture
- 3D has a display type for being inside the game with a VR headset on
- the backends can read where a player's head is inside the game and hand HeadStart a picture for each eye
- the Unity host can ask the native side where the player's eyes are and hand it their pictures
- a game's backend can wait for the headset's next frame, so that it draws no picture twice
- a Unity game's vignette, lens distortion, colour fringes and depth of field can be held off for a headset
- a Unity Mono game on Direct3D 11 is drawn around a player who has a VR headset on
- Superliminal's portals and mirrored floors are drawn for each eye in a VR headset, at the player's present size
- the game's page says when the player is inside the game with a VR headset on
- the game's page says when the picture in the VR headset is flat while the game is played
- 3D and VR headsets have a switch each, and Home or Ctrl+Shift+V jumps between VR and flat in a game
- with 3D or VR on, the Games page lists only the games known to work in them
- VR takes a Direct3D 12 game's pictures, and what VR does each frame in a Unity game no longer needs Mono
- VR puts you inside Unity games that draw through URP or run on Direct3D 12
- a Unity profile's [vr] up says which way is up inside a game where that turns with the ship or the planet
- PEAK's fog covers each eye's whole picture in VR, by a scope that sees through a lens centred on the eye
- VR in a split-screen Unity game such as Wobbly Life, while one player has the whole screen
- VR puts you inside Gone Home
- 3D and VR work in Return of the Obra Dinn, and in Gone Home 3D has the game's glow in both eyes
- with VR on, the Games page also lists PEAK, The Forest, Wobbly Life, Valheim, Gone Home and Return of the Obra Dinn
- 3D works in split-screen Unity games while the players' views are one above the other
- the Unity IL2CPP backend reads [vr], and each_eye and fills_view on a [[scope]], as the Mono one does
- a Unity game built with IL2CPP is drawn around a player who has a VR headset on
- a frame a VR headset turns can still turn the character's head
- an Unreal profile's [vr] says how big the game's metre is and which widgets are its crosshair
- VR puts you inside Unreal 4 games that run on Direct3D 11
- a Direct3D 12 game that draws its HUD into the back buffer can hand its pictures to a VR headset
- VR puts you inside Unreal games that run on Direct3D 12
- the monitor shows the left eye while the player is inside an Unreal game on Direct3D 12
- with VR on, the Games page also lists Trepang2, RoboCop: Rogue City and Deep Rock Galactic
- Firewatch and Horizon Chase Turbo work in 3D and VR
- Eternal Afternoon is listed as working in 3D and VR
- a profile can list the game's own components that are off in 3D and in VR, and Risk of Rain 2 works in both
- Zeepkist is listed as working in 3D and VR
- the player can stand inside Unity IL2CPP games on an older HDRP, such as Shadows of Doubt
- R.E.P.O. and YAPYAP are drawn for each eye, though their world is a picture on a canvas
- a profile can switch off a URP renderer feature in 3D and VR, and YAPYAP's VHS effect goes off
- a Mono game on Unity's HDRP can be played from the inside with a VR headset
- HUD parts that a Unity game's own scene camera draws are where the rest of the HUD is, in 3D and in VR
- Shadows of Doubt is listed as working in 3D and VR
- 3D and VR in Unity IL2CPP games whose build has no Camera.allCameras
- Green Hell works in 3D and VR, with its grass in both eyes
- a Unity IL2CPP game with several players can be played from the inside while only one has a view on the screen
- a profile can name game code that does not run while a Unity game's camera draws for an eye
- a profile can have each eye look at the middle of its picture in VR
- RV There Yet? is listed as working in 3D and in VR
- [stereo] without and [vr] without can turn off a Renderer, and every one of an array
- [stereo] scene_effects gives the player's camera a full-screen effect that a Unity game has on its HUD's camera
- view = "clean" with on_hud in a Unity game puts a marker on its object in the headset and leaves the flat game alone
- [stereo] screen_at makes something in a Unity game's scene level with the screen in 3D while it is there
- Subnautica is right in 3D and VR
- 3D and VR in Unreal games on engine versions around 4.12
- [stereo] per_eye gives the right eye its own copy of the picture a Unity effect builds up over frames
- 3D and VR in Subnautica: Below Zero
- 3D and VR in Unreal games whose engine cannot be asked for an object, like Ethan Carter
- in VR the HUD's panel comes to where the player looks once that is well past its edges
- Unity games lay their HUD out for the panel as HeadStart has turned it
- Unreal games lay their HUD out for the panel as HeadStart has turned it
- 3D and VR in Unreal games whose own Draw only jumps to the engine's, like Ethan Carter's
- 3D and VR in Tacoma
- an Unreal profile can keep 3D flat in a menu whose background only suits one view
- 3D and VR in The Vanishing of Ethan Carter
- 3D and VR in What Remains of Edith Finch
- 3D and VR in System Shock
- an Unreal profile can have each eye drawn as a frame of its own
- 3D and VR in ABZU
- 3D and VR in Outer Wilds
- what the player holds is drawn for each eye where an IL2CPP game draws it in a pass of its own
- 3D and VR in Viewfinder
- 3D and VR in Subliminal
- 3D and VR in The Ascent
- 3D and VR in Jump Space
- 3D and VR in Pathologic 2
- an Unreal 4 or 5 profile can leave things out of 3D and VR
- 3D and VR in Scorn
- 3D and VR in The Forgotten City
- 3D and VR in Pacific Drive
- an Unreal 5 game drawn eye by eye has a picture of its own for the right eye
- 3D and VR in Subnautica 2
- 3D and VR in a Unity 5 game that draws with Direct3D 9
- 3D and VR in Ghostrunner
- 3D in Screencheat
- 3D and VR in Assetto Corsa Rally
- 3D and VR in Still Wakes the Deep
- both eyes have one exposure in Unreal 4 games whose views don't say whose they use
- eye_by_eye = true gives the right eye a picture of its own in Unreal 4 games too
- The Outer Worlds: Spacer's Choice draws its two eyes one after the other in 3D and VR
- 3D and VR in Unreal Engine 3 games that run on Direct3D 9
- 3D and VR in Blue Estate
- 3D and VR in Mirror's Edge
- 3D and VR in The Outer Worlds: Spacer's Choice
- 3D and VR in Outlast
- 3D and VR in Dishonored
- 3D and VR in Tiny Tina's Wonderlands
- let players aim freely in VR before turning the view
- double the horizontal VR free aim range to 30 degrees each way
- widen VR free aim to 45 degrees on either side
- spread the VR HUD across 70 degrees and keep it steady while looking at the corners
- start turning 15 degrees inside each edge of the headset's horizontal field of view
- a VR aim mark can have a ring round it, and Blue Estate has one
- Play starts PEAK on Direct3D 11 while 3D or VR is on
- say in the headset when a game has no picture for it, and on what renderer it runs
- the interface through which a Java game's mod draws for a VR headset
- a game that draws with OpenGL can hand its pictures to a VR headset
- the Java backend gives a mod the headset's eyes and shows what it draws from them
- the VR key, the game's page and the VR list go by what a package says of VR itself
- a mod says which frame its HUD was laid out for, so the HUD's panel is where that frame had it
- HeadStart's log says how many new pictures a second a game had in the headset, and a wait that costs the headset frames is shortened
- a profile can have the player's hands drawn larger and further off in VR
- the headset's view can turn with the ground under the player, and does in Outer Wilds
- a round glass that magnifies along the aim, for scopes inside a VR headset
- scopes magnify inside a round glass in a VR headset in Unreal Engine 4 and 5 games
- scopes magnify inside a round glass in a VR headset in Unity games
- Firewatch's zoom magnifies inside a round glass in a VR headset
- PEAK's binoculars magnify inside a round glass in a VR headset
- Tacoma's zoom magnifies inside a round glass in a VR headset
- add first person to ABZU
- [first_person] keep_off_walls holds an Unreal character's eye out of what its head goes into
- a Unity profile's gate can hold the head on the flat screen alone, for a scope that zooms in a VR headset
- a VR scope that takes a game under half the headset's rate for a second is left out until it is raised again
- The Painscreek Killings' photo camera zooms inside a round glass in a VR headset
- an Unreal 3 game's zoom can magnify inside a round glass in a VR headset
- Outlast's camcorder zooms inside a round glass in a VR headset
- an Unreal 3 game too slow for its VR scope draws without it until it is raised again, as the other engines' do
- the log says when a scope magnifies in a VR headset, by how much, and that its picture reaches the eyes
- Outer Wilds' signalscope zooms inside a round glass in a VR headset
- the signalscope's text stands below the round glass in a VR headset
- Subliminal's camera zoom magnifies inside a round glass in a VR headset
- 3D and VR in Voices of the Void
- keep a Direct3D 9 game's two eyes apart when it draws them one after the other into its back buffer
- draw both eyes in Source games, in 3D and inside a VR headset
- put the player inside Black Mesa in VR, by reading the settings it keeps masked with their own address
- list Garry's Mod as seen in 3D and VR
- log when the hooks for 3D and VR go in and come out of a Source game
- say in the headset that VR is off on someone else's server
- draw each eye of a Source game at the headset's size in VR, whatever size the window is
- list Portal 2 as seen in 3D and VR
- list Half-Life 2 as seen in 3D and VR
- a game on OpenGL can hand over what is seen through a scope for the round glass in a VR headset
- a profile can say how far its game has to zoom before the scope's glass comes up in VR
- a Direct3D 9 game that draws its eyes in turns can keep the view through a scope as well
- Source games zoom inside a round glass in VR, first in Garry's Mod
- list Left 4 Dead 2 as seen in 3D and VR
- a Source game's own zoom picture stays off the HUD in the headset
- Portal 2's zoom key magnifies inside a round glass in VR
- Portal's own blue and orange reticle is round the aim dot in both eyes in VR
- VR has a resolution setting, and an automatic one that follows what the graphics card can keep up with
- a game follows a new VR picture size only after half a second of it, so an engine is not made to rebuild its pictures over and over
- Automatic VR resolution changes at most once in ten seconds, and only so often in a session
- with two games open, only the one last in front is told where the headset is and shown in it
- Automatic VR resolution is on until the player turns it off
- Left 4 Dead 2's sniper rifles magnify inside a round glass in VR
- Half-Life 2's suit zoom and crossbow magnify inside a round glass in VR
- list Black Mesa as seen in 3D and VR
- Black Mesa's suit zoom magnifies inside a round glass in VR
- a game whose HUD is drawn in linear light has it blended that way in the headset too
- 3D and VR in Euro Truck Simulator 2, drawn by the engine for both eyes of each frame
- American Truck Simulator has no 3D or VR until it has been seen working there
- list Euro Truck Simulator 2 as seen in 3D and VR
- Black Mesa's crossbow scope magnifies inside a round glass in VR
- a VR picture smaller than the headset asks for is made full size with AMD's FSR 1
- list Portal as seen in 3D and VR
- American Truck Simulator has 3D and VR
- Source's full-screen effects are drawn at the headset's size in VR
- list Hogwarts Legacy as seen in 3D and VR
- a game that draws with Vulkan can hand each eye's picture to the 3D and VR code
- a Vulkan game's window can show the middle of the left eye's picture while VR is on
- Vulkan pictures are turned the right way up on the way to 3D and VR, and can bring what is seen through a glass
- Minecraft 26.4 can be played in 3D and in a VR headset
- list Minecraft as seen in 3D and VR
- Skyrim Special Edition draws its world once for each eye in 3D
- Skyrim Special Edition keeps a last picture for each eye, and can draw at a VR headset's size
- Fallout 4 has its world drawn for each eye, and Skyrim's 60 frame lock is off while a headset is on
- Skyrim Special Edition has 3D and VR
- SnowRunner draws both eyes in 3D and VR
- list SnowRunner as seen in 3D and VR
- draw both eyes in one frame in the RE Engine, not yet seen working in a game
- a Direct3D 12 game's HUD can be handed to the headset in a picture of its own
- the Direct3D 12 split can say what state three more of an engine's pictures are left in
- Resident Evil 7's HUD is seen in both eyes, and they are as bright as its flat picture
- list Resident Evil 7 as seen in 3D and VR
- 3D can place a crosshair that the game draws for an eye half way between the two
- Cyberpunk 2077 draws both eyes in 3D and VR
- list Cyberpunk 2077 as seen in 3D and VR
- list Dead Island 2 as seen in 3D and VR
- list Grand Theft Auto: San Andreas - The Definitive Edition as seen in 3D and VR
- each eye has its own volumetric light in Fallout 4
- Fallout 4 can draw at the headset's size while its window's picture is held
- a scope in Fallout 4 magnifies in its glass alone in VR
- list Fallout 4 as seen in 3D and VR
- a Direct3D 9 backend with its own Present hook can leave out frames in VR
- Fallout: New Vegas draws the world once for each eye in 3D and VR
- New Vegas's scopes magnify only inside their glass in VR
- list Fallout: New Vegas as seen in 3D and VR
- the frame-rate unlock works in Fallout: New Vegas, flat, in 3D and in VR
- the Titanfall 2 campaign can be played in 3D and in VR
- list Titanfall 2 as seen in 3D and VR
- a Resident Evil game with HDR on says to turn it off for 3D and VR
- list Resident Evil 3 as seen in 3D and VR
- draw Kingdom Come: Deliverance II in 3D and VR, with a drawing of the world for each eye
- list Kingdom Come: Deliverance II as seen in 3D and VR
- list The Stanley Parable as seen in 3D and VR
- Unity 4 games that draw with Direct3D 9 can be played in 3D and in VR
- list Tesla Effect as seen in 3D and VR
- find what RoadCraft draws its views with, for 3D and VR
- draw RoadCraft's right eye as a second view of the same frame, for 3D and VR (not yet seen in the game)
- RoadCraft smooths edges its own way while both eyes are drawn, as an upscaler keeps one history
- RoadCraft's HUD marks are placed on the HUD's panel in VR (not yet seen in the game)
- list RoadCraft as seen in 3D and VR
- list Grand Theft Auto III - The Definitive Edition as seen in 3D and VR
- list Grand Theft Auto: Vice City - The Definitive Edition as seen in 3D and VR
- list Fallout 3 as seen in 3D and VR
- list Resident Evil 2 as seen in 3D and VR
- list High on Life as seen in 3D and VR
- how far you can aim to the side in VR before the view turns is a setting, 35 degrees unless changed
- the view in VR turns once you aim 15 degrees to the side, unless you set another angle
- name the sidebar switches Auto head tracking, 3D display and VR headset, and the ports Listen on port and Send to port
- the log says how high your head is in VR, and how far apart your eyes are
- What Remains of Edith Finch shows a dot in VR where you aim, so you can tell what you are about to pick up
- Zeepkist can be played from the driver's eyes
- the scripted headset can roll its head in a swing, and hold it up while it swings
- a VR setting raises your view by up to 30 cm in games you play on foot
- in Titanfall 2 in VR your eyes on foot are 12 cm higher, near a grown man's height
- posing a character's bones works in What Remains of Edith Finch's older Unreal engine
- what you read in What Remains of Edith Finch comes up to your eyes in VR
- Barbara's comic and Sam's photos come up to the middle of your view in Edith Finch in VR
- Molly's diary and Sam's letter to Kay come up to your eyes in Edith Finch in VR
- show Proton games in a VR headset on Linux through OpenXR

### Changed

- in VR, the Unity IL2CPP backend looks for a game's volume effects once every 5 seconds and not seven times
- with VR off, the Unity IL2CPP backend holds no mirror cameras and copies no text each frame
- the game no longer waits up to a second at its start for VR's own crosshair mover
- with VR and 3D off, Unreal games no longer look for a headset
- the VR key's thread finds out what game a process is once, and then only asks its package again
- 64-bit Source games hand their VR pictures to Direct3D 11 on the graphics card, not through memory
- an Unreal game makes the eyes' new picture at once when the headset asks for another size
- 3D in Minecraft no longer makes the game wait for the graphics card to draw the frame it is still in
- Skyrim's jobs start as soon as the second eye lets them in 3D and VR
- Unreal games with posed bones no longer read every bone twice once the bone order is known

### Fixed

- the free look marker goes on the Direct3D 11 or 12 overlay in Unity games, not the Direct3D 9 one
- the HUD is a layer of its own in 3D in URP and HDRP games on Unity 2021.2 and later
- a HUD drawn between two of the scene's cameras is a layer of its own in 3D
- put 3D right where a review found it wrong
- compile the older Unity host again, which had no type for a part of the screen
- put back the camera, its lights and split screen right in 3D
- the recenter key's centre is no longer replaced when a VR headset has just been put on
- the headset screen's shape is set as soon as SteamVR knows the picture's size, and not before
- a picture SteamVR refuses no longer keeps a restarted game off the headset
- the headset keeps a game's last picture while the game loads or is minimised
- the 3D settings go on naming the game in the headset while it has no window
- a SteamVR that does not answer no longer holds up Auto inject or closing HeadStart
- the games' folder gets no 3D settings file until 3D is turned on
- the recenter key's texts name a VR headset as well as the webcam
- say in the player's language that a game with another HeadStart version loaded needs a restart
- a reset in SteamVR while the headset is not tracked no longer takes the game's picture down
- a stall of SteamVR or the PC no longer counts as time the headset was worn
- the headset keeps showing a loading game that the list of games has let go of
- Auto webcam waits ten seconds after a VR headset lets go before it starts the webcam
- a game HeadStart has stopped for anti-cheat or TruckersMP leaves the VR headset
- a game no longer gets the headset's centre of an earlier one that had the same process id
- say so when the games go on being told that 3D is on after it was turned off
- say in the player's language that SteamVR does not answer and needs a restart
- the right eye is no longer black in an HDRP game whose camera has a rendering path of its own
- the right eye is no longer black in an HDRP game whose camera has a rendering path of its own
- what a camera stacked over another shows of the UI is in the right eye too
- Unity Mono games show the UI of a camera stacked over another in the right eye too
- Unity Mono games give 3D's graphics memory back when it is switched off, and STP no longer mixes the two eyes
- 3D outlives a stalled GPU, a swap chain made anew and being switched off mid-frame
- a HUD that blurs what is behind it finds the scene there on Direct3D 11 in 3D
- 3D switched off in a Direct3D 11 game gives its graphics memory back
- HeadStart does not offer 3D for Unreal Engine 3 games, which have none
- 3D in Unity IL2CPP games begins only once the game's LateUpdate has run
- in 3D, what a camera under the scene's draws as part of its picture has depth too
- on Direct3D 12, 3D frees its textures once it is switched off or the screen changes size
- in 3D, Unity IL2CPP games lose the first post-processing stack's TAA and motion blur as well
- 3D holds URP's STP upscaler off, which brings TAA back whatever the camera says
- 3D puts the game's render target and GL matrix back when measuring its UI's alpha throws
- a camera the game draws itself in its Update keeps this frame's head pose while 3D is on
- 3D says up front when a Unity build cannot list the cameras under a camera
- Unity Mono games on Direct3D 12 keep 3D's pictures until no frame on its way uses them
- switching 3D on in a Direct3D 11 game no longer shows a black frame
- 3D switched off in a Direct3D 11 Unreal game frees the HUD's layer
- a HUD that blurs what is behind it has the scene there in 3D when the back buffer is not of the eyes' format
- 3D on Direct3D 12 says why there is none when the next back buffer cannot be told
- a Present that only tests is not taken for a frame shown in 3D on Direct3D 12
- 3D leaves an engine setting alone that the player has changed since it was held
- 3D in an Unreal game waits for a window being resized to settle before it makes a picture for it
- 3D in an Unreal game comes back by itself after a menu or a load
- a menu that blurs the screen has the HUD and the darkening in the blur in 3D on Direct3D 11
- 3D on Direct3D 12 comes back after a film or a load that shows its pictures another way for long
- 3D on Direct3D 12 lets go of the game's picture when it is told to stop in every frame
- 3D in an Unreal game does not use a player object that the engine has thrown away
- an Unreal game that is flat for a while in 3D is not called a game without 3D
- a view worked out on a worker thread goes to the engine's own function while 3D is switched
- an Unreal game whose scene comes out wrong in 3D is given its own picture back
- 3D in an Unreal game is back within 30 s of closing a map or a scope that came out wrong in it
- 3D in an Unreal game goes on when the engine throws the eyes' picture away
- no black frame in 3D on Direct3D 12 when a menu without a scene is closed
- the log does not say that 3D is off in an Unreal game while a map is looked at
- an Unreal game in which another function is seen before CalcSceneView gets its 3D
- VR no longer leaves out every second picture where the runtime does not flush our Direct3D context
- a game's picture that is one pixel wide is refused by name in place of losing the VR session
- VR takes its centre only from a headset that is tracked
- a VR centre taken while the headset lay on a desk is taken once more when it is put on
- after a recentre in Virtual Desktop no picture stands where it was drawn before that
- VR gets out of a session that Virtual Desktop stopped showing without a word
- a texture that a camera draws for the scene is drawn before the scene for each eye in VR
- a game in the headset through OpenXR stays there while it loads, and the runtime is left alone without one
- a Unity game's vignette, colour fringes, depth of field and motion blur stay off in a VR headset after 3D has been drawn
- a Unity game with vsync on does not build its swap chain anew with every frame in a VR headset
- VR in a Unity game leaves the game's settings and cameras to the game, and one bad frame does not end it
- VR in a Unity game always lets go of the headset when it goes down, and says so when vsync still sets its pace
- 3D and VR start again in games on Unity before 2018, such as Painscreek
- a method that VR runs for each eye is no longer left out in a frame that is shown flat
- in VR, things outside the eye's own view keep casting their shadows into it
- in VR, PEAK's fog reaches the left edge of the left eye again
- after VR, a camera's second projection follows the game's zoom again in games like PEAK
- a method that VR runs for each eye runs once for every call the game made, also when the frame is not drawn for the eyes
- VR on Direct3D 12 stops and says why when it sees none of the game's frames go to the screen
- 3D's textures on Direct3D 12 are freed while VR is on, and not only once it is off
- after VR, a camera whose non-jittered projection already follows its projection is left alone
- the log says that VR goes without anti-aliasing in a Unity game only where the game had some
- in VR, Wobbly Life keeps its map and the rest of its HUD
- a camera that the game destroys while 3D or VR draws no longer turns 3D off, or leaves an eye's texture bound
- Gone Home and Return of the Obra Dinn keep head tracking when a game update breaks what draws them in 3D and VR
- Return of the Obra Dinn has the right depth on ultrawide screens, and in VR finds what the player looks at as it does flat
- in a frame VR shows flat, a method it runs for each eye sees the camera with the head's pose and the drawn field of view
- 3D's Direct3D 12 textures are let go of while VR is up in a Unity IL2CPP game
- VR gives back a camera's own culling matrix and non-jittered projection in every case in the Unity IL2CPP backend
- in VR, Unity 6's GPU Resident Drawer hears what moved for each eye in IL2CPP games too
- a profile's [vr] up goes before a [[camera_yaw]] gate in the Unity IL2CPP backend, as in the Mono one
- in VR, the pause menu of a URP game like Gang Beasts is on the panel and no longer drawn over each eye
- in VR, a crosshair on a canvas in the world is put out of the picture in the Unity IL2CPP backend
- VR names the game's renderer to the overlay before it asks for it on Direct3D 12 in the Unity IL2CPP backend
- in VR, a Unity IL2CPP game that clears what is bound as its camera starts no longer clears its HUD
- 3D no longer needs a place at the frame's start in the player loop in Unity IL2CPP games
- what waits to run for each eye is not cleared while it is being run
- the camera VR clears the screen with is destroyed once VR is off in Unity IL2CPP games
- after VR, a crosshair that the game moves on from where it is goes back to its own place in the Unity IL2CPP backend
- an Unreal game's frame limit of 59.94 comes back as 59.94, not 59, after 3D or VR
- RoboCop's aim dot follows the aim when no gun is drawn
- 3D and VR work in Deep Rock Galactic
- the headset's picture no longer stands still when VR comes up while one camera blends into another
- 3D no longer uses a second LocalPlayer that the engine has thrown away after VR could not keep it
- a frame for the headset never takes the place of one that is still on its way in an Unreal game
- the crosshair comes back when a step of VR throws in a Unity IL2CPP game
- a Unity IL2CPP game draws no eye once VR has failed in the game's own drawing for it
- 3D says it is off when what draws Obra Dinn or Gone Home for each eye fails to start
- split screens in half of a Unity game's picture stay flat in 3D
- Obra Dinn's own textures are given back when its camera goes while an eye is drawn
- in VR, a sky camera that hangs under the player's camera is drawn through each eye's lens
- in VR, HUD cameras that a URP game stacks over the scene draw once, on the HUD's panel
- in VR, a first person module has its own controls, body, sky and clouds
- a Unity IL2CPP game no longer crashes when HeadStart goes in while it is still starting
- 3D that has failed in a Unity game says so once, not in every frame
- hands and walls are no longer far out of the screen in first person in a game that is played from above
- signs and screens in the world stay in place when the head turns in an HDRP game
- in VR a Unity game's waypoints and names over heads are on what they mark
- a Unity IL2CPP game no longer crashes when head tracking fails before a frame was drawn in 3D
- a HUD on a camera of its own no longer disappears in VR, and canvases keep their depth at another field of view
- in VR a clean scope has the game's own view when the method runs inside a tracked one
- what a Unity game draws for its camera by name, such as Green Hell's grass, is in the right eye's 3D picture too
- what a profile turns off for VR stays off when the headset drops out for a moment
- a HUD camera that a profile names and that cannot be read is said in the log
- in VR an Unreal game's marks on things in the world are on what they mark
- a Unity player whose camera is switched off no longer keeps VR on the flat screen
- what a Unity game itself turns off while VR is on stays off after VR
- PEAK's binoculars no longer show a mask over the picture in VR
- a camera that a Unity game draws by hand can be a [camera] mirror and a [weapon] camera
- what the player holds in Gone Home moves with the world as the head turns
- reflections in a Unity game with the old post-processing stack are in the right place for each eye
- a crosshair on a canvas in the world is found again after the game's cameras change
- Below Zero's beacons stay on what they mark as the head turns
- clouds in a Unity game are in the same place in the sky for each eye in VR
- in VR an older Unreal game's marks on things in the world are on what they mark
- both eyes see the same waves in Subnautica and Below Zero
- the app takes a profile whose [stereo] section has the newer keys, which only the backends read
- in VR an Unreal game with vsync on keeps up with the headset
- a Unity game's marks on the HUD go where the player's own field of view shows what they mark
- in VR each eye sees what the head carries from its own side
- in VR a HUD on the player's own camera is full size in games that hold the head's view between frames
- Outer Wilds' marks on the ship, the scout and the log's entries stay on them when the head turns
- 3D and VR work out the picture format in Unreal 5.8
- a game's own V-Sync and frame limit settings still work after VR in older Unreal games
- VR goes on in an older Unreal game whose frame limit and V-Sync cannot be read yet
- hiding the player's own head in first person can no longer read a freed renderer in an IL2CPP game
- Viewfinder's put-away camera and photos no longer show when the head turns down
- Outer Wilds' marks stay on the ship when the player sets a field of view
- 3D and VR no longer crash an IL2CPP game on Unity 6
- an Unreal game whose engine is just making an object as HeadStart looks no longer goes without it
- leaving VR no longer makes the graphics card fault while the game is busy
- an IL2CPP game on Unity 6 no longer crashes as VR makes its Direct3D 12 textures
- in 3D the right eye gets its own picture from a camera that draws into a texture
- in 3D the fog and sky cameras turn with the head where a module draws the scene by hand
- in 3D the cameras that draw into textures keep their temporal effects apart and count as no background
- an Unreal 5.7 game's call to the renderer and what its arrays hold are found
- head tracking starts in Ghostrunner again
- in 3D and VR a level that loads on a new Direct3D 12 swap chain no longer takes the game down
- in Unreal 4 and 5 both eyes have the same exposure in 3D and VR
- light shafts are off in VR in Unreal 4 and 5 games
- 3D and VR come on in Unreal games that fill the engine fields we used to borrow
- an Unreal game on Direct3D 12 could end when 3D or VR came on
- leave headset centering to OpenXR and SteamVR and keep the recenter key for the webcam
- follow the game's pitch in VR and keep the reticle five metres along the aim direction
- show the game cursor in VR and mirror the left eye on the monitor
- turn around world up in VR when the game camera points up or down
- match VR reticle depth to the target and fade it at close range
- a VR headset's HUD panel leaves out the black bars an Unreal 3 game paints round its picture
- Direct3D 9 games come up in 3D and VR at 100% display scaling and in full screen
- the black bars stay off the HUD panel at sizes where the picture ends within a pixel, and on Direct3D 12
- let a Unity game's image effects see the camera turned as it drew, so sun rays come from the sun
- build The Forest's VR at 2.5 units to a metre, so the player is no longer a giant
- stop Unity 5.6 games crashing as they close from full screen on a scaled display
- stop older Unity games crashing at launch when HeadStart gets in before their Mono runtime
- give Unity's window its DPI messages back when a game calls its quit off
- keep Unity motion blurs, clean scopes and failed effects right while image effects see the turned camera
- turn off Unreal Engine 3 games' motion blur and film grain while the headset's picture is drawn
- put an Unreal Engine 3 effect's strength back only while the effect is still there
- Play passes the player's own launch options on when it starts a game with a renderer of its choice
- the headset speaks only of a game on a renderer VR does not work with, and once
- turn off Unity games' own motion blur while both eyes are drawn
- keep one reticle in The Ascent in VR and leave the objective marker on its target
- stop Subnautica 2 hanging when you leave play with VR up
- draw the haze around a lamp through each eye's own lens in the headset
- leave black bars off the HUD panel when Mirror's Edge's brightness slider lifts them to grey
- Direct3D 9 games with vsync on are not held to the monitor's frame rate in VR
- Unreal Engine 3's own frame rate limit is lifted while VR is up
- head tracking loads in BioShock Infinite's build of November 2026
- BioShock Infinite's crosshair is found in its build of November 2026, and a missing one no longer stops head tracking
- draw ABZU's fish wherever the player looks in VR, not only where the game's camera points
- put the eyes' frustum only into views of games that cull by them, and keep a far plane
- stop The Outer Worlds' left eye flickering in VR
- read an Unreal view in pieces before the eyes' frustum goes into it, and write back only the frustum
- copy an Unreal viewport that begins a block of memory, where 3D and VR stayed off for want of the word before it
- a missing line check no longer stops head tracking in Unreal Engine 3 games
- a mod's OpenGL pictures are checked before they reach the headset, and the ordinary picture reaches SteamVR's screen too
- a HUD that a slow game laid out many frames ago does not cost the headset its picture
- a HUD laid out from a view HeadStart has forgotten no longer leaves the whole picture out of the headset
- the VR key works at once in a game switched to from one that could not be read
- keep Below Zero's vehicles in front of the player in the headset
- leave the player's own backpack out of The Forest in the headset
- turn the headset's view with benches and ridden creatures in Subnautica and Below Zero too
- the scene no longer shows beside a scope's black when the head is turned
- the black beside a scope comes back when the game clears its panel
- keep the player's body ahead of the view after getting off a vehicle with the mouse turned aside
- Eternal Afternoon no longer looks nearly twice too large in the headset
- a game's picture that is done just after the headset looks for it is shown in that frame instead of being thrown away
- a burst of missed frames does not end the wait for a game's picture, and the log's count of pictures holds for slow games and across breaks
- the wait for a game's picture is judged only by frames that have one to come, and no count goes over a break in the session
- look for The Ascent's other crosshair at once when the player changes between mouse and pad in VR
- draw no second mark in The Ascent in VR with first person off
- turn the engine's depth of field off while VR is up
- always give the game back the place of hands that VR draws larger
- leave hands that have collision as the game draws them in VR
- keep all of the hands small in VR once one part of them has had collision
- draw Ghostrunner's hands and sword at life size in VR
- hide High on Life's own crosshair in VR, where it stayed in the middle of the HUD panel
- show the glowing parts of a game's HUD in VR over a bright scene
- refuse a profile that hides the game's crosshair in VR with nothing of ours in its place
- mark where the shot lands in The Ascent in VR with first person off
- keep The Ascent's mark on the shot after a walk without firing
- keep Outer Wilds' ship in front of the player in the headset
- what is seen in a scope in VR is as bright as the world round it in Unreal 4 and 5 games
- a scope that cannot be drawn in VR no longer takes the headset picture away in Unity games
- what the player put down stays in sight in a VR scope, and the scope's camera goes when VR ends in Unreal 4 and 5 games
- a VR scope is drawn at the game's own gamma in Unreal 4 and 5 games
- a VR scope is left out in Unity games on HDRP, where it would change the eyes' exposure
- a VR scope in a Unity game never shows an old picture, and one that fails in an IL2CPP game leaves the headset's picture alone
- put The Ascent's gun back to its own start point even when a call throws
- leave the lens dirt out of the bloom in the headset
- ABZU's first person comes back facing the diver after a scene, and waits out a bad frame
- RoboCop's people stay in view at the sides of a headset
- ABZU's Camera Pitch option turns the look stick too in first person, not only the mouse
- keep the character's head in its shadow and mirrors on Unreal builds without a per-player hidden list
- ABZU's keys strafe in air pockets and at the surface in first person, where they turned the view
- ABZU's first person keeps the diver's head in its shadow, stays out of walls, and gives way only to a scene that is drawn
- hold ABZU's eye off walls by 5 cm in first person, with the near plane at 2 cm, so the view stays at the head on the floor
- walking backwards in ABZU's air pockets does not set off the game's quick turn in first person
- ABZU's first-person view no longer swings when the game takes the walking diver over
- keep both eyes of flat 3D out of walls in ABZU's first person, and leave room for a wide field of view
- keep the eye out of the rocks in ABZU's first person by their own triangles
- no more black band across the view in ABZU's first person
- ABZU's first-person view turns with the diver again when a scene takes it after a walk in an air pocket
- hold ABZU's first-person eye further off walls for a player with a wide field of view on a wide screen
- both eyes and the HUD keep their size in an Unreal 3 game that was given a lower resolution
- an Unreal 3 game that ends its scene in the window's own picture gets its round glass too
- the round glass in a VR headset goes away when Outlast's camcorder is zoomed all the way out
- smudges on the camera's lens stay out of the bloom in a headset in PEAK, Green Hell, Risk of Rain 2, Shipbreaker and Painscreek
- VR follows the player's vsync setting in What Remains of Edith Finch and The Vanishing of Ethan Carter too
- What Remains of Edith Finch draws 90 pictures a second in VR, up from 11 to 18
- Painscreek and Firewatch no longer darken the edges or add coloured outlines in a headset
- High on Life no longer crashes when a level loads with 3D or VR on
- games' own depth of field no longer blurs the picture inside a headset
- Voices of the Void's tutorial is flat in 3D and on the headset's flat screen in VR
- the log no longer says R.E.P.O.'s picture is flat in a headset that is shown both eyes
- give the sky the same light in both eyes in Left 4 Dead 2, and keep a camera drawn inside a frame from taking the second eye's place
- draw both eyes in 64-bit Garry's Mod, whose RenderView was read as taking one argument more than it does
- take the material system's call queue that is for others, and none where more than one could be it
- draw both eyes of a Source game without writing any of its settings
- hook a Source game for 3D and VR only once they are switched on, and never on someone else's server
- a level look through a portal in the floor is no longer taken for a reflection in water in VR
- take our view off a Source engine's stack after it jumps out of listing the world, and list only on the game's thread
- a Source game with 3D and VR off runs as it did before it had them
- Green Hell's shadows no longer have different dots in each eye in a VR headset
- Green Hell's bushes near the player are no longer doubled in a VR headset
- the VR tests compile in the Unity IL2CPP backend's build, which does not define UNICODE
- YAPYAP no longer darkens the edges of each eye's picture in a VR headset
- a reader of YAPYAP's darkened edges that throws no longer leaves them at 0
- Zeepkist's sky no longer has a faint box in each eye in 3D and VR
- copies into an antialiased picture, and a frame left half way, come out right when each eye is drawn at the headset's size
- a Direct3D 9Ex game that loses its device is known to have lost it
- a graphics card that never finishes a shared VR picture no longer holds the game, and 32-bit Source games ask to share too
- a teammate's glow behind a wall is an outline in both eyes in Left 4 Dead 2
- the third strike in Left 4 Dead 2 no longer blurs one eye where the other is sharp in VR
- the log says a Direct3D 9 game's pictures stay on the graphics card only once one has
- the slider sends where a drag had come to when it goes away in the middle of it
- Automatic VR resolution no longer shrinks a game the processor holds up, and lives through hitches, lost sessions and missing counters
- Automatic VR resolution rests after a size that did not help, and leaves no game small or at half its rate for good
- a game in front that has no picture no longer takes the headset from one that has
- a game in front that takes its picture back for a moment, as for a new resolution, keeps the headset
- a game that hung and then crashes, or one that closes, leaves the headset to the other game at once
- Automatic VR resolution leaves Project Zomboid alone also where it was running before HeadStart had read its packages
- the reticle's picture is let go of on the graphics card after each frame in VR, as the others are
- 3D and VR come on in an Unreal game that has no free memory near its own code
- both eyes look like flat play in 3D and VR in Hogwarts Legacy
- a game's zoom picture stays off the headset also where its crosshair's quick info is not found
- fog in The Forest, Outer Wilds, Firewatch and Tacoma goes by each eye's own lens in a headset
- ambient shadows go by each eye's own lens in a headset, in Green Hell, Painscreek, PEAK, The Forest, Tacoma, Pathologic 2 and Valheim
- a wall that only one eye saw lit in Black Mesa in VR is lit in both
- the truck simulators' 3D and VR are left to the closing process, not taken down after its threads are gone
- Euro Truck Simulator 2's world fills each eye in 3D also where the window's size is no multiple of eight
- Portal's blue and orange reticle is round the aim dot in the headset, not on the HUD panel
- the untextured arm behind Portal's gun is left out in the headset
- the markers over things in Hogwarts Legacy stand on them in VR
- a game's own crosshair no longer stands beside HeadStart's in VR where it is a Scaleform movie or a 2D quad
- The Outer Worlds' rifle scope no longer lays its frame over both eyes in VR
- a game's own crosshair no longer stands beside HeadStart's in VR where it is a HUD texture or placed by a screen position
- 3D and VR no longer lose the HUD or the picture when Direct3D 11 moves its functions
- head tracking stays in Minecraft where the patches for 3D could not be written
- each Vulkan frame has its whole time to come back from Direct3D, also behind a slow one
- spectators have an aim mark in Minecraft's VR only where the game has a crosshair
- Minecraft no longer crashes in the graphics driver when its window is resized in 3D
- 3D and VR are refused at once in Minecraft 26.3, which cannot share its pictures
- Skyrim and Fallout 4 have their own camera back when an eye cannot be drawn, and VR's end is noticed in menus
- a VR size that keeps changing does not have Skyrim or Fallout 4 make all their pictures anew each time
- Skyrim lets go of its old pictures when a headset changes the size it draws at
- Skyrim lets go of a picture only compute shaders draw into as well when a headset changes its size
- Skyrim's sky is endlessly far off in 3D and VR, and not a dome a few metres round the player
- each eye has its own volumetric light in Skyrim, so a shaft of light is not mixed with the other eye's
- Skyrim draws at the headset's size again, and is not left with a freed picture when the size changes
- a headset size that Direct3D refuses no longer leaves the game drawing at the size before it for good
- Skyrim and Fallout 4 keep 3D without the parts of it that are not found, and get everything back when it goes off
- Automatic VR resolution leaves Skyrim at full size, as the game keeps about 0.15 GB each time its pictures change size
- Skyrim no longer keeps old shadow maps and cube maps in memory each time its pictures change size
- Skyrim's menus and HUD fill the headset's picture instead of a window-sized corner of it
- Skyrim no longer hangs in 3D and VR when loose things are hit or picked up
- Fallout 4's 3D shows two eyes instead of one stale picture twice
- both eyes in Fallout 4 draw what one search found, with the HUD over them
- mend what a review found in the Creation backend's 3D and VR
- SnowRunner's ground stays drawn through a quick turn of the head in VR, and the sky no longer puts lens spots on both eyes
- SnowRunner's own camera, lens and picture size come back after a menu or an error in VR
- SnowRunner's own lens is known before an eye's is on its camera in VR, so the picture has the right shape after a menu
- a HUD drawn on the engine's canvas is laid out for its panel in VR and not for the headset's eye
- Unreal games no longer crash in 3D and VR near a fire whose particles give light
- a scope or camcorder raised before VR starts gets its round glass in Unreal games
- stop asking the RE Engine for a scene drawn into a 16 x 16 picture
- Resident Evil 7 no longer crashes in 3D, and each eye gets its own picture with real depth
- Resident Evil 7's anti-aliasing no longer leaves halos and blotches in the headset
- the marks over things in Resident Evil 7 are placed for the shape of the HUD's panel in VR
- Resident Evil 7 is as bright in both eyes as its flat picture
- mend what a review found in the RE Engine's 3D and VR
- Resident Evil 7 shows one mouse pointer in 3D and VR, not two
- 3D and VR in Resident Evil 7 are no longer darker than flat near a bright window
- Not a Hero no longer crashes in 3D and VR when its visor is drawn
- Resident Evil 7's crosshair knows how far away the shot lands
- Resident Evil 7's own picture has its own lens again when 3D goes flat for a moment
- a VR player sees Resident Evil 7 as a flat screen while its frames cannot be followed
- Not a Hero's visor is seen in both eyes in 3D and VR
- Resident Evil 7's HUD meshes that belong in the scene stay in their own eye's scene
- starting 3D or VR in Resident Evil 7 no longer risks a crash in the frame that makes the right eye's layer
- a dropped frame or two no longer throws the player out of Resident Evil 7 in VR and back
- Dead Island 2 stays in 3D and VR, its right eye is lit and its HUD is drawn
- in VR the aiming mark in the GTA Trilogy games is where the gun's crosshair is, not at the middle of the view
- San Andreas's sniper scope zooms in a round glass in VR and not in the whole view
- Fallout 4 no longer ends on the first VR frame
- Fallout 4's menus, HUD and Pip-Boy fill the headset's picture instead of a window-sized corner of it
- the whole Pip-Boy is in view in Fallout 4 in VR, and the mouse pointer is where the menus are
- Fallout 4's menus move and take keys and clicks in VR
- each eye has its own anti-aliasing history in Fallout 4
- picking under the pointer in Fallout 4 waits for a change of the window's size to finish
- the chances to hit in VATS lie on the parts they are for in Fallout 4 in VR
- a Direct3D 9 game whose screen has no alpha is shown in a headset
- the second eye of New Vegas has its effects and the HUD is drawn
- Windows' own pointer stays off New Vegas's picture in 3D and VR
- a trader's goods and the other menus of a conversation are flat in VR in New Vegas
- New Vegas in VR turns the character's head, says why the picture is flat, and keeps the game's scope where there is no glass
- put on again, the headset faces where the player does by then in New Vegas
- the menus over a conversation in New Vegas give the reason every other menu gives
- no aim mark is on whoever the player talks to in New Vegas in VR
- the edges a game sets as VR goes off are not put back to older ones
- in VR Fallout 4's power armor dashboard and Pip-Boy keep their shape, and a click lands where the pointer is drawn
- in VR the shade over the picture in VATS covers all of it
- in VR the backgrounds behind Fallout 4's VATS labels and key hints are behind their text again
- the chances to hit in VATS stay on their parts in VR when the camera moves while a frame is being drawn
- the edges the game sets as VR goes off in VATS are not put back to older ones, also after the last change to it
- in VR New Vegas no longer uses the way the player faced before a menu, or before the headset was off
- a Direct3D 9 Reset that fails is written to the log with its error, once each time the result changes
- first person hides the player's head from both eyes in the RE Engine's 3D and VR
- Resident Evil 3's menus and HUD are drawn in 3D and VR
- what shows through a dark menu in 3D is as bright as flat in the RE Engine's games
- 3D in Resident Evil 3 keeps the game's bars and its HUD on screens narrower than 16:9
- a Resident Evil game's log says when its HUD is never found in 3D
- Resident Evil 3's reticle is where the bullet lands beside walls that only stop the player
- Resident Evil's full width 3D window is drawn with a flipped swap chain
- put away Kingdom Come: Deliverance II's own crosshair dot in VR, where each eye has a mark on the aim
- Kingdom Come II no longer crashes in 3D and VR when the right eye has more fogged particles than the left
- in VR Kingdom Come II's left eye sees what is behind a door that is opened after the headset came on
- Kingdom Come II in VR no longer runs at less than half its speed, and the left eye still sees through a door opened later
- RoadCraft's two eyes go in, each goes on from where it was itself, and a stage that fails says why and leaves one eye
- RoadCraft gives back the pictures of an eye when 3D or VR goes off or the size changes
- RoadCraft no longer hangs the graphics card as 3D comes on, by leaving its shadow measure out for two eyes (not yet seen in the game)
- RoadCraft's right eye is not drawn once 3D is refused, and an eye of a headset's size gets its own light buffers and finishing picture
- RoadCraft's eyes keep their own clouds between frames, so VR no longer crashes as its pictures replace 3D's, and an eye fills the picture an upscaler would have (not yet seen in the game)
- each of RoadCraft's eyes keeps all its pictures of the last frame to itself, and they are forgotten when the game makes its pictures anew (not yet seen in the game)
- RoadCraft's eyes are smoothed at their own size, and going from 3D to VR no longer hangs the game
- both of RoadCraft's eyes keep the sun's shadows
- RoadCraft's two eyes no longer draw into each other's pictures
- RoadCraft notices pictures made anew while one eye is drawn, and an eye never takes over the other's pictures
- RoadCraft's eyes can be cleared once the headset has them
- RoadCraft's right eye gets the sun, the cab and all of the ground
- the sun casts shadows in RoadCraft's right eye, and trees that the left eye cannot see are there
- a tree the left eye cannot see is never hidden from RoadCraft's right eye
- RoadCraft's HUD thread no longer draws while an eye is being drawn
- RoadCraft's place markers are put on the HUD's panel in VR
- RoadCraft's cabs are lit in 3D and VR, by sorting the lights at the size each eye is drawn at
- a place marker in RoadCraft in VR never reads a camera that is half written
- in RoadCraft in 3D and VR, trucks and other moving things are no longer black in the right eye
- RoadCraft no longer crashes when its window or resolution changes while 3D or VR is on
- changing the upscaler or frame generation in RoadCraft's options no longer crashes it once 3D or VR has been on
- in VR GTA III's and Vice City's scopes zoom in a round glass, and Vice City's laser dot no longer covers it
- bullet holes in the GTA Trilogy are drawn in both eyes in 3D and VR, not in the right one alone
- discovery finds the end of a frame and the scope's flag in optimised Gamebryo code as well
- find the step that draws a frame in Fallout 3, where each way draws the world through a function of its own
- draw Fallout 3's frame for each eye through its two ways to draw the world, which its own frame calls past the step
- refuse 3D in a Gamebryo game when a caller of its world drawing cannot be read, or the renderer is no longer in its register
- Fallout 3's HUD timer no longer holds the unlocked frame rate, and its slow motion eases at the same speed at any frame rate
- Resident Evil 2's reticle is where the shot lands when something only the player bumps into stands in the way
- Resident Evil 2's prompt icons stay on their objects in first person when the head turns
- Resident Evil 2, 3 and 7 turn ray tracing off while 3D or VR is on, as both eyes lost the light that bounces off walls
- High on Life no longer crashes when two eyes see new parts of a level
- High on Life's crosshair stays on the shot when you lean
- Titanfall 2's Titan cockpit turns with the headset in VR, so you look out of it and not round the inside of it
- the gun in Fallout 3 and New Vegas no longer turns twice as far as the head in VR
- your shadow keeps its head in first person in Unity games
- the camera follows your character again in Wobbly Life, in VR and flat
- sit higher in first person in Wobbly Life, so a driver sees the road over the dashboard
- hair and glasses turn with the head in Hogwarts Legacy, in VR and flat
- rooms and groups of objects no longer vanish off to the side in VR in Fallout New Vegas and Fallout 3
- cutscenes in Resident Evil 2 and 3 no longer throw you about in VR, they play on a flat screen
- in a headset whose eyes point outwards, Unity games take the head's direction from between the eyes
- your character's head turns with yours in VR in Unity games, PEAK among them
- Fallout 3 and New Vegas run fullscreen in a borderless window, so Alt+Tab works
- Fallout 4 no longer flickers flat in VR when the next frame's camera is placed early
- lamps light the right eye too in Fallout 4, in VR and 3D
- lamps light all of the headset's picture in Fallout 4
- cutscenes play on a flat screen in VR in every game, and no longer throw you about with their camera
- walls and furniture no longer go missing at the edges of the view in VR in Cyberpunk 2077
- the headset no longer freezes or starts over and over while Cyberpunk 2077 loads
- the quest markers in Dead Island 2 stay on their objects in VR when the mouse moves the aim
- Automatic resolution in VR never draws a game at less than 80% of what the headset asks for
- your arms and body stay solid in first person in Wobbly Life
- your eyes are above your neck in VR in Subnautica: Below Zero, and your body is whole when you look down
- Portal's reticle in VR stays upright when you tilt your head, and is smaller on things further away
- shots in High on Life land on the aim mark in VR, not just below it
- What Remains of Edith Finch no longer drops to a few pictures a second in VR in some rooms
- blood and other full-screen effects fill the view in VR in Kingdom Come: Deliverance II
- the mouse reaches all of the menus in Cyberpunk 2077 in VR
- the ground and walls no longer smear in Cyberpunk 2077 in VR when you turn your head
- Zeepkist's buttons keep their text in VR and 3D, and no pale rectangle hangs in the view
- Unreal games no longer stay on a flat screen in VR for good after losing 3D once, as Tiny Tina's Wonderlands did
- Unreal games only take the viewport's own Draw again after 3D is lost, and the log says each time it is lost
- the clouds in Subnautica: Below Zero no longer tear into stripes in VR when you turn or roll your head
- Henry's chest and arms are no longer cut open when you look down in Firewatch in VR
- Wobbly Life's world is life size in VR
- shots land on the reticle in first person in Resident Evil 2 and 3, and it no longer stops in empty air
- walls and vehicles in the shade no longer turn black near the middle of one eye in Cyberpunk 2077 in VR
- a running game HeadStart learns is played from a seat no longer gets the raised view
- the aim mark in VR in Cyberpunk 2077 sits on the people, vehicles and props you aim at
- you look out from V's own eyes in Cyberpunk 2077 in VR while V stands, not from the neck
- the raised view no longer ends up inside a ceiling just over V's head in Cyberpunk 2077 in VR
- leaning at a wall in Titanfall 2 in VR no longer shows what is behind it
- in Titanfall 2 in VR the near plane only comes in as you lean, and depth of field knows about it
- what you hold in Edith Finch in VR stays before your eyes when you set your view higher
- letters and books in Edith Finch in VR no longer jump when a frame is slow or you go from one to another
- what you hold in Edith Finch in VR is let go as soon as the game attaches it to something or physics moves it
- the Cyberpunk backend builds on Linux again, where a struct and a function shared the name Stop
- walls and far buildings in Cyberpunk 2077 no longer vanish in a VR headset with a wide view
- the app builds on Linux without warnings about code only Windows uses
- use the Proton game's Vulkan drivers and display credentials when starting VR
- list the Project Zomboid dev build in VR and 3D without changing the released game
- copy only the full-resolution Cyberpunk HUD so Proton can render both eyes
- link the Proton VR helper with its own C++ runtime for OpenXR
- tell players when a native Linux game needs Proton for VR
- dismiss the SteamVR dashboard when it takes focus as a Proton game enters VR
- dismiss the Steam game overlay if it immediately reopens the dashboard on Proton
- check for the current game’s Steam theater when VR starts without input focus
- move the flat game screen back to the SteamVR dashboard if theater starts after Steam Link reconnects
- keep Green Hell’s VR reticle visible when the aim hits the player or a nearby object
- select Steam’s desktop launch option when HeadStart provides immersive VR
- load Project Zomboid’s Java mod with the game’s Linux process ID and Proton paths
- send OpenGL frames to the headset when Proton lacks Direct3D texture sharing

### Other

- revert: a Present that only tests is not taken for a frame shown in 3D on Direct3D 12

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
