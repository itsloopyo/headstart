// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections;
using System.Collections.Generic;
using System.Globalization;
using System.Reflection;
using UniversalHeadTracking.Unity.Pose;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>
    /// Puts the head pose on the game's camera for the time it renders and takes it off again
    /// after, so every line of game code (aim, interaction rays, AI, UI placement) runs against
    /// the camera the game set. The pose is a rigid move of the tracked camera's world pose,
    /// applied to it and to every camera mirrored with it:
    /// <list type="bullet">
    /// <item>view_matrix: the move goes into worldToCameraMatrix; the transform is never touched.</item>
    /// <item>transform: the transform is moved for the render and put back after it.</item>
    /// <item>transform_relative: as transform, but put back relative to where the transform
    /// stands after rendering, for games that move their camera relatively in their own
    /// render callbacks.</item>
    /// </list>
    /// HDRP drops a view matrix's translation (camera-relative rendering), so with no mode in the
    /// profile an HDRP game gets transform.
    /// On the built-in pipeline a camera that renders deferred gets the pose on its transform as
    /// well as its view matrix in view_matrix mode: Unity sets the lighting's camera matrices
    /// (unity_CameraToWorld, _WorldSpaceCameraPos) from the transform, and the deferred light
    /// and shadow passes rebuild each pixel's world position through them, so with the view
    /// matrix alone shadows and lights are drawn where the clean view has them and turn with the
    /// head (PixelJunk Monsters 2).
    /// With [first_person] on, the clean view is the character's eye rather than the game
    /// camera's, so the move the camera makes (the view move) is the eye's offset from the camera
    /// plus the head's, while what the head carries (Delta) moves by the head alone.
    /// With [apply] hold = "frame" the view matrix, and on the built-in pipeline the projection
    /// it was drawn through, are left on after the render and replaced at the next one, so game
    /// code projecting through the camera between renders sees the screen.
    /// A secondary rig (another local player's camera) is handed its camera and draws the
    /// head with no mirrors, and first person only where [first_person] reads a body for each
    /// player ($item), with its own swoop and its head shrunk for its own camera alone.
    /// </summary>
    public sealed partial class CameraRig
    {
        // Not in the stubs the host builds against; there since Unity 5.4. Read and written through
        // delegates, as it is for every render: PropertyInfo boxes the matrix and allocates its arguments.
        private static readonly PropertyInfo NonJitteredProjection = typeof(Camera).GetProperty("nonJitteredProjectionMatrix");
        internal static readonly Func<Camera, Matrix4x4> GetNonJittered = NonJitteredProjection == null ? null
            : (Func<Camera, Matrix4x4>)Delegate.CreateDelegate(typeof(Func<Camera, Matrix4x4>), NonJitteredProjection.GetGetMethod());
        internal static readonly Action<Camera, Matrix4x4> SetNonJittered = NonJitteredProjection == null ? null
            : (Action<Camera, Matrix4x4>)Delegate.CreateDelegate(typeof(Action<Camera, Matrix4x4>), NonJitteredProjection.GetSetMethod());
        // Not in the stubs either; there in every Unity the host supports.
        private static readonly PropertyInfo ActualRenderingPath = typeof(Camera).GetProperty("actualRenderingPath");
        private readonly bool _builtInPipeline;
        private readonly Profile _profile;
        private readonly TypeIndex _types;
        private readonly IPathRoots _roots;
        private readonly ApplyMode _mode;
        private readonly SaidOnce<string> _logged = new SaidOnce<string>();
        private readonly SaidOnce<int> _loggedFor = new SaidOnce<int>();

        private Camera _camera;
        private readonly List<Camera> _mirrors = new List<Camera>();
        // [weapon] paths that have not yet read past naming what the game does not have.
        private readonly List<MemberPath> _weaponUnresolved = new List<MemberPath>();
        // [weapon] cameras found this frame, which TurnForOwnFov turns.
        private readonly List<Camera> _weapons = new List<Camera>();
        private readonly float[] _turnScratch = new float[16];
        private readonly Dictionary<Camera, MirrorKind> _mirrorKinds = new Dictionary<Camera, MirrorKind>();
        private int _mirrorsFrame = -1;

        // How a mirrored camera takes the pose ([camera] mirror, mirror_local, mirror_turn).
        private enum MirrorKind
        {
            // The tracked camera's world move: a layer of the same picture in the same space.
            World,
            // The head's move in the camera's own frame: the same view from another space.
            Local,
            // The head's turn alone in the camera's own frame: a far layer at another scale.
            Turn,
        }

        private int _deltaFrame = -1;
        private Matrix4x4 _delta;       // tracked world = _delta * clean world
        private Quaternion _deltaRot;
        private Matrix4x4 _moved;       // the tracked eye in the world
        private Matrix4x4 _view;        // tracked world = _view * game camera world
        private Matrix4x4 _viewInv;
        private Quaternion _viewRot;
        // The head's move in the game camera's own frame: tracked = game camera * _local.
        private Matrix4x4 _local;
        private Quaternion _localRot;
        private Vector3 _cleanEye;
        private Quaternion _cleanRot;
        private Vector3 _cameraEye;
        private Quaternion _cameraRot;
        private bool _firstPersonView;
        private Swoop _swoop;
        private bool _flying;
        private bool _flyingNearEye;
        private float _flownFov;
        // The game camera's FOV at the swoop's last step, the flight's game end.
        private float _flightGameFov;

        // How close to the eye the flight's camera is before the character's own head is shrunk
        // ([first_person] shrink_head), so the swoop never passes through the inside of the head.
        private const float NearEyeM = 0.3f;

        private readonly Dictionary<Camera, AppliedState> _applied = new Dictionary<Camera, AppliedState>();
        // Cameras whose view matrix is held between renders ([apply] hold = "frame").
        private readonly List<Camera> _held = new List<Camera>();
        private readonly bool _secondary;
        private readonly int _player;

        private struct AppliedState
        {
            public Vector3 Position;
            public Quaternion Rotation;
            // The pose put on (transform_relative takes this off, not a later frame's head).
            public Matrix4x4 ViewInv;
            public Quaternion ViewRotInv;
            public float Near;
            public bool NearChanged;
            public float Far;
            public bool FarChanged;
            public bool Projected;
            // The game's own projection, where the near clip had to be written into it, and
            // what was written: it goes back only if the game has not set another since.
            public Matrix4x4 Projection;
            public Matrix4x4 NonJittered;
            public Matrix4x4 Written;
            public bool ProjectionKept;
            /// <summary>The transform carries the pose for this render (transform modes, or a deferred camera).</summary>
            public bool Moved;
            public bool Orthographic;
            public float Fov;
            /// <summary>The view matrix is turned for the camera's own FOV (TurnForOwnFov) and comes off with the pose.</summary>
            public bool Turned;
        }

        private HeadPose _head;
        private bool _worldSpaceYaw = true;
        private int _cleanFrame = -1;
        private int _posedFrame = -1;

        private bool _active;

        /// <summary>Set by the host each frame: draw this pose, or nothing.</summary>
        public bool Active
        {
            get { return _active; }
            set
            {
                _active = value;
                if (!value) ReleaseHeld();
            }
        }

        /// <summary>
        /// Set by the host each frame: the near clip [vr] near_clip_m asks for in a headset, or the nearer one the lean's collision needs this frame, so the
        /// near plane fits inside the standoff it holds the eye at; 0 leaves the game's own. It is
        /// for the rig's camera and the cameras drawn at its near clip (LeanNearFrom), layers of
        /// the same picture; a camera at another near clip (a far layer) keeps its own.
        /// </summary>
        public float LeanNearClip;
        public float LeanNearFrom;

        /// <summary>
        /// The rig's camera draws through a projection of the game's own that the near clip cannot
        /// be written into, so the lean's standoff has to keep the game's near plane off walls.
        /// </summary>
        public bool LeanNearRefused => _leanNearRefused != null && ReferenceEquals(_leanNearRefused, _camera);
        private Camera _leanNearRefused;

        /// <summary>[first_person], when the profile has it.</summary>
        public FirstPerson FirstPerson;

        /// <summary>
        /// Set by the host each frame: the game's own state holds the view (a scene gate), so a
        /// change between first person and the game's camera cuts rather than flies.
        /// </summary>
        public bool FirstPersonHeld;
        private bool _forceLocalYaw;

        /// <summary>Whether the camera is flying between the game's camera and the eye this frame.</summary>
        public bool Flying
        {
            get
            {
                UpdateClean();
                return _flying;
            }
        }

        /// <summary>Whether this frame's flight is within NearEyeM of the eye, where the head is shrunk.</summary>
        public bool FlyingNearEye
        {
            get
            {
                UpdateClean();
                return _flying && _flyingNearEye;
            }
        }

        /// <summary>Whether this frame's clean view is the character's eye rather than the game camera.</summary>
        public bool FirstPersonView
        {
            get
            {
                UpdateClean();
                return _firstPersonView;
            }
        }

        /// <summary>
        /// Whether the view was at the character's eye, or flying close to it, when it was last worked
        /// out. Reads nothing from the camera, so a patched method of the game's can ask it while the
        /// game has the camera moved for a render.
        /// </summary>
        public bool AtEye => _active && NearOrAtEye;

        private bool NearOrAtEye => _firstPersonView || (_flying && _flyingNearEye);

        /// <summary>The vertical field of view the tracked camera is drawn at this frame (DrawnFieldOfView).</summary>
        public float DrawnFov
        {
            get
            {
                UpdateClean();
                return DrawnFieldOfView.Of(_camera.fieldOfView, _firstPersonView, FirstPerson == null ? 0 : FirstPerson.Section.Fov, _flying, _flownFov);
            }
        }

        /// <summary>Whether this frame's DrawnFov is first person's fixed one rather than the game camera's or the swoop's.</summary>
        public bool OwnFov
        {
            get
            {
                UpdateClean();
                return DrawnFieldOfView.Owned(_firstPersonView, FirstPerson == null ? 0 : FirstPerson.Section.Fov);
            }
        }

        public HeadPose Head
        {
            get { return _head; }
            set
            {
                _head = value;
                _deltaFrame = -1;
            }
        }

        public bool WorldSpaceYaw
        {
            get { return _worldSpaceYaw; }
            set
            {
                _worldSpaceYaw = value;
                _deltaFrame = -1;
            }
        }

        /// <summary>Set while a [[camera_yaw]] holds: yaw about the camera's own up, leaving WorldSpaceYaw as the player set it.</summary>
        public bool ForceLocalYaw
        {
            get { return _forceLocalYaw; }
            set
            {
                if (_forceLocalYaw == value) return;
                _forceLocalYaw = value;
                _deltaFrame = -1;
            }
        }

        /// <summary>Raised after the pose went on the tracked camera, and before it comes off.</summary>
        public event Action Applied;
        public event Action Undoing;

        public Camera Camera => _camera;
        public ApplyMode Mode => _mode;

        /// <summary>Raised when the tracked camera changes (a level load, a vehicle, a cutscene camera).</summary>
        public event Action<Camera> CameraChanged;

        /// <param name="player">The local player whose camera this is, 0 for player one.</param>
        public CameraRig(Profile profile, TypeIndex types, IPathRoots roots, bool secondary = false, int player = 0)
        {
            _profile = profile;
            _types = types;
            _roots = roots;
            _secondary = secondary;
            string pipeline = RenderPipelineName();
            _builtInPipeline = pipeline == null;
            _player = player;
            if (profile.Apply.Mode.HasValue)
            {
                _mode = profile.Apply.Mode.Value;
            }
            else
            {
                _mode = Pipelines.IsHdrp(pipeline) ? ApplyMode.Transform : ApplyMode.ViewMatrix;
                if (!secondary) Log.Line("view: render pipeline " + (pipeline ?? "built-in") + ", the pose goes on by " + ModeName(_mode));
            }
            if (profile.Apply.HoldFrame && _mode != ApplyMode.ViewMatrix)
                throw new InvalidOperationException(profile.Source + ": [apply] hold = \"frame\" needs the view_matrix mode");
            if (profile.PutAway.Count > 0)
                throw new InvalidOperationException(profile.Source + ": [[put_away]] is done by the IL2CPP backend only, not the Mono host");
            if (profile.Weapon != null)
            {
                if (profile.Weapon.Pass != null)
                    throw new InvalidOperationException(profile.Source + ": [weapon] pass is done by the IL2CPP backend only, not the Mono host");
                if (profile.Players != null) throw new InvalidOperationException(profile.Source + ": [players] with [weapon] is not done by the Mono host yet");
                _weaponUnresolved.AddRange(profile.Weapon.Cameras);
            }
        }

        public static string ModeName(ApplyMode m) =>
            m == ApplyMode.ViewMatrix ? "view_matrix" : m == ApplyMode.Transform ? "transform" : "transform_relative";

        internal static string RenderPipelineName() => RenderPipeline()?.GetType().Name;

        /// <summary>The scriptable pipeline's asset, null on the built-in one.</summary>
        internal static object RenderPipeline()
        {
            Type gs = Type.GetType("UnityEngine.Rendering.GraphicsSettings, UnityEngine.CoreModule") ??
                      Type.GetType("UnityEngine.Rendering.GraphicsSettings, UnityEngine");
            // currentRenderPipeline from 2019.3; before it renderPipelineAsset (2018.1) says the same.
            object asset = (gs?.GetProperty("currentRenderPipeline") ?? gs?.GetProperty("renderPipelineAsset"))?.GetValue(null, null);
            return asset == null || MemberPath.IsNull(asset) ? null : asset;
        }

        public void Dispose()
        {
            foreach (Camera c in new List<Camera>(_applied.Keys)) Undo(c);
            ReleaseHeld();
            ReleaseFovHolds();
        }

        private void ReleaseHeld()
        {
            foreach (Camera c in _held)
            {
                if (!MemberPath.IsNull(c)) c.ResetWorldToCameraMatrix();
            }
            _held.Clear();
        }

        // The tracked camera came from [camera] path this frame, not from Camera.main.
        private bool _trackedFromPath;

        /// <summary>The camera the profile names, else Camera.main. Called once a frame.</summary>
        public Camera Resolve()
        {
            Camera found = null;
            List<MemberPath> paths = _profile.Camera.Path;
            if (paths.Count == 0)
            {
                found = Camera.main;
            }
            else
            {
                found = FromPaths(paths);
                // find_all searches again only every half second, and a game that switches cameras
                // by activating their objects leaves none of the last search enabled: search at once
                // when the camera the paths gave is switched off, rather than drop the pose until
                // then. Once per lost camera, never each frame Camera.main stands in.
                if (MemberPath.IsNull(found) && _trackedFromPath && _camera != null && paths.Exists(q => q.FindsAll))
                {
                    foreach (MemberPath p in paths)
                    {
                        if (p.FindsAll) p.SearchAgainNow();
                    }
                    found = FromPaths(paths);
                }
                _trackedFromPath = !MemberPath.IsNull(found);
                if (!_trackedFromPath && _profile.Camera.ElseMain) found = Camera.main;
            }
            Track(found);
            return _camera;
        }

        /// <summary>Makes this the camera the pose goes on; the primary rig calls it from Resolve.</summary>
        public void Track(Camera found)
        {
            if (MemberPath.IsNull(found)) found = null;
            if (ReferenceEquals(found, _camera)) return;
            if (_camera != null && !MemberPath.IsNull(_camera)) Undo(_camera);
            ReleaseHeld();
            ReleaseFovHolds();
            _camera = found;
            if (!_secondary) Log.Line(found == null ? "view: no camera" : "view: camera " + found.name);
            CameraChanged?.Invoke(found);
        }

        // Of several, the first whose camera is enabled; one is taken enabled or not. A path that
        // reads an array or list gives its enabled camera drawn last (the highest depth), which is
        // the one on screen.
        private Camera FromPaths(List<MemberPath> paths)
        {
            foreach (MemberPath p in paths)
            {
                PathValue v = p.Evaluate(_roots, _types);
                if (!v.Ok)
                {
                    if (_logged.Add("camera", v.Detail)) Log.Line("view: camera " + p + " unreadable: " + v.Detail);
                    continue;
                }
                Camera c;
                if (v.Value is IList list) c = TopEnabled(list);
                else c = CameraOf(v.Value);
                if (MemberPath.IsNull(c) || (paths.Count > 1 && !Engine.ActiveAndEnabled(c))) continue;
                return c;
            }
            return null;
        }

        private static Camera TopEnabled(IList list)
        {
            Camera top = null;
            for (int i = 0; i < list.Count; i++)
            {
                // find_all keeps its array for half a second, through a scene change that destroys
                // what it found.
                object o = list[i];
                if (MemberPath.IsNull(o)) continue;
                Camera c = CameraOf(o);
                if (MemberPath.IsNull(c) || !Engine.ActiveAndEnabled(c)) continue;
                if (top == null || c.depth > top.depth) top = c;
            }
            return top;
        }

        internal static Camera CameraOf(object value)
        {
            switch (value)
            {
                case Camera c: return c;
                case Component k: return k.GetComponent<Camera>();
                case GameObject g: return g.GetComponent<Camera>();
            }
            return null;
        }

        // The tracked camera's transform between renders, read once a frame before anything
        // moves it.
        private void UpdateClean()
        {
            // A view matrix leaves the transform where the game put it, applied or not.
            if (_cleanFrame == Time.frameCount || TransformMoved(_camera)) return;
            _cleanFrame = Time.frameCount;
            _deltaFrame = -1;
            Transform t = _camera.transform;
            _cameraEye = t.position;
            _cameraRot = t.rotation;
            _firstPersonView = FirstPerson != null && !FirstPersonHeld && FirstPerson.TryView(_cameraRot, out _cleanEye, out _cleanRot);
            if (!_firstPersonView)
            {
                _cleanEye = _cameraEye;
                _cleanRot = _cameraRot;
            }
            Fly();
        }

        // The swoop (Swoop, native/common swoop.h): for a while after the player switches first
        // person on or off, the clean view is the camera flying between the game's camera and
        // the eye, its field of view eased with it. An orthographic camera has no place to fly
        // from, so switching it cuts. The head is hidden only once the view is at the eye.
        private void Fly()
        {
            _flying = false;
            _flyingNearEye = false;
            if (FirstPerson == null || _camera.orthographic) return;
            if (_swoop == null) _swoop = new Swoop(_player);
            Swoop.View view = _firstPersonView ? Swoop.View.Drawn
                : !FirstPerson.On && !FirstPersonHeld ? Swoop.View.SwitchedOff
                : Swoop.View.Held;
            float gameFov = _camera.fieldOfView;
            float eyeFov = FirstPerson.Section.Fov > 0 ? (float)FirstPerson.Section.Fov : gameFov;
            if (!_swoop.Step(view, _cameraEye, _cameraRot, gameFov, _cleanEye, _cleanRot, eyeFov,
                             out Vector3 eye, out Quaternion rotation, out float fov))
                return;
            _flying = true;
            _flyingNearEye = FirstPerson.TryView(_cameraRot, out Vector3 at, out Quaternion _) && (eye - at).sqrMagnitude < NearEyeM * NearEyeM;
            _firstPersonView = false;
            _cleanEye = eye;
            _cleanRot = rotation;
            _flownFov = fov;
            _flightGameFov = gameFov;
        }

        // The move the head makes of the clean pose.
        private void UpdateDelta()
        {
            UpdateClean();
            if (_deltaFrame == Time.frameCount) return;
            _deltaFrame = Time.frameCount;
            HeadPose h = _head;
            Quaternion tracked = DrawsEye ? _eyeTurn
                : _worldSpaceYaw && !_forceLocalYaw
                ? Quaternion.AngleAxis(h.Yaw, Vector3.up) * _cleanRot * Quaternion.Euler(-h.Pitch, 0f, h.Roll)
                : _cleanRot * Quaternion.Euler(-h.Pitch, h.Yaw, h.Roll);
            Vector3 eye = DrawsEye ? _eyeAt : _cleanEye + LeanBasis() * new Vector3(h.X, h.Y, h.Z);
            Matrix4x4 camera = Matrix4x4.TRS(_cameraEye, _cameraRot, Vector3.one);
            _moved = Matrix4x4.TRS(eye, tracked, Vector3.one);
            Quaternion head = DrawsEye ? _headTurn : tracked;
            _delta = Matrix4x4.TRS(DrawsEye ? _headAt : eye, head, Vector3.one) * Matrix4x4.TRS(_cleanEye, _cleanRot, Vector3.one).inverse;
            _deltaRot = head * Quaternion.Inverse(_cleanRot);
            _view = _moved * camera.inverse;
            _viewInv = camera * _moved.inverse;
            _viewRot = tracked * Quaternion.Inverse(_cameraRot);
            _local = camera.inverse * _moved;
            _localRot = Quaternion.Inverse(_cameraRot) * tracked;
        }

        /// <summary>Something moved the tracked camera's transform since it was read this frame: read it again.</summary>
        public void CameraMoved() => _cleanFrame = -1;

        /// <summary>The frame the lean is laid in: the view's yaw alone (horizon, and inside a headset where something is up) or the whole view.</summary>
        public Quaternion LeanBasis()
        {
            UpdateClean();
            if (Inside) return InsideUp.HasValue ? Vr.Level(_cleanRot, InsideUp.Value, _profile.Reticle != null && !InsideCarried) : _cleanRot;
            return _profile.PositionOnHorizon ? Quaternion.Euler(0f, _cleanRot.eulerAngles.y, 0f) : _cleanRot;
        }

        /// <summary>The clean eye and its rotation this frame, before the head moves them.</summary>
        public void Clean(out Vector3 eye, out Quaternion rotation)
        {
            UpdateClean();
            eye = _cleanEye;
            rotation = _cleanRot;
        }

        /// <summary>The world-space move the head makes this frame: tracked = Delta * clean.</summary>
        public Matrix4x4 Delta
        {
            get
            {
                UpdateDelta();
                return _delta;
            }
        }

        public Quaternion DeltaRotation
        {
            get
            {
                UpdateDelta();
                return _deltaRot;
            }
        }

        /// <summary>
        /// The world-space turn from the clean view to where the player's head looks, for what turns with the head in the
        /// game. Inside, the cameras stay clean until the eyes are drawn, so DeltaRotation has none of it before that.
        /// </summary>
        public Quaternion HeadTurn
        {
            get
            {
                if (!Inside || DrawsEye) return DeltaRotation;
                Quaternion looks = SeenInside(false).Turn;
                Clean(out Vector3 _, out Quaternion clean);
                return looks * Quaternion.Inverse(clean);
            }
        }

        /// <summary>HeadTurn for a head that does not tip with the camera: none of the camera's pitch is in it.</summary>
        public Quaternion HeadTurnFromLevel => !Inside || DrawsEye ? DeltaRotation : SeenInside(false).Turn * Quaternion.Inverse(LeanBasis());

        /// <summary>Where the tracked view looks, in the world. Inside, where the head does.</summary>
        public Vector3 TrackedForward
        {
            get
            {
                if (Inside && !DrawsEye) return SeenInside(false).Turn * Vector3.forward;
                UpdateDelta();
                return _moved.MultiplyVector(Vector3.forward);
            }
        }

        /// <summary>The view matrix the tracked camera renders with, for projecting the aim.</summary>
        public Matrix4x4 TrackedView()
        {
            UpdateDelta();
            return Matrix4x4.Scale(new Vector3(1, 1, -1)) * _moved.inverse;
        }

        /// <summary>Whether this camera is drawn with the head pose: the tracked one, or one posed with it.</summary>
        internal bool Tracks(Camera cam)
        {
            if (_camera == null || cam == null) return false;
            if (ReferenceEquals(cam, _camera)) return true;
            if (_secondary) return false;
            CollectMirrors();
            return _mirrors.Contains(cam);
        }

        /// <summary>
        /// Adds the cameras drawn with the head pose whose pictures go into textures, in the order they draw. The scene has
        /// those pictures in it, so each eye needs its own of them, drawn first.
        /// </summary>
        internal void AddIntoTextures(List<Camera> to)
        {
            foreach (Camera c in Camera.allCameras)
            {
                if (c.targetTexture == null || !Tracks(c)) continue;
                int at = to.Count;
                while (at > 0 && to[at - 1].depth > c.depth) at--;
                to.Insert(at, c);
            }
        }

        private void CollectMirrors()
        {
            if (_mirrorsFrame == Time.frameCount) return;
            _mirrorsFrame = Time.frameCount;
            _mirrors.Clear();
            _mirrorKinds.Clear();
            _weapons.Clear();
            CollectMirrors(_profile.Camera.Mirror, MirrorKind.World);
            CollectMirrors(_profile.Camera.MirrorLocal, MirrorKind.Local);
            CollectMirrors(_profile.Camera.MirrorTurn, MirrorKind.Turn);
            // Children move with a moved transform; only a view matrix needs them named.
            if (_profile.Camera.Children && _mode == ApplyMode.ViewMatrix)
            {
                foreach (Camera c in _camera.GetComponentsInChildren<Camera>())
                    AddMirror(c, MirrorKind.World);
            }
            CollectWeapons();
        }

        // [weapon]: cameras under the tracked one, posed with it as a layer of the same picture and
        // turned for their own FOV (TurnForOwnFov). One that is not under it is the game's own
        // view (a third-person one), which the head pose never reaches, as in native/unity-il2cpp,
        // unless the profile has it as a [camera] mirror too.
        private void CollectWeapons()
        {
            if (_profile.Weapon == null) return;
            foreach (MemberPath p in _profile.Weapon.Cameras)
            {
                PathValue v = p.Evaluate(_roots, _types);
                if (!v.Ok)
                {
                    if (_logged.Add("weapon", v.Detail)) Log.Line("weapon: camera " + p + " unreadable: " + v.Detail);
                    continue;
                }
                Camera c = CameraOf(v.Value);
                if (MemberPath.IsNull(c))
                {
                    if (_logged.Add("weapon none", p.ToString())) Log.Line("weapon: " + p + " is no camera");
                    continue;
                }
                bool apart = !_mirrors.Contains(c) && !c.transform.IsChildOf(_camera.transform);
                // One the game draws by hand is a mirror only in the frames it draws it.
                if (apart && !c.enabled) continue;
                string not = ReferenceEquals(c, _camera) ? "the tracked camera itself"
                    : c.orthographic ? "orthographic"
                    : _mirrorKinds.TryGetValue(c, out MirrorKind kind) && kind != MirrorKind.World ? "a [camera] mirror_local or mirror_turn"
                    : apart ? "not under the tracked camera, so the head pose never reaches it; drawn as the game left it"
                    : null;
                if (not != null)
                {
                    if (_loggedFor.Add("weapon apart", c.GetInstanceID())) Log.Line("weapon: camera " + c.name + " (" + p + ") is " + not);
                    continue;
                }
                AddMirror(c, MirrorKind.World);
                if (!_weapons.Contains(c)) _weapons.Add(c);
            }
        }

        /// <summary>
        /// Holds the pose (part "weapon-view") while a [weapon] path names a type or member the game
        /// does not have: the held gun would slide across the screen apart from the world.
        /// </summary>
        public void CheckWeapons(AimHold hold) => hold.CheckPaths("weapon-view", _weaponUnresolved, p => p.Evaluate(_roots, _types));

        // A [weapon] camera, drawn over the tracked one at a projection of its own: its view, posed as
        // the tracked one's, is turned so the clean aim lands on it where the world's projection puts
        // it. Read after the pose, first person's lens and GameFov are on, so both projections are the
        // ones drawn. Only [weapon] cameras: a mirror or child at another FOV or texture shape (a
        // portal, an outline pass) is a picture of its own, not a layer the aim crosses.
        private void TurnForOwnFov(Camera cam)
        {
            if (!_weapons.Contains(cam)) return;
            if (!_applied.TryGetValue(cam, out AppliedState a) || a.Turned) return;
            Matrix4x4 world = DrawnProjection(_camera);
            Matrix4x4 own = cam.projectionMatrix;
            double scaleX = (double)world.m00 / own.m00, scaleY = (double)world.m11 / own.m11;
            if (Math.Abs(scaleX - 1) < FovRatioTolerance && Math.Abs(scaleY - 1) < FovRatioTolerance) return;
            Matrix4x4 view = cam.worldToCameraMatrix;
            for (int i = 0; i < 16; i++) _turnScratch[i] = view[i / 4, i % 4];
            Vector3 aim = _cleanRot * Vector3.forward;
            if (!WeaponView.Turn(_turnScratch, aim.x, aim.y, aim.z, scaleX, scaleY)) return;
            for (int i = 0; i < 16; i++) view[i / 4, i % 4] = _turnScratch[i];
            cam.worldToCameraMatrix = view;
            a.Turned = true;
            _applied[cam] = a;
            if (_loggedFor.Add("turned", cam.GetInstanceID()) && !_secondary)
                Log.Line(string.Format(CultureInfo.InvariantCulture,
                    "weapon: camera {0} is drawn at a projection of its own ({1:0.###} of the world's across), so it is turned from the posed view for the clean aim to land on it where the world's projection puts it",
                    cam.name, 1 / scaleX));
        }

        private const double FovRatioTolerance = 1e-5;

        private void CollectMirrors(List<MemberPath> paths, MirrorKind kind)
        {
            foreach (MemberPath p in paths)
            {
                PathValue v = p.Evaluate(_roots, _types);
                if (!v.Ok)
                {
                    if (_logged.Add("mirror", v.Detail)) Log.Line("view: mirror " + p + " unreadable: " + v.Detail);
                    continue;
                }
                if (v.Value is IEnumerable list && !(v.Value is Component))
                {
                    foreach (object o in list) AddMirror(CameraOf(o), kind);
                }
                else
                {
                    AddMirror(CameraOf(v.Value), kind);
                }
            }
        }

        /// <summary>Set by the host of a game with a module that is an IComposer: the game draws this camera's part of the picture by hand.</summary>
        internal Func<Camera, bool> DrawnByHand { private get; set; }

        private void AddMirror(Camera c, MirrorKind kind)
        {
            if (c == null || MemberPath.IsNull(c) || ReferenceEquals(c, _camera) || c.orthographic) return;
            if (!c.enabled && (DrawnByHand == null || !DrawnByHand(c))) return;
            if (_mirrors.Contains(c)) return;
            _mirrors.Add(c);
            _mirrorKinds[c] = kind;
        }

        // How a camera the pose goes on takes it; the tracked camera takes the world move.
        private MirrorKind KindOf(Camera cam) =>
            !ReferenceEquals(cam, _camera) && _mirrorKinds.TryGetValue(cam, out MirrorKind k) ? k : MirrorKind.World;

        /// <summary>
        /// With hold = "frame", puts this frame's pose on the camera's view matrix now, from where
        /// the game has its camera at this point of the frame, so what projects through it later
        /// in the frame lines up with the render.
        /// </summary>
        public void Hold()
        {
            if (!_profile.Apply.HoldFrame || _camera == null || _applied.ContainsKey(_camera)) return;
            if (Inside)
            {
                HoldSight();
                return;
            }
            if (!_active) return;
            _cleanFrame = -1;
            UpdateDelta();
            _camera.ResetWorldToCameraMatrix();
            _camera.worldToCameraMatrix = _camera.worldToCameraMatrix * _viewInv;
            if (!_held.Contains(_camera)) _held.Add(_camera);
            if (_heldViews.Lifted) _heldAgain.Add(_camera);
        }

        /// <summary>
        /// HDRP sets a camera's view up before beginCameraRendering, so a transform written there
        /// moves only what draws from the transform later (the held tool), not the world. On a
        /// scriptable pipeline the transform pose goes on at the frame tick instead (after the
        /// game's LateUpdate and Cinemachine), and comes off when the camera has drawn. On the
        /// built-in pipeline it does where the profile says hold = "tick": the camera's own scripts'
        /// OnPreCull runs before Camera.onPreCull, and one that builds its drawing from the
        /// camera there would otherwise draw it from the clean view.
        /// </summary>
        public bool PosesAtTick => _mode != ApplyMode.ViewMatrix && (!_builtInPipeline || _profile.Apply.HoldTick);

        /// <summary>
        /// The frame tick (Canvas.willRenderCanvases): with PosesAtTick, the pose goes on now.
        /// UI code can force the tick from Update; only the first one after the host's
        /// LateUpdate this frame (lateFrame) counts.
        /// </summary>
        public void PoseForRender(int lateFrame)
        {
            if (!PosesAtTick || lateFrame != Time.frameCount || _posedFrame == Time.frameCount) return;
            _posedFrame = Time.frameCount;
            TakeOffLeftover();
            if (_camera == null || MemberPath.IsNull(_camera)) return;
            if (_active)
            {
                _cleanFrame = -1;
                _held.Remove(_camera);
                Apply(_camera, OnTransform.IfDeferred, atTick: true);
            }
            // GameFov goes on at the tick as well: a scriptable pipeline sets the camera's view and
            // projection up before its begin-rendering callback, as it does the transform.
            ApplyFov(_camera);
            if (!_active || _secondary) return;
            CollectMirrors();
            foreach (Camera m in _mirrors)
            {
                if (MemberPath.IsNull(m)) continue;
                _held.Remove(m);
                Apply(m, OnTransform.IfDeferred, atTick: true);
                // A scriptable pipeline sets the camera's view up before its begin-rendering callback.
                TurnForOwnFov(m);
            }
        }

        /// <summary>
        /// For the scene's cameras to draw by hand this frame (3D's second eye, or both): what the tick put on
        /// came off as each of them drew.
        /// </summary>
        public void PoseAgain()
        {
            _posedFrame = -1;
            PoseForRender(Time.frameCount);
        }

        // What the rig's camera is drawn with stays on it between its renders.
        private bool _keepsView;

        /// <summary>
        /// The rig's camera is about to draw several times for one picture, and the game reads it in between: what a
        /// render has on it stays on until LetGoOfView.
        /// </summary>
        public void KeepView()
        {
            if (MemberPath.IsNull(_camera)) return;
            if (!DrawsEye) OnPreRender(_camera);
            _keepsView = true;
        }

        public void LetGoOfView()
        {
            if (!_keepsView) return;
            _keepsView = false;
            if (!DrawsEye) OnPostRender(_camera);
        }

        /// <summary>A camera the head turns and never moves ([camera] mirror_turn): a far layer at a scale of its own.</summary>
        public bool OnlyTurns(Camera cam) => _camera != null && KindOf(cam) == MirrorKind.Turn;

        /// <summary>
        /// With PosesAtTick, a camera posed at the tick that did not draw still carries the pose
        /// (and GameFov): it comes off before the game's next Update reads the camera.
        /// </summary>
        public void TakeOffLeftover()
        {
            if (!PosesAtTick) return;
            // Taken off in the opposite order it went on: GameFov, then the pose.
            if (_fovSaved.Count > 0)
                foreach (Camera c in new List<Camera>(_fovSaved.Keys)) UndoFov(c);
            if (_applied.Count > 0)
                foreach (Camera c in AppliedCameras()) Undo(c);
        }

        internal void OnPreRender(Camera cam)
        {
            if (DrawsEye)
            {
                BeforeEyeDraws(cam);
                return;
            }
            if (_keepsView && ReferenceEquals(cam, _camera)) return;
            if (_heldViews.Lifted) _heldAgain.Add(cam);
            ReleaseFovHold(cam);
            if (_active && Tracks(cam))
            {
                // The game's camera code may run after the host's LateUpdate: read where the game
                // left its camera for this frame's render.
                if (ReferenceEquals(cam, _camera) && _applied.Count == 0) _cleanFrame = -1;
                if (PosesAtTick && _applied.TryGetValue(cam, out AppliedState posed))
                {
                    // Posed at the tick. A camera hung under the tracked one rode its transform then;
                    // if the tracked one has drawn and been put back since, it draws on its own pose.
                    if (!posed.Moved && !ReferenceEquals(cam, _camera) && !TransformMoved(_camera)) Undo(cam);
                    // Body on $item: this player's head is shrunk only for its own camera's render.
                    else if (ReferenceEquals(cam, _camera) && FirstPerson != null && FirstPerson.OnItem)
                        FirstPerson.ShrinkHead(NearOrAtEye);
                }
                _held.Remove(cam);
                Apply(cam);
            }
            // GameFov whatever the gates say: it is the picture's FOV, not the head pose. The
            // rig's camera takes it, and a camera it tracks drawn at the same FOV (a layer of the
            // same picture); one at another FOV (a weapon's own) keeps it, as the game's FOV
            // setting leaves it. With PosesAtTick the rig's camera took it at the tick already.
            if (ReferenceEquals(cam, _camera) || (Tracks(cam) && cam.fieldOfView == MainGameFov())) ApplyFov(cam);
            if (_active && Tracks(cam)) TurnForOwnFov(cam);
        }

        internal void OnPostRender(Camera cam)
        {
            if (_keepsView && ReferenceEquals(cam, _camera)) return;
            if (DrawsEye)
            {
                Undo(cam);
                return;
            }
            // hold = "frame" keeps the projection drawn at GameFov, or at first person's or the
            // swoop's FOV, on between renders as it keeps the view: the built-in pipeline takes a
            // camera's previous frame matrices for motion vectors from the camera outside its
            // render, and the game's FOV there against the drawn one in the render streaks every
            // pixel out from the centre under the game's motion blur.
            bool holdFov = _profile.Apply.HoldFrame && _builtInPipeline && !MemberPath.IsNull(cam) &&
                (_fovSaved.ContainsKey(cam) || (_applied.TryGetValue(cam, out AppliedState posed) && posed.Projected));
            Matrix4x4 drawn = !holdFov ? default(Matrix4x4)
                : GetNonJittered != null ? GetNonJittered(cam)
                : cam.projectionMatrix;
            // Taken off in the opposite order it went on: GameFov, then the pose.
            UndoFov(cam);
            if (_applied.ContainsKey(cam)) Undo(cam, keepView: _profile.Apply.HoldFrame);
            // First person draws an orthographic camera in perspective.
            if (!holdFov || cam.orthographic) return;
            cam.projectionMatrix = drawn;
            if (SetNonJittered != null) SetNonJittered(cam, drawn);
            _fovHeld.Add(cam);
        }

        /// <summary>Puts the head pose on one camera now, for its render.</summary>
        public void Apply(Camera cam) => Apply(cam, OnTransform.IfDeferred, atTick: false);

        /// <summary>
        /// Puts the head pose back on a camera a clean [[scope]] took it off. onTransform: its
        /// transform carried the pose then (TransformMoved), and carries it again.
        /// </summary>
        public void Reapply(Camera cam, bool onTransform)
        {
            Apply(cam, onTransform ? OnTransform.Always : OnTransform.Never, atTick: false);
            TurnForOwnFov(cam);
        }

        /// <summary>Whether the pose goes on a camera's transform as well as its view matrix in view_matrix mode.</summary>
        internal enum OnTransform
        {
            Never,
            // For a render: deferred lights and shadows read the transform.
            IfDeferred,
            Always,
        }

        // atTick: posed at the frame tick for every player at once (PosesAtTick), so the per-player
        // head shrink waits for this camera's own render (OnPreRender).
        private void Apply(Camera cam, OnTransform onTransform, bool atTick)
        {
            if (_applied.ContainsKey(cam) || _camera == null) return;
            // A scope's method poses the camera between renders; ApplyScope puts a held projection back after.
            ReleaseFovHold(cam);
            // Checked before anything is changed, so a throw leaves no pose on without a record.
            if (_firstPersonView && !_flying && cam.orthographic && FirstPerson.Section.Fov <= 0)
                throw new InvalidOperationException("[first_person] camera " + cam.name + " is orthographic, so the profile must give a fov");
            UpdateDelta();
            var a = new AppliedState();
            PutPoseOn(cam, onTransform, ref a);
            float near = PutLensOn(cam, ref a, out bool leanNear);
            if (near != cam.nearClipPlane) PutNearClipOn(cam, near, leanNear, ref a);
            if (a.Projected)
            {
                // A projection set in OnPreCull (post-processing's temporal antialiasing jitter) was
                // built from the game's field of view and clip planes, and the render keeps it.
                ResetProjection(cam);
            }
            _applied[cam] = a;
            // Followed things are carried before the head is shrunk and dropped after it is put back
            // (Undo), so neither reads them under a shrunk bone.
            if (ReferenceEquals(cam, _camera)) Applied?.Invoke();
            // Body on $item: this player's head is shrunk while its own camera renders, and only then,
            // so the other players' views and the physics between frames see it whole.
            if (!atTick && ReferenceEquals(cam, _camera) && FirstPerson != null && FirstPerson.OnItem)
                FirstPerson.ShrinkHead(NearOrAtEye);
        }

        // The pose on the camera's view matrix or its transform, as the mode says.
        private void PutPoseOn(Camera cam, OnTransform onTransform, ref AppliedState a)
        {
            Transform t = cam.transform;
            // A camera hung under the tracked one, drawn while the tracked one's transform carries
            // the pose (a Render() from the game's render callback), has moved with it already.
            // So has one that an image effect has just put where the tracked one drew.
            bool carried = !ReferenceEquals(cam, _camera) && TransformMoved(_camera) && (t.IsChildOf(_camera.transform)
                || (ImageEffects.On(_camera) && t.position == _camera.transform.position && t.rotation == _camera.transform.rotation));
            if (carried)
            {
                if (_mode == ApplyMode.ViewMatrix) cam.ResetWorldToCameraMatrix();
            }
            else if (_mode == ApplyMode.ViewMatrix)
            {
                cam.ResetWorldToCameraMatrix();
                MirrorKind kind = KindOf(cam);
                Matrix4x4 view = ViewMatrixOf(cam.worldToCameraMatrix, kind);
                bool deferred = onTransform == OnTransform.IfDeferred && RendersDeferred(cam);
                // The view matrix stays set too, so the geometry keeps the pose even where
                // a render callback of the game's puts the transform back.
                if (onTransform == OnTransform.Always || deferred) MoveTransform(t, kind, ref a);
                if (deferred && _loggedFor.Add("deferred", cam.GetInstanceID()) && !_secondary)
                    Log.Line("view: camera " + cam.name + " renders deferred, whose lights and shadows read the camera's transform, so the pose goes on its transform for the render as well as on its view matrix");
                cam.worldToCameraMatrix = view;
            }
            else
            {
                MoveTransform(t, KindOf(cam), ref a);
            }
        }

        // A camera's view matrix with the pose on, from the game's own. Unity's view matrix is
        // the inverse of the camera's world pose with z flipped, so a move in the camera's own
        // frame (world pose * L) goes on as flip * L^-1 * flip to the left of it.
        private Matrix4x4 ViewMatrixOf(Matrix4x4 own, MirrorKind kind)
        {
            if (kind == MirrorKind.World) return own * _viewInv;
            Matrix4x4 local = kind == MirrorKind.Local ? _local : Matrix4x4.TRS(Vector3.zero, _localRot, Vector3.one);
            Matrix4x4 flip = Matrix4x4.Scale(new Vector3(1, 1, -1));
            return flip * local.inverse * flip * own;
        }

        // The lens first person and the swoop draw through goes on the camera. The near clip the
        // camera is to draw with; `leanNear` when that is the lean's.
        private float PutLensOn(Camera cam, ref AppliedState a, out bool leanNear)
        {
            leanNear = false;
            if (_flying || _firstPersonView)
            {
                a.Projected = true;
                a.Orthographic = cam.orthographic;
                a.Fov = cam.fieldOfView;
                if (_flying)
                {
                    // The flown field of view on the game's own projection.
                    cam.fieldOfView = _flownFov;
                }
                else
                {
                    cam.orthographic = false;
                    if (FirstPerson.Section.Fov > 0) cam.fieldOfView = (float)FirstPerson.Section.Fov;
                }
                // The eye's far plane, for the whole of a flight too, so it does not jump at either end.
                if (FirstPerson.Section.FarClipM > 0 && KindOf(cam) != MirrorKind.Turn)
                {
                    a.Far = cam.farClipPlane;
                    a.FarChanged = true;
                    cam.farClipPlane = (float)FirstPerson.Section.FarClipM;
                }
                // The eye's near clip, so the head a flight passes over does not cut through. A far
                // layer at its own scale keeps its own clip planes.
                return KindOf(cam) == MirrorKind.Turn ? cam.nearClipPlane : (float)FirstPerson.Section.NearClipM;
            }
            if (cam.nearClipPlane < _profile.Camera.MinNearClip) return (float)_profile.Camera.MinNearClip;
            if (LeanNearClip > 0 && LeanNearClip < cam.nearClipPlane && !cam.orthographic && Mathf.Abs(cam.nearClipPlane - LeanNearFrom) <= LeanNearFrom * ClipTolerance)
            {
                leanNear = true;
                return LeanNearClip;
            }
            return cam.nearClipPlane;
        }

        private void PutNearClipOn(Camera cam, float near, bool leanNear, ref AppliedState a)
        {
            a.Near = cam.nearClipPlane;
            a.NearChanged = true;
            Matrix4x4 own = cam.projectionMatrix;
            cam.nearClipPlane = near;
            bool drawn = a.Projected || cam.orthographic || KeepNearInProjection(cam, own, near, ref a);
            if (leanNear && ReferenceEquals(cam, _camera)) _leanNearRefused = drawn ? null : cam;
            if (leanNear && drawn && _loggedFor.Add("lean near", cam.GetInstanceID()) && !_secondary)
                Log.Line(string.Format(CultureInfo.InvariantCulture,
                    "camera {0} draws with its near clip in from {1:0.###} to {2:0.###} m, for [vr] near_clip_m or for a lean that holds the eye near something",
                    cam.name, a.Near, cam.nearClipPlane));
        }

        private void MoveTransform(Transform t, MirrorKind kind, ref AppliedState a)
        {
            a.Moved = true;
            a.Position = t.position;
            a.Rotation = t.rotation;
            a.ViewInv = _viewInv;
            a.ViewRotInv = Quaternion.Inverse(_viewRot);
            if (kind == MirrorKind.World)
            {
                t.position = _view.MultiplyPoint3x4(a.Position);
                t.rotation = _viewRot * a.Rotation;
                return;
            }
            // Put back where it stood (Undo); transform_relative is refused with these at load.
            if (kind == MirrorKind.Local) t.position = a.Position + a.Rotation * _local.MultiplyPoint3x4(Vector3.zero);
            t.rotation = a.Rotation * _localRot;
        }

        // Deferred shading on the built-in pipeline. Under a scriptable pipeline the property
        // says nothing about how it lights.
        internal bool RendersDeferred(Camera cam)
        {
            if (!_builtInPipeline) return false;
            if (ActualRenderingPath == null) throw new InvalidOperationException("UnityEngine.Camera has no actualRenderingPath in this Unity build");
            string path = ActualRenderingPath.GetValue(cam, null).ToString();
            return path == "DeferredShading" || path == "DeferredLighting";
        }

        /// <summary>Whether the pose is on this camera's transform right now, not on its view matrix alone.</summary>
        public bool TransformMoved(Camera cam) => cam != null && ((_applied.TryGetValue(cam, out AppliedState a) && a.Moved) || ImageEffects.On(cam));

        /// <summary>The camera has the pose or GameFov on.</summary>
        internal bool IsOn(Camera cam) => _applied.ContainsKey(cam) || _fovSaved.ContainsKey(cam);

        /// <summary>The cameras the pose goes on.</summary>
        internal IEnumerable<Camera> Posed()
        {
            if (!MemberPath.IsNull(_camera)) yield return _camera;
            foreach (Camera c in _mirrors)
            {
                if (!MemberPath.IsNull(c)) yield return c;
            }
        }

        /// <summary>Whether the tracked camera's render puts the pose on its transform, so what hangs under it is drawn moved with the head.</summary>
        public bool PosesTransform(Camera cam) => _mode != ApplyMode.ViewMatrix || RendersDeferred(cam);

        /// <summary>
        /// Where something that hangs under a camera whose transform carries the pose (TransformMoved)
        /// would be with the camera clean, from where it is now.
        /// </summary>
        public void UnderCleanCamera(ref Vector3 position, ref Quaternion rotation)
        {
            UpdateDelta();
            position = _viewInv.MultiplyPoint3x4(position);
            rotation = Quaternion.Inverse(_viewRot) * rotation;
        }

        /// <summary>Takes the head pose off one camera.</summary>
        public void Undo(Camera cam) => Undo(cam, keepView: false);

        private void Undo(Camera cam, bool keepView)
        {
            if (!_applied.TryGetValue(cam, out AppliedState a)) return;
            if (ReferenceEquals(cam, _camera) && FirstPerson != null && FirstPerson.OnItem) FirstPerson.ShrinkHead(false);
            if (ReferenceEquals(cam, _camera)) Undoing?.Invoke();
            _applied.Remove(cam);
            if (MemberPath.IsNull(cam)) return;
            if (_mode == ApplyMode.ViewMatrix)
            {
                if (a.Moved)
                {
                    Transform t = cam.transform;
                    t.position = a.Position;
                    t.rotation = a.Rotation;
                }
                if (!keepView) cam.ResetWorldToCameraMatrix();
                else if (!_held.Contains(cam)) _held.Add(cam);
            }
            else if (a.Moved)
            {
                Transform t = cam.transform;
                if (_mode == ApplyMode.Transform)
                {
                    t.position = a.Position;
                    t.rotation = a.Rotation;
                }
                else
                {
                    t.position = a.ViewInv.MultiplyPoint3x4(t.position);
                    t.rotation = a.ViewRotInv * t.rotation;
                }
            }
            // A transform mode turns the view matrix only for a camera's own FOV.
            if (_mode != ApplyMode.ViewMatrix && a.Turned) cam.ResetWorldToCameraMatrix();
            if (a.NearChanged) cam.nearClipPlane = a.Near;
            if (a.ProjectionKept && cam.projectionMatrix == a.Written)
            {
                cam.projectionMatrix = a.Projection;
                if (SetNonJittered != null) SetNonJittered(cam, a.NonJittered);
            }
            if (a.FarChanged) cam.farClipPlane = a.Far;
            if (a.Projected)
            {
                cam.orthographic = a.Orthographic;
                cam.fieldOfView = a.Fov;
                ResetProjection(cam);
            }
        }


        public bool IsApplied(Camera cam) => cam != null && _applied.ContainsKey(cam);

        public bool AnyApplied => _applied.Count > 0;

        /// <summary>Every camera the pose is on right now, for a clean scope to lift it from.</summary>
        public List<Camera> AppliedCameras() => new List<Camera>(_applied.Keys);
    }
}
