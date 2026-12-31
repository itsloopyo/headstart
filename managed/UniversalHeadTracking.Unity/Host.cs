// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections;
using System.Collections.Generic;
using System.IO;
using System.Runtime.CompilerServices;
using CameraUnlock.Core.Ads;
using CameraUnlock.Core.Config;
using CameraUnlock.Core.Processing;
using CameraUnlock.Core.Protocol;
using CameraUnlock.Core.Tracking;
using UniversalHeadTracking.Unity.Pose;
using UniversalHeadTracking.Unity.Profiles;
using UniversalHeadTracking.Unity.Runtime;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// The backend's runtime, on a hidden GameObject of its own that outlives scene loads.
    /// Each frame: resolve the camera, ask the gates, run the tracker session, shape the pose
    /// (ease, sights, zoom, state scales, lean collision), hand it to the rig to draw, and keep
    /// the aim, the body and the modules in step. With [players] every local player's camera
    /// gets its own tracker and rig, its own [[gate]]s read on its item ($item) and, with a
    /// [first_person] body on $item, its own first person; aim, body, follows and modules are
    /// player one's. A scene load that destroys this object is undone by <see cref="Entry"/>,
    /// which builds a new one on the next frame.
    /// </summary>
    public sealed partial class Host : MonoBehaviour, IPathRoots
    {
        public static Host Instance { get; private set; }

        /// <summary>The camera must have held still this long after a change before the pose goes on.</summary>
        private const float CameraSettleSeconds = 1.5f;
        /// <summary>How fast a [[scale]] eases in and out, per second (the Outer Wilds mod's dialogue fade).</summary>
        private const float ScaleEaseRate = 3f;

        private static string _backendDir;
        private static string _settingsPath;
        private static string _exePath;
        // One receiver per player for the life of the process: a rebuilt host keeps the ports.
        private static readonly Dictionary<int, OpenTrackReceiver> Receivers = new Dictionary<int, OpenTrackReceiver>();
        private static Settings _settings;
        private static Profile _profile;

        private sealed class Player
        {
            public int Index;
            public OpenTrackReceiver Receiver;
            public FreshFor Source;
            public TrackingProcessor Rotation;
            public PositionProcessor Position;
            public HeadTrackingSession Session;
            public CameraRig Rig;
            public readonly PoseShaper Shaper = new PoseShaper();
            public LeanCollision Lean;
            public float CameraSince;
            public bool WasReceiving;
            /// <summary>Player one's is the host's aim; another player's only with [players] reticle.</summary>
            public Aim Aim;
            /// <summary>[players] reticle as read on this player's item at the last assignment.</summary>
            public GameObject Reticle;
            /// <summary>Why the [[gate]]s read on this player's item ($item) hold its view, or null.</summary>
            public string ItemBlocked;
            /// <summary>Why those gates hold its first person, which takes the cutscene gates its own way.</summary>
            public string ItemBlockedFirstPerson;
            public bool WasFirstPerson;
            /// <summary>The [players] item the player had at the last assignment.</summary>
            public object Item;
            public string Label => Index == 0 ? "" : "player " + (Index + 1) + ": ";
        }

        private readonly List<Player> _players = new List<Player>();
        private TypeIndex _types;
        private CameraRig _rig;
        // [zoom] base as last read in play, for GameFov's base while a gate holds (0 when none read).
        private double _settingFovBase;
        private Gates _gates;
        private Aim _aim;
        private readonly AimHold _hold = new AimHold(Log.Line);
        private Body _body;
        private Online _online;
        private Widescreen _widescreen;
        private Scopes _scopes;
        private readonly ImageEffects _imageEffects = new ImageEffects();
        private FirstPersonControls _controls;
        private FirstPersonHolds _holds;
        private FirstPersonItemHolds _itemHolds;
        private Stereo _stereo;
        // [stereo] without and [vr] without.
        private TurnedOff _without, _withoutInside;
        private UnderGlass _underGlass;
        private SceneEffects _sceneEffects;
        private PerEye _perEye;
        private EyeHolds _eyeHolds;
        private Vr _vr;
#if UHT_DEV_INPUT
        private DevCalls _devCalls;
#endif
        private bool _endOfFrame;
        // The game is in play this frame: no gate holds the view, a tracker or none.
        private bool _inPlay;
        // The scene's cameras are drawing by hand for the eyes of a headset.
        private bool _drawsEyes;
        // Made once, a rebuilt host included, and made again when an edit changes a key.
        private static Hotkeys _hotkeys;
        private readonly List<Module> _modules = new List<Module>();

        // The ToggleKey and FirstPersonKey state, kept across a rebuilt host as native keeps them
        // for the process; first person's is null until the key is first pressed.
        private static bool _enabled;
        private static bool? _firstPersonOn;
        // Why the view was last logged clean, null when the pose was applied; logged once at least.
        private string _lastClean;
        private bool _viewLogged;
        private readonly PoseLog _poseLog = new PoseLog();
        private float _scale = 1f;
        private string _cameraYaw;
        private object _item;
        private readonly HashSet<string> _logged = new HashSet<string>();
        private static Exception _awakeFailure;
        // The frame the host's LateUpdate last ran in: a transform pose goes on at the first
        // canvas tick after it (CameraRig.PoseForRender).
        private int _lateFrame = -1;
        private int _modulesTicked = -1;

        public CameraRig Rig => _rig;
        public Aim Aim => _aim;
        public Profile Profile => _profile;
        /// <summary>The player's aim mode, for a module that carries the sights itself.</summary>
        public AimMode AimMode => _players[0].Shaper.AimMode;

        public static void Create(string backendDir, string settingsPath, string exePath)
        {
            _backendDir = backendDir;
            _settingsPath = settingsPath;
            _exePath = exePath;
            // A destroyed Unity object is still a live reference; only its own == says it is gone.
            MemberPath.IsDestroyed = o => o is UnityEngine.Object u && u == null;
            var go = new GameObject("Headstart");
            go.hideFlags = HideFlags.HideAndDontSave;
            DontDestroyOnLoad(go);
            go.AddComponent<Host>();
            if (_awakeFailure != null)
            {
                Exception e = _awakeFailure;
                _awakeFailure = null;
                throw new InvalidOperationException("the host did not start", e);
            }
        }

        // Unity catches what Awake throws and writes it only to the game's Player.log, so
        // Create rethrows it to Entry, which puts it in our log.
        private void Awake()
        {
            try
            {
                Build();
            }
            catch (Exception e)
            {
                _awakeFailure = e;
                if (Instance == this) Instance = null;
                Destroy(gameObject);
            }
        }

        private void Build()
        {
            Instance = this;
            useGUILayout = false;
            MemberPath.UnityFind = t => FindObjectOfType(t);
            MemberPath.UnityFindAll = t => FindObjectsOfType(t);

            LoadProfileAndSettings();
            _types = new TypeIndex();
#if UHT_DEV_INPUT
            _devCalls = new DevCalls(System.IO.Path.GetDirectoryName(_settingsPath), this, _types);
#endif
            BuildPlayers();
            HookRender();

            BuildFirstPerson();
            BuildFeatures();
            StartModules();
            if (_rig.FirstPerson != null && _rig.FirstPerson.Facing != null && _profile.FirstPerson.Facing != FirstPersonFacing.Body)
                throw new InvalidOperationException("[first_person] facing = \"camera\" and a [[module]] that steers the view itself both say where the eye looks");
            if (_profile.FirstPerson?.Controls != null) _controls = new FirstPersonControls(_profile.FirstPerson.Controls, _types, _rig);
            if (_profile.FirstPerson != null && _profile.FirstPerson.Holds.Count > 0)
            {
                if (_profile.FirstPerson.OnItem) _itemHolds = new FirstPersonItemHolds(_profile.FirstPerson.Holds, _types, AtEyeOnItem);
                else _holds = new FirstPersonHolds(_profile.FirstPerson.Holds, _types, this, _rig, _controls);
            }
            // A module's aim test comes with a rig it hands the lean to (The Forest's sights).
            bool moduleAims = _modules.Exists(m => m.AimTest);
            _players[0].Shaper.Aims = _profile.Ads != null || moduleAims;
            _players[0].Shaper.AdsRig = moduleAims;
            if (_players[0].Shaper.Aims) Marker.StartOnce();
            _hotkeys = _hotkeys ?? MakeHotkeys(_settings);

            HookFrameTick();
            if (_modules.Count > 0 || _players.Exists(p => (p.Aim != null && p.Aim.MovesParts) || p.Rig.PosesAtTick)) WatchEndOfFrame();
            LogFeatures();
            var composer = _modules.Find(m => m is IComposer) as IComposer;
            if (composer != null) _rig.DrawnByHand = cam => DrawsInScene(composer, cam);
            _profile.Stereo.Off = _profile.Stereo.Off ?? _noComposer;
            _sceneEffects = new SceneEffects(_profile.Stereo.SceneEffects, _types);
            _perEye = new PerEye(_profile.Stereo.PerEye, _profile.Stereo.PerEyeTextures, _profile.Stereo.PerEyeRestart, _profile.Vr.GlassFields, _types);
            _eyeHolds = new EyeHolds(_profile.Stereo.Holds, _types, _profile.Source);
            _without = new TurnedOff(_profile.Stereo.Without, "3d", "[stereo] without", "while both eyes are drawn", this, _types, Switch.Of);
            _withoutInside = new TurnedOff(_profile.Vr.Without, "vr", "[vr] without", "inside a headset", this, _types, Switch.Of);
            _underGlass = new UnderGlass(_profile.Vr.UnderGlass, this, _types, HudPart.Of);
            _stereo = Stereo.Create(_profile.Stereo, transform, _types);
            if (_stereo != null)
            {
                Marker.StartOnce();
                _stereo.Composer = composer;
                _stereo.PerEye = _perEye;
                _stereo.FarLayer = c => _players.Exists(p => p.Rig.OnlyTurns(c));
                _stereo.AddIntoTextures = to => _players.ForEach(p => p.Rig.AddIntoTextures(to));
            }
            _vr = new Vr(transform, _types, RefuseVr) { Composer = composer, PerEye = _perEye, Centred = _profile.Vr.Centred, FlatDetail = _profile.Vr.FlatDetail };
            _hudCamerasNow = HudCameras;
            _rig.SeenInside = SeenInside;
            Log.Line("backend: running, head tracking " + (_enabled ? "on" : "off") + ", hotkeys " + _hotkeys.Summary);
        }

        private readonly List<Camera> _sceneByHand = new List<Camera>(), _hudByHand = new List<Camera>();

        private bool DrawsInScene(IComposer composer, Camera cam)
        {
            _sceneByHand.Clear();
            _hudByHand.Clear();
            composer.Collect(_sceneByHand, _hudByHand);
            return _sceneByHand.Contains(cam);
        }

        private void WatchEndOfFrame()
        {
            if (_endOfFrame) return;
            _endOfFrame = true;
            StartCoroutine(AfterEachFrame());
        }

        /// <summary>
        /// Throws for a profile key this build of the host cannot do. Only the legacy host (Unity 4)
        /// has one (its Seams/Host.Render.cs); in this one the call compiles to nothing.
        /// </summary>
        static partial void RefuseWhatTheEngineLacks(Profile profile);

        // Once for the life of the process: a rebuilt host keeps the profile and the settings.
        private static void LoadProfileAndSettings()
        {
            if (_settings != null)
            {
                Log.Line("backend: the host was destroyed (a scene load); rebuilt");
                return;
            }
            _profile = Profile.Load(Path.Combine(_backendDir, "profiles"), _exePath);
            Log.Line("profile: " + _profile.Source + (_profile.Name.Length > 0 ? " (" + _profile.Name + ")" : ""));
            RefuseWhatTheEngineLacks(_profile);
            _settings = Settings.LoadAt(_settingsPath, _profile, DefaultsFile.PerUser(), Settings.HeadstartDefaults);
            _enabled = _settings.EnableOnStartup;
            EditWatch.Start(_settingsPath);
        }

        // Player one's rig and, with [players], a rig and a tracker for each of the others.
        private void BuildPlayers()
        {
            _rig = new CameraRig(_profile, _types, this)
            {
                WorldSpaceYaw = _profile.WorldSpaceYaw ?? _settings.WorldSpaceYaw,
                Fov = new FovOverride("the view", _profile.KeepGameFov) { Log = Log.Line },
                GameFov = _settings.GameFov,
            };
            if (_profile.WorldSpaceYaw.HasValue)
                Log.Line("view: yaw about " + (_profile.WorldSpaceYaw.Value ? "world up" : "the camera's own up") + ", pinned by the profile");
            int count = _profile.Players?.Count ?? 1;
            if (_settings.UdpPort + count - 1 > 65535)
                throw new InvalidOperationException("UdpPort " + _settings.UdpPort + " leaves no port for each of this game's " + count + " players");
            for (int i = 0; i < count; i++)
            {
                CameraRig rig = i == 0 ? _rig : new CameraRig(_profile, _types, this, secondary: true, player: i) { WorldSpaceYaw = _rig.WorldSpaceYaw };
                var p = new Player { Index = i, Rig = rig, Receiver = Receiver(i) };
                p.Source = new FreshFor(p.Receiver) { Ms = _settings.DataFreshnessMs };
                p.Rotation = new TrackingProcessor();
                p.Position = new PositionProcessor { TrackerPivotForward = (float)_profile.Axes.PivotForwardM };
                Tune(p, TrackingModeChannels.Decode(_settings.RotationEnabled, _settings.PositionEnabled) ?? TrackingMode.RotationAndPosition);
                p.Shaper.Zoom = _profile.Zoom.Enabled;
                p.Shaper.AimMode = _settings.AimMode;
                p.Shaper.Log = m => Log.Line(p.Label + m);
                p.Lean = new LeanCollision(_profile, rig, _settings.CollisionReleaseSmoothing);
                rig.CameraChanged += c =>
                {
                    if (!FirstPersonTurn.KeepsEye(p.WasFirstPerson, rig.FirstPerson != null && rig.FirstPerson.OnItem, c != null, p.Item, _assignedItems?[p.Index]))
                    {
                        p.CameraSince = Engine.UnscaledTime;
                        p.Lean.Reset();
                    }
                    if (p.Index > 0) Log.Line(p.Label + (c == null ? "no camera" : "camera " + c.name));
                };
                _players.Add(p);
            }
            if (_profile.Players != null) Log.Line("players: " + count + " local players, trackers on UDP ports " + _settings.UdpPort + " to " + (_settings.UdpPort + count - 1));
            LogUntracked(_settings, count);
        }

        private void BuildFirstPerson()
        {
            if (_profile.FirstPerson == null) return;
            if (_profile.FirstPerson.GameEye)
                throw new InvalidOperationException("[first_person] eye = \"game\" needs a module that moves the game's camera to the eye, and the Mono host has none");
            // A body read on each player's item gives every player a first person of its own.
            foreach (Player p in _players)
            {
                if (p.Index == 0 || _profile.FirstPerson.OnItem)
                {
                    p.Rig.FirstPerson = new FirstPerson(_profile.FirstPerson, _types, this, p.Label);
                    if (_firstPersonOn.HasValue) p.Rig.FirstPerson.On = _firstPersonOn.Value;
                }
            }
        }

        // The gates, the aim, the body, the lean's collision, the backdrop, the scopes and [online].
        private void BuildFeatures()
        {
            _gates = new Gates(_profile, _types, this);
            _aim = new Aim(_profile, _types, this, _rig, gameObject, _hold);
            _players[0].Aim = _aim;
            if (_profile.Players?.Reticle != null)
            {
                foreach (Player p in _players)
                {
                    Player own = p;
                    if (p.Index > 0) p.Aim = new Aim(_profile, _types, this, p.Rig, gameObject, _hold, playerOne: false);
                    p.Aim.Own = () => own.Reticle;
                }
            }
            _body = new Body(_profile, _types, this, _rig) { LightMultiplier = _settings.Light.Multiplier };
            int solidMask = _profile.Collision.SolidTo != null ? LeanCollision.SolidMask(_profile.Collision.SolidTo) : ~0;
            foreach (Player p in _players) p.Lean.Use(_aim, solidMask);
            _rig.Applied += _body.CarryFollows;
            _rig.Undoing += _body.DropFollows;
            if (_body.HasFollowsAfterCull) HookFollowsAfterCull();
            if (_profile.Backdrop != null)
            {
                var backdrop = new Backdrop(_profile.Backdrop, _types, this);
                foreach (Player p in _players) backdrop.Attach(p.Rig);
            }
            _scopes = new Scopes(_profile, _types, this, _rig) 
            {
                DrawsForAnEye = () => _drawsEyes || (!_vr.Up && _stereo != null && _stereo.On),
                LooksThroughGlass = () => _gates.AllTruthy(_profile.Vr.Glass),
            };
            if (_profile.Online != null) _online = new Online(_profile.Online, _types, this, _rig);
            if (_profile.Widescreen != null) _widescreen = new Widescreen(_profile.Widescreen, _types, this, _settings.Widescreen);
        }

        private void StartModules()
        {
            foreach (ModuleEntry m in _profile.Modules)
            {
                Module module = ModuleRegistry.Create(m.Name);
                module.Bind(new ModuleContext
                {
                    Profile = _profile,
                    Settings = m.Settings,
                    Reader = new Profile.Reader(_profile.Source + " [[module]] " + m.Name),
                    Types = _types,
                    Roots = this,
                    Rig = _rig,
                    Host = this,
                });
                try
                {
                    module.Start();
                }
                catch (Exception e) when (module is IComposer)
                {
                    Log.Line("module: " + m.Name + " not started, so this game has no 3D and no VR inside it, and head tracking goes on: " + (e.InnerException ?? e));
                    _noComposer = "what draws this game for each eye did not start";
                    continue;
                }
                _modules.Add(module);
                Log.Line("module: " + m.Name + " started");
            }
        }

        private void LogFeatures()
        {
            Log.Feature("head", _profile.Head.Enabled ? null : "the profile turns it off");
            // A crosshair already said not in place gets its on line when it is.
            if (!_hold.IsMissing("crosshair"))
                Log.Feature("crosshair", _profile.Reticle != null || _profile.Players?.Reticle != null ? null : "no profile names the game's crosshair");
            Log.Feature("light-follow", _profile.Follows.Count > 0 ? null : "no profile names a light that turns with the head");
            Log.Feature("lean-collision", _profile.Collision.Enabled ? null : "the profile turns it off, so a lean can go through walls");
            Log.Feature("zoom", _profile.Zoom.Enabled ? null : "the profile turns zoom compensation off");
            Log.Feature("ads", _players[0].Shaper.Aims ? null : _profile.AdsAbsent ?? "no profile or module says when the sights are up");
            if (_profile.FirstPerson != null) Log.Feature("first-person", null);
            if (_profile.Widescreen != null) Log.Feature("widescreen", _settings.Widescreen ? null : Widescreen.OffInSettings);
        }

        private static OpenTrackReceiver Receiver(int index)
        {
            if (Receivers.TryGetValue(index, out OpenTrackReceiver r)) return r;
            int port = _settings.UdpPort + index;
            string who = index == 0 ? "tracker: " : "player " + (index + 1) + ": tracker: ";
            r = new OpenTrackReceiver { Log = m => Log.Line(who + m) };
            if (!r.Start(port)) Log.Line(who + "UDP port " + port + " is in use; listening once it frees");
            else Log.Line(who + "listening on UDP port " + port);
            Receivers.Add(index, r);
            return r;
        }

        private static void Tune(Player p, TrackingMode mode)
        {
            p.Session = PlayerSessions.Make(p.Source, p.Rotation, p.Position, _settings, p.Index, mode,
                m => Log.Line(p.Label + "tracker: " + m));
        }

        // The keys of `c` this game binds: the aim mode key only where it has an aim test,
        // FirstPersonKey only where it has first person.
        private Hotkeys MakeHotkeys(Settings c) =>
            new Hotkeys(c.ToggleKeyName, c.CycleTrackingModeKeyName, c.YawModeKeyName,
                _players[0].Shaper.Aims ? c.TrueFreeLookKeyName : null, _profile.FirstPerson != null ? c.FirstPersonKeyName : null);

        // After an edit to the file or Defaults.ini: everything but the UDP port, which
        // Settings.Reread keeps. The sessions stay, so the Accela stage and the interpolators
        // keep their state across an edit.
        private void Apply(Settings c)
        {
            bool listChanged = c.SmoothedPlayers != _settings.SmoothedPlayers;
            bool keysChanged = c.ToggleKeyName != _settings.ToggleKeyName || c.CycleTrackingModeKeyName != _settings.CycleTrackingModeKeyName ||
                               c.YawModeKeyName != _settings.YawModeKeyName ||
                               (_players[0].Shaper.Aims && c.TrueFreeLookKeyName != _settings.TrueFreeLookKeyName) ||
                               (_profile.FirstPerson != null && c.FirstPersonKeyName != _settings.FirstPersonKeyName);
            // Made before anything is applied, so a key list it refuses leaves the old keys and is
            // tried again at the next edit, compared with the keys still in effect.
            Hotkeys next = null;
            if (keysChanged)
            {
                try
                {
                    next = MakeHotkeys(c);
                }
                catch (InvalidOperationException e)
                {
                    Log.Line("hotkeys: the edited keys were not taken, the old ones stay: " + e.Message);
                    c.ToggleKeyName = _settings.ToggleKeyName;
                    c.CycleTrackingModeKeyName = _settings.CycleTrackingModeKeyName;
                    c.YawModeKeyName = _settings.YawModeKeyName;
                    c.TrueFreeLookKeyName = _settings.TrueFreeLookKeyName;
                    c.FirstPersonKeyName = _settings.FirstPersonKeyName;
                }
            }
            _settings = c;
            TrackingMode mode = TrackingModeChannels.Decode(c.RotationEnabled, c.PositionEnabled) ?? TrackingMode.RotationAndPosition;
            foreach (Player p in _players)
            {
                p.Source.Ms = c.DataFreshnessMs;
                PlayerSessions.Retune(p.Session, c, p.Index, mode);
                p.Shaper.AimMode = c.AimMode;
                p.Lean.ReleaseSmoothing = c.CollisionReleaseSmoothing;
                if (!_profile.WorldSpaceYaw.HasValue) p.Rig.WorldSpaceYaw = c.WorldSpaceYaw;
            }
            if (listChanged) LogUntracked(c, _players.Count);
            _body.LightMultiplier = c.Light.Multiplier;
            _rig.GameFov = c.GameFov;
            if (next != null)
            {
                // A key held down as the edit lands does nothing until it is pressed again.
                next.SkipHeld();
                _hotkeys = next;
                Log.Line("hotkeys: now " + _hotkeys.Summary + ", from the edit");
            }
        }

        private static void LogUntracked(Settings c, int trackers)
        {
            string line = Settings.UntrackedSmoothingLine(c, trackers);
            if (line != null) Log.Line(line);
        }

        // The stubs the backend compiles against have no Transform.root.
        internal static Transform Root(Transform t)
        {
            while (t.parent != null) t = t.parent;
            return t;
        }

        public bool TryGetRoot(string name, out object value)
        {
            switch (name)
            {
                case "camera":
                    value = _rig.Camera;
                    return true;
                case "camera_root":
                    value = _rig.Camera == null ? null : Root(_rig.Camera.transform);
                    return true;
                case "host":
                    value = this;
                    return true;
                case "item":
                    value = _item;
                    return _item != null;
            }
            value = null;
            return false;
        }

        // Not named OnPreRender/OnPostRender: Unity takes those names on a MonoBehaviour as its own
        // parameterless messages, and logs a script error for each at startup when they take a camera.
        private void BeforeCameraRender(Camera cam)
        {
            ImageEffects.Starts(cam);
            try
            {
                EachRig((r, c) => r.OnPreRender(c), cam);
                foreach (Player p in _players) p.Rig.FirstPerson?.PlaceHeadShadow();
            }
            catch (Exception e)
            {
                LogFirst("BeforeCameraRender", e);
                throw;
            }
            InStereo((s, c) => s.BeforeCamera(c), cam);
            if (_vr.Up) InVr((h, c) => h._vr.BeforeCamera(c), cam);
        }

        private void AfterCameraRender(Camera cam)
        {
            // While the camera still has on all it drew with. What it throws must not keep the pose on.
            try
            {
                foreach (Player p in _players)
                {
                    if (!MemberPath.IsNull(cam) && p.Rig.IsOn(cam)) ImageEffects.Ends(cam);
                }
            }
            catch (Exception e)
            {
                LogFirst("ImageEffects", e);
            }
            // Put on after a second eye's move, so they come off before it.
            if (_stereo != null && _stereo.ByHand && _body != null) DropFollowsAfterCull(cam);
            InStereo((s, c) => s.AfterCamera(c), cam);
            try
            {
                EachRig((r, c) => r.OnPostRender(c), cam);
            }
            catch (Exception e)
            {
                LogFirst("AfterCameraRender", e);
                throw;
            }
        }

        // What 3D throws turns 3D off for good and is said in its feature line; the game's frame goes on.
        // The step is handed its argument for the same reason as EachRig's.
        private void InStereo<T>(Action<Stereo, T> step, T arg)
        {
            if (_stereo == null || _stereo.Failed) return;
            try
            {
                step(_stereo, arg);
            }
            catch (Exception e)
            {
                LogFirst("3D", e);
                _stereo.Fail(e);
            }
        }

        private void BeginStereo(Stereo s)
        {
            s.BeginFrame(_hudCamerasNow, ScreenNow(s.On));
            if (!s.KeepsView && _scopes.Wait)
            {
                _scopes.FinishWaiting();
                _scopes.Wait = false;
            }
            if (!s.On) return;
            WatchEndOfFrame();
            if (_aim.InPicture(_inPlay, out Vector2 at, out float distance)) s.AimAt(at.x, at.y, distance);
        }

        private const float NearestScreenM = 0.1f;
        private const float ScreenEaseRate = 12f;
        private readonly SaidOnce<string> _screenSaid = new SaidOnce<string>();
        private float _screenM;

        // How far off what sits on the screen itself is: as far as [stereo] screen_at while that is there, eased there and
        // back. The path is the game's own code to run, so it is read only while 3D draws.
        private float ScreenNow(bool draws)
        {
            float usual = (float)_profile.Stereo.ScreenAt(_atEye);
            if (_profile.Stereo.ScreenAtPath == null) return usual;
            _screenM = !draws || _screenM == 0f ? usual : StereoLayers.Eased(_screenM, ScreenAtOr(usual), ScreenEaseRate, Engine.UnscaledDeltaTime);
            return _screenM;
        }

        private float ScreenAtOr(float usual)
        {
            // Between two cameras there is no view to measure in.
            if (_rig.Camera == null) return usual;
            PathValue v = _profile.Stereo.ScreenAtPath.Evaluate(this, _types);
            Transform at = v.Ok ? Gates.TransformOf(v.Value) : null;
            if (at == null)
            {
                string why = v.Ok ? "is nothing with a place" : "unreadable: " + v.Detail;
                if (_screenSaid.Add("screen_at", why)) Log.Line("3d: [stereo] screen_at " + _profile.Stereo.ScreenAtPath + " " + why);
                return usual;
            }
            if (!at.gameObject.activeInHierarchy) return usual;
            float ahead = -_rig.TrackedView().MultiplyPoint3x4(at.position).z;
            return ahead > 0f ? Mathf.Max(NearestScreenM, ahead) : usual;
        }

        /// <summary>Every rig's pose back on, for 3D to draw the scene's cameras by hand this frame.</summary>
        internal void PoseAgain() => EachRig((r, _) => r.PoseAgain(), 0);

        /// <summary>The scene's cameras, which were off while the HUD was drawn, are on again.</summary>
        internal void SceneIsOn() => EachRig((r, _) => r.SceneIsOn(), 0);

        /// <summary>For 3D that is drawn from a camera whose view stays on it between its renders.</summary>
        internal void KeepView() => _rig.KeepView();

        internal void LetGoOfView() => _rig.LetGoOfView();

        /// <summary>Runs what the game does for each eye, for the one the camera is at.</summary>
        internal void EachEye() => _scopes.RunWaiting();

        /// <summary>The game did some of that in this frame.</summary>
        internal bool HasEachEye => _scopes.HasCalls;

        /// <summary>The camera the head moves.</summary>
        internal Camera Drawn => _rig.Camera;

        /// <summary>In 3D the camera is drawing the second eye's picture. As Stereo has it.</summary>
        internal bool AtRightEye(Camera cam, out float move, out float screenAt)
        {
            move = screenAt = 0f;
            return _stereo != null && _stereo.AtRightEye(cam, out move, out screenAt);
        }

        // Every player's rig, each even when one before it throws (a pose or a shrunk head left on
        // would stay on); the first throw is passed on after. The step is handed its argument, so
        // a lambda that captures nothing is made once rather than on every camera's render.
        private void EachRig<T>(Action<CameraRig, T> step, T arg)
        {
            Exception first = null;
            foreach (Player p in _players)
            {
                try
                {
                    step(p.Rig, arg);
                }
                catch (Exception e)
                {
                    if (first == null) first = e;
                }
            }
            if (first != null) throw new InvalidOperationException("a player's camera rig threw", first);
        }

        private void CarryFollowsAfterCull(Camera cam)
        {
            try
            {
                _body.CarryFollowsAfterCull(cam);
            }
            catch (Exception e)
            {
                LogFirst("onPreRender", e);
                throw;
            }
        }

        private void DropFollowsAfterCull(Camera cam)
        {
            try
            {
                _body.DropFollowsAfterCull(cam);
            }
            catch (Exception e)
            {
                LogFirst("onPostRender", e);
                throw;
            }
        }

        // Unity writes what a frame callback throws only to the game's Player.log; the first
        // throw from each goes to our log as well.
        private void LogFirst(string where, Exception e)
        {
            if (_logged.Add("throw|" + where)) Log.Line("backend: " + where + " threw (later throws there go only to Player.log): " + e);
        }

        private void Update()
        {
            try
            {
                if (_quitting)
                {
                    // Another frame: the game has called the quit off.
                    _quitting = false;
                    GiveDpiBack();
                }
#if UHT_DEV_INPUT
                _devCalls.Run();
#endif
                foreach (Player p in _players) p.Rig.TakeOffLeftover();
                InVr(h => h.BeginVr());
                Tick();
            }
            catch (Exception e)
            {
                LogFirst("Update", e);
                throw;
            }
        }

        private void LateUpdate()
        {
            try
            {
                Frame();
                _lateFrame = Time.frameCount;
            }
            catch (Exception e)
            {
                LogFirst("LateUpdate", e);
                _controls?.ReleaseCursor();
                _holds?.Release();
                _eyeHolds?.Hold(false);
                // The frame did not finish, so what the frame before put on comes off: the render
                // callbacks would go on posing the camera, with the crosshair, marker and head left as they were.
                _rig.Inside = false;
                foreach (Player p in _players)
                {
                    p.Rig.Active = false;
                    p.Rig.Head = default(HeadPose);
                }
                var steps = new List<Action> { () => Marker.Show(false, Vector2.zero, 0f) };
                foreach (Player p in _players)
                {
                    Player player = p;
                    steps.Add(() => player.Aim?.Restore());
                    steps.Add(() => player.Rig.FirstPerson?.ShrinkHead(false));
                }
                steps.Add(() => _body?.TurnHead(false));
                steps.Add(() => _body?.HideOwnHead(false));
                // Each is tried whatever the one before did, and the frame's own failure is the one rethrown.
                foreach (Action step in steps)
                {
                    try
                    {
                        step();
                    }
                    catch (Exception again)
                    {
                        LogFirst("LateUpdate, taking the pose off", again);
                    }
                }
                throw;
            }
        }

        private void OnWillRenderCanvases()
        {
            // The game's own LateUpdate may have put its crosshair back; set it again just
            // before the UI is drawn. Not on a tick the game forces from Update
            // (Canvas.ForceUpdateCanvases) before this frame's LateUpdate: its Update code would
            // read the crosshair with last frame's offset on (as it does anyway for [reticle]
            // keep_between_frames elements).
            if (_lateFrame == Time.frameCount)
            {
                foreach (Player p in _players) p.Aim?.Reapply();
            }
            try
            {
                EachRig((r, lateFrame) => r.PoseForRender(lateFrame), _lateFrame);
                if (_lateFrame == Time.frameCount && _modulesTicked != Time.frameCount)
                {
                    _modulesTicked = Time.frameCount;
                    foreach (Module m in _modules) m.BeforeRender();
                    _underGlass.PutBackLeftover();
                    bool inside = _vr.Up && _rig.Inside;
                    if (inside)
                    {
                        // PrepareVr turns the scene's cameras off.
                        _without.Find();
                        _withoutInside.Find();
                    }
                    if (_vr.Up) InVr(h => h.PrepareVr());
                    else InStereo((s, h) => h.BeginStereo(s), this);
                    TurnOffWhileEyesDraw(inside && _vr.Up && _rig.Inside);
                    if (inside && _vr.Up && _rig.Inside && _vr.GlassUp && _profile.Vr.UnderGlass.Count > 0) _underGlass.Move(_rig.GlassRimOnHud(_vr.GlassAway));
                }
            }
            catch (Exception e)
            {
                LogFirst("frame tick", e);
                _eyeHolds?.Hold(false);
                throw;
            }
        }

        // While VR has a flat picture the game draws as without it, and may need what its own picture is made with.
        private void TurnOffWhileEyesDraw(bool inside)
        {
            bool flat3D = !_vr.Up && _stereo != null && _stereo.On;
            if (flat3D) _without.Find();
            if (inside || flat3D)
            {
                _without.Hold();
                _sceneEffects.PutOn(_rig.Camera);
            }
            else
            {
                _without.Restore();
                _sceneEffects.TakeOff();
                _perEye.Drop();
            }
            _eyeHolds.Hold(inside);
            if (inside) _withoutInside.Hold();
            else _withoutInside.Restore();
        }

        // After every camera and canvas has drawn: the crosshair parts the aim moved go back to
        // the game's own value (but for [reticle] keep_between_frames elements), and a camera
        // posed at the tick that never drew is put back, before the game's next FixedUpdate or
        // Update reads them.
        private IEnumerator AfterEachFrame()
        {
            // The stubs this builds against have no WaitForEndOfFrame; the game's UnityEngine does.
            Type endType = _types.Find("UnityEngine.WaitForEndOfFrame");
            if (endType == null) throw new InvalidOperationException("UnityEngine.WaitForEndOfFrame not found, so the crosshair parts the aim moves and a pose put on at the frame tick cannot be put back after each frame");
            object end = Activator.CreateInstance(endType);
            while (true)
            {
                yield return end;
                if (!_vr.Up) _scopes.Wait = false;
                InStereo((s, h) => s.EndOfFrame(h), this);
                if (_vr.Up) InVr(h => h.ShowVr());
                else FinishEachEye();
                try
                {
                    _underGlass?.PutBack();
                    _without?.AfterFrame();
                    _withoutInside?.AfterFrame();
                    foreach (Player p in _players) p.Aim?.AfterFrame();
                    EachRig((r, _) => r.TakeOffLeftover(), 0);
                    foreach (Module m in _modules) m.AfterRender();
                }
                catch (Exception e)
                {
                    LogFirst("end of frame", e);
                    // This ends the coroutine, and with it the second eye and VR.
                    _stereo?.Fail(e);
                    _rig.Inside = false;
                    _vr.Fail(e);
                    _scopes.Repeat = false;
                    throw;
                }
            }
        }

        private bool _quitting;

        private void OnApplicationQuit()
        {
            _quitting = true;
            LeaveDpiToWindows();
        }

        // native/unity/src/quit.h.
        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void LeaveDpiToWindows();

        [MethodImpl(MethodImplOptions.InternalCall)]
        private static extern void GiveDpiBack();

        // Also runs for a host whose Build threw part way, to take off what it had put on by then.
        private void OnDestroy()
        {
            UnhookFrameTick();
            _underGlass?.PutBack();
            _without?.Restore();
            _withoutInside?.Restore();
            _sceneEffects?.TakeOff();
            _perEye?.Drop();
            _eyeHolds?.Dispose();
            _stereo?.Dispose();
            _vr?.Dispose();
            // First, so a throw below cannot leave the head shrunk for a later host to save as its size.
            foreach (Player p in _players)
            {
                p.Rig.FirstPerson?.ShrinkHead(false);
                if (p.Rig.FirstPerson != null && p.Rig.FirstPerson.OnItem) p.Rig.FirstPerson.Lost();
            }
            _holds?.Dispose();
            _itemHolds?.Dispose();
            _controls?.Dispose();
            foreach (Module m in _modules) m.Dispose();
            foreach (Player p in _players) p.Aim?.Restore();
            if (_body != null)
            {
                _body.TurnHead(false);
                _body.HideOwnHead(false);
                if (_body.HasFollowsAfterCull)
                {
                    UnhookFollowsAfterCull();
                    _body.DropFollowsAfterCull(_rig.Camera);
                }
            }
            _online?.Dispose();
            _widescreen?.Restore();
            UnhookRender();
            foreach (Player p in _players)
            {
                p.Rig.Active = false;
                p.Rig.Dispose();
            }
            _scopes?.Dispose();
            _imageEffects.Dispose();
            if (Instance == this) Instance = null;
        }
    }
}
