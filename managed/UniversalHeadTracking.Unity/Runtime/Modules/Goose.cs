// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections;
using System.Collections.Generic;
using System.Reflection;
using HarmonyLib;
using UniversalHeadTracking.Unity.Pose;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime.Modules
{
    /// <summary>
    /// Marks a camera with the goose whose view it draws, for [players]: player one's is the
    /// game's own camera, player two's the copy this module makes.
    /// </summary>
    public sealed class GooseView : MonoBehaviour
    {
        public int Player;
    }

    /// <summary>
    /// Untitled Goose Game from each goose's head (untitled-goose-game-headtracking
    /// FirstPerson/FirstPersonView.cs, GamePatches.cs, GameTypes.cs, Sky.cs).
    /// <para>
    /// Player one's eye is the profile's [first_person] on the game's camera; this module turns it
    /// the way its view faces. The view's yaw is turned only by the mouse and a pad's right stick;
    /// the goose's body is held on it and the move stick walks the goose the way it points in the
    /// view, sideways and backward included (<see cref="GooseControls"/>). The game's camera code
    /// still runs as stock: its rig decides who is awake, what is in reach and what plays.
    /// </para>
    /// <para>
    /// With two geese in play the screen is split, top and bottom up to 1.9:1, side by side wider.
    /// The game's camera draws player one; a copy of it, with the same effects, draws player two
    /// from its goose's eye. Both carry a <see cref="GooseView"/> for [players], which gives each its
    /// own tracker. The game's rules for two geese on one screen (the tether, props and villagers
    /// live only near the shared camera's centre, a controller handed to player two) are replaced
    /// while split.
    /// </para>
    /// </summary>
    [Module("unity.goose.first_person")]
    public sealed partial class GooseFirstPerson : Module
    {
        private const string HarmonyId = "headstart.unity.goose";

        // A screen wider than this splits left and right.
        private const float WidestStackedAspect = 1.9f;
        // The game keeps a villager thinking within this distance of its camera rig's centre
        // (CullingManager.boundingDistance), or anywhere its camera can see them.
        private const float PeopleAwakeDistance = 15f;
        private const float PeopleCheckSeconds = 0.2f;
        // Past this distance from the camera rig's centre the game switches a prop's grabbing and
        // sounds off (Prop.Update, Floaties.isNowDistant).
        private const float PropDistance = 18f;
        // Further than any two places in the village are from each other.
        private const float NoStrainDistance = 1e6f;
        private const float NoStick = 1e-4f;
        // The game's own axis, in its InputManager (globalgamemanagers).
        private const string MouseAxis = "Mouse X";
        // Not in the stubs this is built against; the game's Unity 2018.4 has it.
        private static readonly PropertyInfo IsFocused = typeof(Application).GetProperty("isFocused", BindingFlags.Public | BindingFlags.Static);

        private static readonly Rect WholeScreen = new Rect(0f, 0f, 1f, 1f);
        private static readonly Rect TopHalf = new Rect(0f, 0.5f, 1f, 0.5f);
        private static readonly Rect BottomHalf = new Rect(0f, 0f, 1f, 0.5f);
        private static readonly Rect LeftHalf = new Rect(0f, 0f, 0.5f, 1f);
        private static readonly Rect RightHalf = new Rect(0.5f, 0f, 0.5f, 1f);

        private static GooseFirstPerson _self;

        private sealed class PlayerView
        {
            public bool Active;
            public MonoBehaviour Goose;
            public Vector3 GoosePosition;
            public Transform Head;
            public Transform Steering;
            // The view's yaw, and the body's: turned by the look input alone.
            public float Yaw;
            // What the game read off the move stick this frame, a direction in the world.
            public Vector3 Stick;
            // The way the goose travels: the stick's direction when it was last pushed, or the way
            // the game last sent it (a shoo, the end of a drag, its facing when first person began).
            public Vector3 Way;
            public Camera Camera;
        }

        private readonly PlayerView[] _players = { new PlayerView(), new PlayerView() };
        private readonly Harmony _harmony = new Harmony(HarmonyId);
        private readonly GooseSky _sky = new GooseSky();

        private FirstPersonSection _section;
        private bool _firstPersonView;
        private Camera _camera;
        private Camera _second;
        private KeyValuePair<Behaviour, Behaviour>[] _effectTwins;
        private object[] _depthOfField = new object[0];
        private bool[] _depthOfFieldWasActive = new bool[0];
        private int _activeCount;
        private IList _geese;
        private float _nextPeopleCheck;
        private bool _secondViewCheckDue;
        private bool _cursorHeld;
        private int _cursorWas;
        private int _lockedFrame = -1;
        // Application.isFocused's getter, asked each frame: through PropertyInfo.GetValue it boxes.
        private Func<bool> _focused;

        public override void Start()
        {
            ReadProfile();
            if (IsFocused == null) throw new MissingMemberException("unity.goose.first_person: this Unity has no Application.isFocused, so the mouse cannot be held only while the game has focus");
            _focused = (Func<bool>)Delegate.CreateDelegate(typeof(Func<bool>), IsFocused.GetGetMethod());
            _self = this;
            FindGameMembers();
            // Unity throws for an axis its input settings do not define: found now, not mid-game.
            Input.GetAxisRaw(MouseAxis);
            Context.Rig.FirstPerson.Facing = FacingOfPlayerOne;
            PatchGame();
            Camera.onPreCull += OnPreCull;
            Camera.onPostRender += OnPostRender;
            Canvas.willRenderCanvases += PlaceSecondView;
        }

        private void ReadProfile()
        {
            Context.Reader.OnlyKeys(Context.Settings, "[[module]] unity.goose.first_person", "name");
            _section = Context.Profile.FirstPerson;
            if (_section == null) Context.Reader.Fail("unity.goose.first_person needs the profile's [first_person]");
            if (!(_section.FarClipM > GooseSky.Radius))
                Context.Reader.Fail("unity.goose.first_person needs [first_person] far_clip_m beyond the sky's " + GooseSky.Radius + " m");
            if (Context.Profile.Players == null || Context.Profile.Players.Count != 2)
                Context.Reader.Fail("unity.goose.first_person needs [players] count = 2, listing the GooseView cameras");
        }

        public override void Dispose()
        {
            Camera.onPreCull -= OnPreCull;
            Camera.onPostRender -= OnPostRender;
            Canvas.willRenderCanvases -= PlaceSecondView;
            _harmony.UnpatchAll(HarmonyId);
            if (_camera != null)
            {
                for (int i = 0; i < _players.Length; i++)
                {
                    if (_players[i].Active) Leave(_players[i]);
                }
                _camera.rect = WholeScreen;
                SetDepthOfField(false, AnyActive);
            }
            ForgetWorld();
            _sky.Dispose();
            Context.Rig.FirstPerson.Facing = null;
            if (_self == this) _self = null;
        }

        public override void LateUpdate(bool applying, HeadPose head)
        {
            CameraRig rig = Context.Rig;
            _firstPersonView = rig.Camera != null && (rig.Active || rig.Inside) && rig.FirstPersonView;
        }

        private bool Split => _activeCount == 2;

        private bool AnyActive => _activeCount > 0;

        // ---- The view each goose is seen from ------------------------------------------------

        private Quaternion FacingOfPlayerOne()
        {
            PlayerView p = _players[0];
            if (p.Active) return Quaternion.Euler(0f, p.Yaw, 0f);
            IList geese = _geese;
            var goose = geese == null || geese.Count == 0 ? null : geese[0] as MonoBehaviour;
            return Quaternion.Euler(0f, goose == null ? 0f : goose.transform.eulerAngles.y, 0f);
        }

        private static void BeforeStockCamera(object __instance) => _self?.RestoreStockCamera(__instance);

        private static void AfterStockCamera() => _self?.PlaceCameras();

        // The game's framing reads its camera's aspect, which is half the screen's while split.
        private void RestoreStockCamera(object cameraManager)
        {
            var camera = (Camera)_cameraManagerCamera.GetValue(cameraManager);
            if (!ReferenceEquals(camera, _camera))
            {
                ForgetWorld();
                _camera = camera;
                _depthOfField = DepthOfFieldEffects();
                _depthOfFieldWasActive = new bool[_depthOfField.Length];
                return;
            }
            if (Split) camera.rect = WholeScreen;
        }

        private void PlaceCameras()
        {
            if (_camera == null) return;
            if (_camera.GetComponent<GooseView>() == null) _camera.gameObject.AddComponent<GooseView>().Player = 0;
            _geese = Geese();
            int activeCount = EnterAndLeaveViews();
            if (activeCount != _activeCount) ActiveCountChanged(activeCount);
            AssignCameras();
            if (Split && Time.unscaledTime >= _nextPeopleCheck)
            {
                _nextPeopleCheck = Time.unscaledTime + PeopleCheckSeconds;
                WakePeopleNearEitherGoose();
            }
            TurnViews();
            PlaceSecondView();
        }

        private int EnterAndLeaveViews()
        {
            IList geese = _geese;
            int activeCount = 0;
            for (int i = 0; i < _players.Length; i++)
            {
                MonoBehaviour goose = geese != null && i < geese.Count ? geese[i] as MonoBehaviour : null;
                bool active = _firstPersonView && goose != null && goose.isActiveAndEnabled;
                PlayerView p = _players[i];
                if (active && (!p.Active || !ReferenceEquals(goose, p.Goose))) Enter(p, goose);
                else if (!active && p.Active) Leave(p);
                if (active)
                {
                    p.GoosePosition = goose.transform.position;
                    activeCount++;
                }
            }
            return activeCount;
        }

        private void ActiveCountChanged(int activeCount)
        {
            SetDepthOfField(activeCount > 0, AnyActive);
            _activeCount = activeCount;
            if (Split) FaceThoughtsTo(_camera);
            Log.Line(activeCount == 0 ? "goose: the game has the camera"
                : activeCount == 1 ? "goose: first person" : "goose: first person, split for two players");
        }

        // The look input turns each view while the game takes gameplay input, time runs and the
        // game has focus. The mouse turns the view of the player who holds it, and is held (locked
        // to the middle of the window) for as long as it does.
        private void TurnViews()
        {
            bool looking = Gameplay() && Time.deltaTime > 0f && _focused();
            bool mouse = false;
            foreach (PlayerView p in _players)
            {
                if (!p.Active) continue;
                if (looking)
                {
                    object player = _goosePlayer.GetValue(p.Goose);
                    bool hasMouse = HasMouse(player) || HasKeyboard(player);
                    mouse |= hasMouse;
                    // The frame after the lock is skipped in case the warp to the middle reads as a move.
                    float turned = hasMouse && _cursorHeld && Engine.CursorLocked && Time.frameCount != _lockedFrame + 1 ? Input.GetAxisRaw(MouseAxis) : 0f;
                    p.Yaw = FirstPersonTurn.Turn(p.Yaw, turned, GooseControls.MouseDegreesPerUnit, LookStick(player), GooseControls.StickDegreesPerSecond, Time.deltaTime);
                }
                p.Steering.rotation = Quaternion.Euler(0f, p.Yaw, 0f);
            }
            HoldCursor(mouse);
        }

        private void HoldCursor(bool hold)
        {
            if (hold && !_cursorHeld)
            {
                _cursorWas = Engine.LockCursor();
                _lockedFrame = Time.frameCount;
            }
            // Put back only if it is still as this left it.
            else if (!hold && _cursorHeld && Engine.CursorLocked) Engine.RestoreCursorLock(_cursorWas);
            _cursorHeld = hold;
        }

        private void Enter(PlayerView p, MonoBehaviour goose)
        {
            if (p.Steering == null) p.Steering = new GameObject("HeadStart goose steering").transform;
            p.Goose = goose;
            p.Head = (Transform)_gooseHead.GetValue(goose);
            p.Yaw = goose.transform.eulerAngles.y;
            p.Stick = Vector3.zero;
            p.Way = Ahead(goose);
            p.Active = true;
            // The goose turns the stick into a world direction by this transform's yaw.
            _gooseSteering.SetValue(goose, p.Steering);
        }

        private void Leave(PlayerView p)
        {
            p.Active = false;
            if (p.Goose == null) return;
            if (_camera != null) _gooseSteering.SetValue(p.Goose, _camera.transform);
        }

        // Quitting to the title or resetting unloads the world with the game's camera and the
        // geese. The copy is in the menu's scene and stays, so it goes here.
        private void ForgetWorld()
        {
            if (_second != null)
            {
                _second.enabled = false;
                UnityEngine.Object.Destroy(_second.gameObject);
            }
            _second = null;
            _camera = null;
            _geese = null;
            foreach (PlayerView p in _players) p.Active = false;
            _activeCount = 0;
            HoldCursor(false);
        }

        private void AssignCameras()
        {
            bool split = Split;
            if (split && _second == null)
            {
                _second = CopyCamera(_camera);
                _effectTwins = EffectTwins(_camera, _second);
                Log.Line("goose: player two's view is drawn by a copy of the game's camera");
            }
            if (_second != null) _second.enabled = split;
            bool sideBySide = (float)Screen.width / Screen.height > WidestStackedAspect;
            _camera.rect = !split ? WholeScreen : sideBySide ? LeftHalf : TopHalf;
            if (split)
            {
                _second.rect = sideBySide ? RightHalf : BottomHalf;
                // The game switches effects on its camera as it runs (the blur behind the pause
                // menu); the copy follows.
                foreach (KeyValuePair<Behaviour, Behaviour> twin in _effectTwins) twin.Value.enabled = twin.Key.enabled;
            }
            _players[0].Camera = _camera;
            _players[1].Camera = _second;
        }

        // Copied while inactive, so the copy's components do not start before the one that must
        // not exist twice is taken off it.
        private Camera CopyCamera(Camera main)
        {
            GameObject source = main.gameObject;
            source.SetActive(false);
            GameObject copy = UnityEngine.Object.Instantiate(source);
            source.SetActive(true);
            copy.name = "HeadStart second goose camera";
            // The game finds its camera by tag.
            copy.tag = "Untagged";
            UnityEngine.Object.DestroyImmediate(copy.GetComponent(_postProcessingManagerType));
            while (copy.transform.childCount > 0) UnityEngine.Object.DestroyImmediate(copy.transform.GetChild(0).gameObject);
            copy.GetComponent<GooseView>().Player = 1;
            copy.SetActive(true);
            Camera camera = copy.GetComponent<Camera>();
            camera.fieldOfView = (float)_section.Fov;
            camera.nearClipPlane = (float)_section.NearClipM;
            camera.farClipPlane = (float)_section.FarClipM;
            return camera;
        }

        private static KeyValuePair<Behaviour, Behaviour>[] EffectTwins(Camera main, Camera copy)
        {
            var twins = new List<KeyValuePair<Behaviour, Behaviour>>();
            foreach (Behaviour effect in main.gameObject.GetComponents<Behaviour>())
            {
                if (effect is Camera || effect is GooseView) continue;
                var twin = copy.GetComponent(effect.GetType()) as Behaviour;
                if (twin != null) twins.Add(new KeyValuePair<Behaviour, Behaviour>(effect, twin));
            }
            return twins.ToArray();
        }

        // Player two's clean eye, between renders; [players] puts its head pose on in the render.
        // Placed again once every LateUpdate is over: the neck is posed by inverse kinematics in
        // LateUpdate, after the game's camera code may have run.
        private void PlaceSecondView()
        {
            PlayerView p = _players[1];
            if (!p.Active || _second == null || MemberPath.IsNull(p.Head)) return;
            Quaternion rotation = Quaternion.Euler(0f, p.Yaw, 0f);
            double[] o = _section.EyeOffsetM;
            _second.transform.position = p.Head.position + rotation * new Vector3((float)o[0], (float)o[1], (float)o[2]);
            _second.transform.rotation = rotation;
        }

        private void OnPreCull(Camera camera)
        {
            // The one place this runs once the world is gone: the game's camera code, which drives
            // the rest, went with it.
            if (AnyActive && _camera == null)
            {
                ForgetWorld();
                return;
            }
            bool first = _players[0].Active && ReferenceEquals(camera, _camera) && Context.Rig.FirstPersonView;
            bool second = _players[1].Active && ReferenceEquals(camera, _second);
            if (!first && !second) return;
            _sky.Show(camera);
            // The game turns a thought bubble to its camera in Update, where the camera carries
            // no head pose and, split, is one player's only.
            FaceThoughtsTo(camera);
            if (second && _secondViewCheckDue)
            {
                _secondViewCheckDue = false;
                WakePeopleInView(camera);
            }
        }

        private void OnPostRender(Camera camera)
        {
            if (!ReferenceEquals(camera, _camera) && !ReferenceEquals(camera, _second)) return;
            _sky.Hide();
        }

        // ---- What the game does with a far camera, or one screen for two geese --------------

        // The game's depth of field is tuned for a camera some twenty metres away.
        private void SetDepthOfField(bool firstPerson, bool wasFirstPerson)
        {
            if (firstPerson == wasFirstPerson) return;
            for (int i = 0; i < _depthOfField.Length; i++)
            {
                if (firstPerson)
                {
                    _depthOfFieldWasActive[i] = (bool)_effectActive.GetValue(_depthOfField[i]);
                    _effectActive.SetValue(_depthOfField[i], false);
                }
                else
                {
                    _effectActive.SetValue(_depthOfField[i], _depthOfFieldWasActive[i]);
                }
            }
        }

        // A villager's thought bubble, turned to one camera.
        private void FaceThoughtsTo(Camera camera)
        {
            IList people = People();
            for (int i = 0; i < people.Count; i++)
            {
                object imagines = _brainImagines.GetValue(people[i]);
                _imaginesCamera.SetValue(imagines, camera);
                // Reposition reads both. A villager can hold a bubble object with no thought in it.
                if (!MemberPath.IsNull(_imaginesObject.GetValue(imagines)) && !MemberPath.IsNull(_imaginesIdeal.GetValue(imagines)))
                    _imaginesReposition.Invoke(imagines, null);
            }
        }

        private bool IsNearAGoose(Vector3 position, float distance)
        {
            foreach (PlayerView p in _players)
            {
                if (p.Active && (p.GoosePosition - position).sqrMagnitude <= distance * distance) return true;
            }
            return false;
        }

        // The game wakes a villager near its camera rig's centre or in its camera's view. Far
        // apart, the rig follows one goose only, and the game's camera is one player's only.
        private void WakePeopleNearEitherGoose()
        {
            foreach (object person in People())
            {
                if (IsAsleep(person) && IsNearAGoose(((MonoBehaviour)person).transform.position, PeopleAwakeDistance)) Wake(person);
            }
            _secondViewCheckDue = true;
        }

        private void WakePeopleInView(Camera camera)
        {
            foreach (object person in People())
            {
                if (!IsAsleep(person)) continue;
                Vector3 v = camera.WorldToViewportPoint(((MonoBehaviour)person).transform.position);
                if (v.z > 0f && v.z < camera.farClipPlane && v.x > 0f && v.x < 1f && v.y > 0f && v.y < 1f) Wake(person);
            }
        }

        private PlayerView ViewOf(object goose)
        {
            foreach (PlayerView p in _players)
            {
                if (p.Active && ReferenceEquals(p.Goose, goose)) return p;
            }
            return null;
        }
    }
}
