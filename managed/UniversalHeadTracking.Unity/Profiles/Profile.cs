// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System.Collections.Generic;

namespace UniversalHeadTracking.Unity.Profiles
{
    public sealed partial class Profile
    {
        /// <summary>[game] engine for this backend; profiles live in &lt;backend&gt;\profiles.</summary>
        public const string Engine = "unity";

        public string Source = "engine defaults";
        public string Name = "";
        public List<string> Exes = new List<string>();
        /// <summary>[game] product (the exe's ProductName) and files (paths from the exe's folder that must all be there), for games that share an exe name.</summary>
        public string Product = "";
        public List<string> Files = new List<string>();
        /// <summary>
        /// [game] anticheat: the anti-cheat the game was found to have, names from AntiCheats.
        /// Empty: checked, and none. Null (no key): counts as anti-cheat, so pvp gates hold.
        /// </summary>
        public List<string> AntiCheat;
        /// <summary>The [[gate]]s marked pvp taken out because AntiCheat is empty.</summary>
        public int PvpGatesLifted;

        /// <summary>The names [game] anticheat takes; the native readers (native/common/src/profile_shared.h kAntiCheats) and Headstart (crates/headstart-core/src/catalog.rs ANTICHEATS) keep the same list.</summary>
        public static readonly string[] AntiCheats =
            { "eac", "battleye", "vac", "punkbuster", "fairfight", "ea", "ricochet", "vanguard", "gameguard", "xigncode", "other" };

        /// <summary>Whether a gate marked pvp holds: everywhere but a game recorded as having no anti-cheat.</summary>
        public bool PvpGatesHold => AntiCheat == null || AntiCheat.Count > 0;

        /// <summary>
        /// Why the backend does not load for a game whose [game] anticheat names eac or battleye, or null
        /// when it may. Head tracking never runs in those games, PvP or not; Headstart's auto mode refuses the
        /// same two by their files (crates/headstart-core/src/engine.rs anticheat). Checked on the profile
        /// Load chooses, not in Parse, so reading every profile does not stop other games. The native
        /// readers say the same (native/common/src/profile_shared.h RefusedAntiCheat). A profile with
        /// [game.no_anticheat] is refused here too: the check that the game was started without its
        /// anti-cheat and none runs (native/common/src/anticheat_guard.h) is only in the native backends.
        /// </summary>
        public string RefusedAntiCheat
        {
            get
            {
                if (AntiCheat == null) return null;
                foreach (string name in AntiCheat)
                {
                    string named = name == "eac" ? "Easy Anti-Cheat" : name == "battleye" ? "BattlEye" : null;
                    if (named != null)
                        return "[game] anticheat says the game has " + named +
                            ", and head tracking never runs in a game with Easy Anti-Cheat or BattlEye";
                }
                return null;
            }
        }

        public bool CursorGate = true;
        public List<MemberPath> CursorUnless = new List<MemberPath>();
        public bool PausedGate = true;
        /// <summary>Scene names that hold the pose off, matched as substrings without case.</summary>
        public List<string> Scenes = new List<string>(DefaultScenes);
        public List<Gate> Gates = new List<Gate>();
        public List<PoseScale> Scales = new List<PoseScale>();
        /// <summary>[[camera_yaw]]: while one holds, the head's yaw turns about the camera's own up whatever the yaw mode says.</summary>
        public List<Gate> CameraYaw = new List<Gate>();
        public PlayersSection Players;

        public CameraSection Camera = new CameraSection();
        public ApplySection Apply = new ApplySection();
        public AimSection Aim = new AimSection();
        public ReticleSection Reticle;
        public CollisionSection Collision = new CollisionSection();
        public ZoomSection Zoom = new ZoomSection();
        public List<Follow> Follows = new List<Follow>();
        /// <summary>[[follow]] multiplier, the game's LightMultiplier default; null leaves it to Defaults.ini.</summary>
        public double? LightMultiplier;
        public AdsSection Ads;
        public WeaponSection Weapon;
        /// <summary>[absent] ads: what the game lacks that would put sights up, for a profile with no [ads]; null when it does not say.
        /// Every shipped profile gives one or the other (crates/headstart-core/src/catalog.rs).</summary>
        public string AdsAbsent;
        public bool PositionOnHorizon = true;
        public PositionLimits Limits = new PositionLimits();
        /// <summary>[view] yaw_mode: world or camera yaw for this game whatever the config says; null leaves it to the config and the yaw key.</summary>
        public bool? WorldSpaceYaw;

        /// <summary>Why the player cannot be inside this game with a VR headset on, or null: one camera is drawn for them, and it has to be known which way is up.</summary>
        public string NoInside => Players != null ? "it draws for several players"
            : WorldSpaceYaw == false && !Vr.UpGiven ? "its profile does not say which way is up for them ([vr] up, with [view] yaw_mode = \"camera\")"
            : null;
        /// <summary>[view] keep_game_fov: why the game is drawn at its own field of view whatever GameFov says
        /// (native/common/src/profile_shared.h ReadKeepGameFov); null lets GameFov apply.</summary>
        public string KeepGameFov;
        public AxesSection Axes = new AxesSection();
        public HotkeysSection Hotkeys = new HotkeysSection();
        public HeadSection Head = new HeadSection();
        public List<Scope> Scopes = new List<Scope>();
        public HideSection Hide;
        public WidescreenSection Widescreen;
        public StereoSection Stereo = new StereoSection();
        public VrSection Vr = new VrSection();
        public FirstPersonSection FirstPerson;
        public OnlineSection Online;
        public BackdropSection Backdrop;
        public List<ModuleEntry> Modules = new List<ModuleEntry>();

        public static readonly string[] DefaultScenes = { "menu", "title", "splash", "intro", "credit", "loading", "boot" };
    }
}
