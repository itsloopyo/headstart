// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// Takelings House Party is a MonoBleedingEdge game on URP: nothing here exists for net35.
#if !NET35
using System;
using System.Collections;
using System.Collections.Generic;
using System.Reflection;
using HarmonyLib;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;
using UnityEngine.Rendering;
using UnityEngine.SceneManagement;

namespace UniversalHeadTracking.Unity.Runtime.Modules
{
    /// <summary>Marks a camera with the split-screen view it draws, for [players]: 0 is the first TV player on this machine.</summary>
    public sealed class TakelingsView : MonoBehaviour
    {
        public int Player;
    }

    /// <summary>
    /// Takelings House Party's TV players, each from their own takeling's head on a part of the
    /// screen, in the minigames the profile names.
    /// <para>
    /// The game draws every TV player on one shared camera (TakelingViewCam, driven by
    /// Cinemachine) and the VR player in the headset. While a round is in play the shared camera
    /// stops drawing and each local TV player gets a copy of it, placed at their takeling's eye
    /// and carrying a <see cref="TakelingsView"/>, which [players] gives its own tracker. A
    /// player without a takeling (between a death and the respawn) sees the shared camera's view
    /// in their part. Cells the players leave over show the shared camera itself. The VR player's
    /// view is not touched.
    /// </para>
    /// <para>
    /// The game moves a takeling along the stick read against the shared camera's yaw, turns it to
    /// face where it moves, and its controls have no look axis. In a view of its own it plays like
    /// a modern shooter (owner, 2026-11-23): the move keys or stick strafe, walk back and walk
    /// where the view faces, the mouse (for the player Rewired gives it to) or a pad's right
    /// stick turns and pitches the view, and the takeling's body turns to face the view. A player
    /// with neither (the phone controller has one stick) turns the view with the stick's across
    /// instead, and walks only forward and back in it. What the game draws only for its shared
    /// camera (ghosts of respawned takelings, silhouettes behind walls) is drawn for every view,
    /// and the HUD that was drawn on the shared camera, with what its overlay cameras draw over
    /// it (the VR player's portrait in Garden Rush), goes over the whole screen, and under the
    /// game's menus.
    /// </para>
    /// </summary>
    [Module("unity.takelings.split_screen")]
    public sealed partial class TakelingsSplitScreen : Module
    {
        private const string HarmonyId = "headstart.unity.takelings";
        private const string HeadBone = "TakelingRig_Head";
        private const float RendererRefreshSeconds = 1f;
        private const string Untagged = "Untagged";
        private const string MainCamera = "MainCamera";

        private static readonly Rect WholeScreen = new Rect(0f, 0f, 1f, 1f);

        private static TakelingsSplitScreen _self;

        private sealed class View
        {
            public int Index;
            public object Player;
            public int InputId;
            public string Name;
            public Camera Camera;
            public Component Takeling;
            public Transform Head;
            public float Yaw;
            public float Pitch;
            // No mouse and no pad with a right stick: the move stick's across turns the view.
            // Null until the view has first looked, so the first answer is logged.
            public bool? TurnsWithMove;
            public bool Spectating = true;
            public readonly List<Renderer> Body = new List<Renderer>();
            public ShadowCastingMode[] BodyWas = new ShadowCastingMode[0];
            public float BodyReadAt;
            public bool BodyHidden;
        }

        private readonly Harmony _harmony = new Harmony(HarmonyId);
        private readonly List<View> _views = new List<View>();
        private readonly List<KeyValuePair<Canvas, RenderMode>> _hud = new List<KeyValuePair<Canvas, RenderMode>>();
        private readonly HashSet<string> _logged = new HashSet<string>();

        private List<string> _scenes;
        private float _fovAt16By9;
        private float _nearClipM;
        private float _turnDegreesPerSecond;
        private float _mouseDegrees;
        private double[] _eyeOffset;

        private static readonly PropertyInfo IsFocused = typeof(Application).GetProperty("isFocused", BindingFlags.Public | BindingFlags.Static);
        // Application.isFocused's getter, asked each frame: through PropertyInfo.GetValue it boxes.
        private Func<bool> _focused;
        private bool _cursorHeld;
        private int _cursorWas;
        private int _lockedFrame = -1;

        private bool _split;
        private Camera _shared;
        private bool _sharedWasEnabled;
        private Rect _sharedWasRect;
        private string _sharedWasTag;
        private bool _hudOver;
        private float _screenAspect;
        private Action<ScriptableRenderContext, Camera> _begin;
        private Action<ScriptableRenderContext, Camera> _end;

        public override void Start()
        {
            ReadSettings();
            if (IsFocused == null) throw new MissingMemberException("unity.takelings.split_screen: this Unity has no Application.isFocused, so the mouse cannot be held only while the game has focus");
            _focused = (Func<bool>)Delegate.CreateDelegate(typeof(Func<bool>), IsFocused.GetGetMethod());
            _self = this;
            FindGameMembers();
            Patch(Method(_playerControllerType, "HandleMoveInput"), prefix: nameof(WalkInOwnView));
            Patch(Method(_movementControlsType, "RotateForward"), prefix: nameof(FaceOwnView));
            Patch(Method(_materialSwitcherType, "LWRPOnPreObjects"), prefix: nameof(BeforeSwitchPre));
            Patch(Method(_materialSwitcherType, "LWRPOnPostObjects"), prefix: nameof(BeforeSwitchPost));

            _begin = BeginCamera;
            _end = EndCamera;
            RenderPipelineManager.beginCameraRendering += _begin;
            RenderPipelineManager.endCameraRendering += _end;
            Log.Line("takelings: split screen in " + string.Join(", ", _scenes.ToArray()));
        }

        private void ReadSettings()
        {
            Profile.Reader r = Context.Reader;
            r.OnlyKeys(Context.Settings, "[[module]] unity.takelings.split_screen", "name", "scenes", "fov", "near_clip_m", "turn_degrees_per_second", "mouse_degrees", "eye_offset");
            _scenes = r.Strings(Context.Settings, "scenes");
            if (_scenes.Count == 0) r.Fail("unity.takelings.split_screen needs scenes, the minigames to split");
            _fovAt16By9 = (float)r.Number(Context.Settings, "fov", 70);
            if (!(_fovAt16By9 > 0 && _fovAt16By9 < 180)) r.Fail("unity.takelings.split_screen fov must be above 0 and below 180");
            _nearClipM = (float)r.Number(Context.Settings, "near_clip_m", 0.01);
            if (!(_nearClipM > 0)) r.Fail("unity.takelings.split_screen near_clip_m must be above 0");
            _turnDegreesPerSecond = (float)r.Number(Context.Settings, "turn_degrees_per_second", 150);
            if (!(_turnDegreesPerSecond > 0)) r.Fail("unity.takelings.split_screen turn_degrees_per_second must be above 0");
            _mouseDegrees = (float)r.Number(Context.Settings, "mouse_degrees", double.NaN);
            if (!(_mouseDegrees > 0)) r.Fail("unity.takelings.split_screen needs mouse_degrees, above 0");
            _eyeOffset = ReadEyeOffset(r);
            if (Context.Profile.Players == null) r.Fail("unity.takelings.split_screen needs [players], listing the TakelingsView cameras");
        }

        private double[] ReadEyeOffset(Profile.Reader r)
        {
            var offset = new double[3];
            if (!Context.Settings.Contains("eye_offset")) return offset;
            var o = Context.Settings["eye_offset"] as List<object>;
            if (o == null || o.Count != 3) r.Fail("unity.takelings.split_screen eye_offset must be [right, up, forward]");
            for (int i = 0; i < 3; i++)
            {
                if (o[i] is long l) offset[i] = l;
                else if (o[i] is double d) offset[i] = d;
                else r.Fail("unity.takelings.split_screen eye_offset must be [right, up, forward]");
            }
            return offset;
        }

        public override void Dispose()
        {
            RenderPipelineManager.beginCameraRendering -= _begin;
            RenderPipelineManager.endCameraRendering -= _end;
            _harmony.UnpatchAll(HarmonyId);
            Leave("the backend stopped");
            foreach (View v in _views)
            {
                if (!MemberPath.IsNull(v.Camera)) UnityEngine.Object.Destroy(v.Camera.gameObject);
            }
            _views.Clear();
            if (_self == this) _self = null;
        }

        private void Patch(MethodBase target, string prefix)
        {
            _harmony.Patch(target, prefix: new HarmonyMethod(typeof(TakelingsSplitScreen).GetMethod(prefix, BindingFlags.NonPublic | BindingFlags.Static)));
        }

        // ---- When to split, and for whom ---------------------------------------------------

        // First thing in the backend's LateUpdate, after the game's animation and before the
        // rigs read their cameras.
        public override void BeginFrame()
        {
            string reason = WhyNotSplit(out Camera shared, out List<object> players);
            if (reason != null)
            {
                Leave(reason);
                return;
            }
            if (_split && !ReferenceEquals(shared, _shared)) Leave("the shared camera changed");
            if (!SamePlayers(players)) TakePlayers(players);
            if (!_split) Enter(shared);
            Arrange();
            bool paused = Paused();
            HudOver(!paused);
            bool mouse = false;
            foreach (View v in _views) mouse |= Place(v, paused);
            HoldCursor(mouse && _focused());
        }

        private string WhyNotSplit(out Camera shared, out List<object> players)
        {
            shared = null;
            players = null;
            string scene = SceneManager.GetActiveScene().name;
            if (!_scenes.Contains(scene)) return "not a split minigame (" + scene + ")";
            object rules = _rulesCurrent.GetValue(null);
            if (MemberPath.IsNull(rules)) return "no round";
            string status = _rulesStatus.GetValue(rules, null).ToString();
            if (status != "InPlay") return "the round is not in play (" + status + ")";
            var viewCam = _viewCamInstance.GetValue(null) as Component;
            shared = MemberPath.IsNull(viewCam) ? null : viewCam.GetComponent<Camera>();
            if (MemberPath.IsNull(shared)) return "no shared camera";
            players = LocalTvPlayers();
            if (players.Count == 0) return "no TV player on this machine";
            if (players.Count > Context.Profile.Players.Count)
            {
                if (_logged.Add("too many|" + players.Count))
                    Log.Line("takelings: " + players.Count + " TV players, and [players] count gives trackers to " + Context.Profile.Players.Count);
                players.RemoveRange(Context.Profile.Players.Count, players.Count - Context.Profile.Players.Count);
            }
            return null;
        }

        // The TV players whose pads are on this machine, by player number.
        private List<object> LocalTvPlayers()
        {
            var list = new List<object>();
            object net = _netSingleton.GetValue(null, null);
            if (MemberPath.IsNull(net)) return list;
            ulong local = (ulong)_netLocalClientId.GetValue(net, null);
            var all = (IList)_partyTakelingPlayers.GetValue(null, null);
            foreach (object p in all)
            {
                if ((bool)_playerIsBot.GetValue(p, null) || (ulong)_playerClientId.GetValue(p, null) != local) continue;
                list.Add(p);
            }
            list.Sort((a, b) => ((int)_playerNum.GetValue(a, null)).CompareTo((int)_playerNum.GetValue(b, null)));
            return list;
        }

        private bool SamePlayers(List<object> players)
        {
            if (players.Count != _views.Count) return false;
            for (int i = 0; i < players.Count; i++)
            {
                if (!ReferenceEquals(players[i], _views[i].Player)) return false;
            }
            return true;
        }

        private void TakePlayers(List<object> players)
        {
            var kept = new List<Camera>();
            foreach (View v in _views)
            {
                ShowBody(v);
                if (!MemberPath.IsNull(v.Camera)) kept.Add(v.Camera);
            }
            _views.Clear();
            for (int i = 0; i < players.Count; i++)
            {
                object p = players[i];
                var v = new View
                {
                    Index = i,
                    Player = p,
                    InputId = (int)_playerControls.GetValue(p, null),
                    Name = _playerName.GetValue(p, null).ToString(),
                    Camera = i < kept.Count ? kept[i] : null,
                };
                if (v.Camera != null) v.Camera.GetComponent<TakelingsView>().Player = i;
                _views.Add(v);
                Log.Line("takelings: view " + (i + 1) + " is " + v.Name + " (player " + _playerNum.GetValue(p, null) + "), on the tracker at the UDP port + " + i);
            }
            for (int i = players.Count; i < kept.Count; i++) UnityEngine.Object.Destroy(kept[i].gameObject);
        }

        // ---- Splitting the screen ---------------------------------------------------------

        private void Enter(Camera shared)
        {
            _split = true;
            _shared = shared;
            _sharedWasEnabled = shared.enabled;
            _sharedWasRect = shared.rect;
            _sharedWasTag = shared.gameObject.tag;
            _screenAspect = 0;
            _hudOver = false;
            foreach (Canvas c in UnityEngine.Object.FindObjectsOfType<Canvas>())
            {
                if (c.renderMode != RenderMode.ScreenSpaceCamera || !ReferenceEquals(c.worldCamera, shared)) continue;
                _hud.Add(new KeyValuePair<Canvas, RenderMode>(c, c.renderMode));
            }
            TakePortraits();
            foreach (View v in _views)
            {
                v.Takeling = null;
                v.Spectating = true;
            }
            Log.Line("takelings: split for " + _views.Count + " TV player" + (_views.Count == 1 ? "" : "s") + "; the HUD on " + _hud.Count + " canvas" + (_hud.Count == 1 ? "" : "es") + " and " + _portraits.Count + " overlay camera" + (_portraits.Count == 1 ? "" : "s") + " go over the whole screen");
        }

        // The HUD drawn on the shared camera, and the portraits over it, go over the whole screen.
        // The game's menus are a world-space canvas drawn by a camera of their own, which an
        // overlay canvas would cover. While a menu is up the HUD goes back on the shared camera
        // and the portraits are hidden: under the menu, in the cell the players left over, or
        // nowhere when the shared camera has no cell.
        private void HudOver(bool over)
        {
            if (over == _hudOver) return;
            _hudOver = over;
            foreach (KeyValuePair<Canvas, RenderMode> h in _hud)
            {
                if (!MemberPath.IsNull(h.Key)) h.Key.renderMode = over ? RenderMode.ScreenSpaceOverlay : h.Value;
            }
            if (_portraitHud != null) _portraitHud.SetActive(over);
        }

        private void Leave(string reason)
        {
            if (!_split) return;
            _split = false;
            HoldCursor(false);
            foreach (View v in _views)
            {
                ShowBody(v);
                if (MemberPath.IsNull(v.Camera)) continue;
                v.Camera.enabled = false;
                v.Camera.gameObject.tag = Untagged;
            }
            DropPortraits();
            if (!MemberPath.IsNull(_shared))
            {
                _shared.enabled = _sharedWasEnabled;
                _shared.rect = _sharedWasRect;
                _shared.gameObject.tag = _sharedWasTag;
            }
            foreach (KeyValuePair<Canvas, RenderMode> h in _hud)
            {
                if (!MemberPath.IsNull(h.Key)) h.Key.renderMode = h.Value;
            }
            _hud.Clear();
            _shared = null;
            Log.Line("takelings: the game's own view, " + reason);
        }

        private void Arrange()
        {
            float aspect = (float)Screen.width / Screen.height;
            bool laidOut = aspect == _screenAspect;
            _screenAspect = aspect;
            ScreenCell[] cells = SplitLayout.Cells(_views.Count, aspect, out bool hasSpare, out ScreenCell spare);
            for (int i = 0; i < _views.Count; i++)
            {
                View v = _views[i];
                if (MemberPath.IsNull(v.Camera))
                {
                    v.Camera = CopyShared(i);
                    laidOut = false;
                }
                Camera c = v.Camera;
                c.enabled = true;
                c.rect = new Rect(cells[i].X, cells[i].Y, cells[i].Width, cells[i].Height);
                c.depth = _shared.depth;
                c.targetDisplay = _shared.targetDisplay;
            }
            // The game's own view fills what the players leave over; with nothing left over it
            // stops drawing, and player one's view answers for it as the main camera.
            _shared.enabled = hasSpare;
            if (hasSpare) _shared.rect = new Rect(spare.X, spare.Y, spare.Width, spare.Height);
            _shared.gameObject.tag = hasSpare ? _sharedWasTag : Untagged;
            _views[0].Camera.gameObject.tag = hasSpare ? Untagged : MainCamera;
            ShowPortraits();
            if (!laidOut)
            {
                SplitLayout.Grid(_views.Count, aspect, out int rows, out int columns);
                Log.Line("takelings: " + rows + " x " + columns + " on a " + Screen.width + "x" + Screen.height + " screen" + (hasSpare ? ", the game's view in what is left" : ""));
            }
        }

        // Copied under an inactive parent, so none of the game's behaviours on the shared camera
        // wake on the copy (TakelingViewCam would take the game's camera over, CameraMaterialSwitcher
        // would empty the game's list of what it switches); all but the camera and its URP data go
        // before it is let out.
        private Camera CopyShared(int index)
        {
            var holder = new GameObject("HeadStart takelings view holder");
            holder.SetActive(false);
            var copy = (GameObject)_instantiateUnder.Invoke(null, new object[] { _shared.gameObject, holder.transform });
            copy.name = "HeadStart takelings view " + (index + 1);
            copy.tag = Untagged;
            foreach (Component c in copy.GetComponents<Component>())
            {
                if (c is Transform || c is Camera || c.GetType().Name == "UniversalAdditionalCameraData") continue;
                UnityEngine.Object.DestroyImmediate(c);
            }
            while (copy.transform.childCount > 0) UnityEngine.Object.DestroyImmediate(copy.transform.GetChild(0).gameObject);
            copy.AddComponent<TakelingsView>().Player = index;
            copy.transform.SetParent(null, true);
            UnityEngine.Object.Destroy(holder);
            return copy.GetComponent<Camera>();
        }

        // ---- Each player's eye ------------------------------------------------------------

        // True when the view is turned by a player who holds the mouse.
        private bool Place(View v, bool paused)
        {
            var takeling = _playerTakeling.GetValue(v.Player, null) as Component;
            if (MemberPath.IsNull(takeling)) takeling = null;
            if (!ReferenceEquals(takeling, v.Takeling)) TakeTakeling(v, takeling);
            Camera c = v.Camera;
            if (v.Spectating)
            {
                ShowSharedView(c);
                return false;
            }
            bool mouse = !paused && Look(v);
            Quaternion facing = Quaternion.Euler(v.Pitch, v.Yaw, 0f);
            float scale = v.Takeling.transform.lossyScale.y;
            var offset = new Vector3((float)_eyeOffset[0], (float)_eyeOffset[1], (float)_eyeOffset[2]) * scale;
            c.transform.position = v.Head.position + facing * offset;
            c.transform.rotation = facing;
            Rect r = c.rect;
            c.fieldOfView = SplitLayout.VerticalFov(_fovAt16By9, _screenAspect * r.width / r.height);
            c.nearClipPlane = _nearClipM;
            c.farClipPlane = _shared.farClipPlane;
            return mouse;
        }

        private void ShowSharedView(Camera c)
        {
            c.transform.position = _shared.transform.position;
            c.transform.rotation = _shared.transform.rotation;
            c.fieldOfView = _shared.fieldOfView;
            c.nearClipPlane = _shared.nearClipPlane;
            c.farClipPlane = _shared.farClipPlane;
        }

        private void TakeTakeling(View v, Component takeling)
        {
            ShowBody(v);
            v.Body.Clear();
            v.Takeling = takeling;
            v.Head = takeling == null ? null : Find(takeling.transform, HeadBone);
            v.Spectating = v.Head == null;
            if (takeling != null && v.Head == null && _logged.Add("no head|" + v.Name))
                Log.Line("takelings: " + v.Name + "'s takeling has no " + HeadBone + "; their view stays on the game's");
            if (v.Spectating)
            {
                Log.Line("takelings: view " + (v.Index + 1) + " (" + v.Name + ") shows the game's view until a takeling is in play");
                return;
            }
            // A new takeling faces the way the shared camera looks, as it was seen a moment ago.
            v.Yaw = _shared.transform.eulerAngles.y;
            v.Pitch = 0f;
            ReadBody(v);
            Vector3 local = takeling.transform.InverseTransformPoint(v.Head.position);
            Log.Line("takelings: view " + (v.Index + 1) + " (" + v.Name + ") from its takeling's head, " +
                     (local.y * 100f).ToString("0.0", System.Globalization.CultureInfo.InvariantCulture) + " cm up the unscaled body, scale " +
                     takeling.transform.lossyScale.y.ToString("0.###", System.Globalization.CultureInfo.InvariantCulture));
        }

        private static Transform Find(Transform t, string name)
        {
            if (t.name == name) return t;
            for (int i = 0; i < t.childCount; i++)
            {
                Transform found = Find(t.GetChild(i), name);
                if (found != null) return found;
            }
            return null;
        }

        private const float MaxPitch = 80f;
        // MovementControls.IsProne: below this the game stands the takeling up first.
        private const float Upright = 0.998f;

        // The mouse, where Rewired gives the player one, and the right stick of each pad the
        // player holds turn the view: right turns right and up looks up. The game has no look of
        // its own, so no sensitivity or invert setting to take. True when the player holds the
        // mouse.
        private bool Look(View v)
        {
            object input = _playerInput.GetValue(v.Player, null);
            object helper = _playerControllers.GetValue(input);
            float yaw = 0f, pitch = 0f;
            bool hasMouse = (bool)_helperHasMouse.GetValue(helper, null);
            bool hasStick = false;
            // The frame after the lock is skipped in case the warp to the middle reads as a move.
            if (hasMouse && _cursorHeld && Engine.CursorLocked && Time.frameCount != _lockedFrame + 1)
            {
                object mouse = _helperMouse.GetValue(helper, null);
                yaw += (float)_axisRaw.Invoke(mouse, MouseAcross) * _mouseDegrees;
                pitch += (float)_axisRaw.Invoke(mouse, MouseUp) * _mouseDegrees;
            }
            foreach (object pad in (IEnumerable)_helperJoysticks.GetValue(helper, null))
            {
                object template = _getTemplate.Invoke(pad, _gamepadTemplate);
                if (template == null) continue;
                hasStick = true;
                object stick = _rightStick.GetValue(template, null);
                yaw += GooseControls.Stick((float)_axisValue.GetValue(_stickHorizontal.GetValue(stick, null), null)) * _turnDegreesPerSecond * Time.deltaTime;
                pitch += GooseControls.Stick((float)_axisValue.GetValue(_stickVertical.GetValue(stick, null), null)) * _turnDegreesPerSecond * Time.deltaTime;
            }
            bool turnsWithMove = !hasMouse && !hasStick;
            if (turnsWithMove != v.TurnsWithMove)
            {
                v.TurnsWithMove = turnsWithMove;
                Log.Line("takelings: " + v.Name + (turnsWithMove ? " has no mouse or look stick: left and right turn the view" : " looks with the mouse or a look stick: left and right strafe"));
            }
            if (turnsWithMove) yaw += (float)_getAxisRaw.Invoke(input, MoveAcrossAction) * _turnDegreesPerSecond * Time.deltaTime;
            v.Yaw = Wrap(v.Yaw + yaw);
            v.Pitch = Mathf.Clamp(v.Pitch - pitch, -MaxPitch, MaxPitch);
            return hasMouse;
        }

        // The mouse is held (locked to the middle of the window) while a player who has it looks
        // from their own takeling's head and the game has focus, and put back after.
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

        private static float Wrap(float degrees) => degrees - 360f * Mathf.Floor((degrees + 180f) / 360f);

        // ---- What each view draws ---------------------------------------------------------

        // The takeling's skin and what it wears, re-read now and then: an accessory or a buff can
        // be added after the spawn.
        private void ReadBody(View v)
        {
            v.BodyReadAt = Time.unscaledTime;
            v.Body.Clear();
            foreach (Renderer r in v.Takeling.GetComponentsInChildren<Renderer>(true))
            {
                if (r is SkinnedMeshRenderer || r is MeshRenderer) v.Body.Add(r);
            }
            v.BodyWas = new ShadowCastingMode[v.Body.Count];
        }

        private void HideBody(View v)
        {
            if (v.Spectating || MemberPath.IsNull(v.Takeling)) return;
            if (Time.unscaledTime - v.BodyReadAt > RendererRefreshSeconds) ReadBody(v);
            for (int i = 0; i < v.Body.Count; i++)
            {
                Renderer r = v.Body[i];
                if (MemberPath.IsNull(r)) continue;
                v.BodyWas[i] = r.shadowCastingMode;
                r.shadowCastingMode = ShadowCastingMode.ShadowsOnly;
            }
            v.BodyHidden = true;
        }

        private static void ShowBody(View v)
        {
            if (!v.BodyHidden) return;
            v.BodyHidden = false;
            for (int i = 0; i < v.Body.Count; i++)
            {
                Renderer r = v.Body[i];
                if (!MemberPath.IsNull(r)) r.shadowCastingMode = v.BodyWas[i];
            }
        }

        private View ViewOf(Camera camera)
        {
            if (!_split) return null;
            foreach (View v in _views)
            {
                if (ReferenceEquals(v.Camera, camera)) return v;
            }
            return null;
        }

        // A player's own takeling is left out of their view, which is from inside its head;
        // every other view and the headset see it.
        private void BeginCamera(ScriptableRenderContext context, Camera camera)
        {
            View v = ViewOf(camera);
            if (v != null) HideBody(v);
        }

        private void EndCamera(ScriptableRenderContext context, Camera camera)
        {
            View v = ViewOf(camera);
            if (v != null) ShowBody(v);
        }

        // The game draws ghosts and silhouettes for its shared camera and hides them from every
        // other camera as it starts (CameraMaterialSwitcher.LWRPOnPreObjects). The split views
        // stand in for the shared camera.
        private static bool BeforeSwitchPre(object __instance, Camera cam)
        {
            if (_self?.ViewOf(cam) == null) return true;
            _self._toggleOnPre.Invoke(__instance, null);
            return false;
        }

        private static bool BeforeSwitchPost(object __instance, Camera cam)
        {
            if (_self?.ViewOf(cam) == null) return true;
            _self._toggleOnPost.Invoke(__instance, null);
            return false;
        }

        // ---- Walking in one's own view ----------------------------------------------------

        // Runs in place of TakelingsPlayerController.HandleMoveInput for a player with a view of
        // their own: the stick's along walks the takeling forward or back where the view faces
        // and its across strafes, the two added unnormalised as the game adds them. Nothing moves
        // while paused, and a takeling another machine owns is moved through the server.
        private static bool WalkInOwnView(object __instance)
        {
            TakelingsSplitScreen self = _self;
            View v = self?.ViewOfInput((int)self._controllerInputId.GetValue(__instance));
            if (v == null || v.Spectating) return true;
            object input = self._controllerInput.GetValue(__instance, null);
            bool paused = self.Paused();
            float along = paused ? 0f : (float)self._getAxisRaw.Invoke(input, MoveAlongAction);
            float across = paused || v.TurnsWithMove == true ? 0f : (float)self._getAxisRaw.Invoke(input, MoveAcrossAction);
            Vector3 movement = Quaternion.Euler(0f, v.Yaw, 0f) * new Vector3(across, 0f, along);
            self._controllerMovement.SetValue(__instance, movement, null);
            object moveControls = self._controllerMoveControls.GetValue(__instance, null);
            if ((bool)self._controllerIsOwner.GetValue(__instance, null)) self._moveControlsMovement.SetValue(moveControls, movement, null);
            else self._moveServerRpc.Invoke(moveControls, new object[] { movement });
            return false;
        }

        // MovementControls.RotateForward turns the takeling to face where it moves. A takeling
        // seen from its own head faces the view instead, standing or moving. The game also calls it
        // with nothing to face while the takeling is attached (a hiding place points the controls
        // at its own prop) or hidden, and while it stands back up, and those are left to the game.
        private static void FaceOwnView(object __instance, ref Vector3 forwardVector)
        {
            TakelingsSplitScreen self = _self;
            if (self == null || !self._split) return;
            var status = self._moveTakelingStatus.GetValue(__instance, null) as Component;
            if (MemberPath.IsNull(status)) return;
            if ((bool)self._statusHasAnyFlag.Invoke(status, self._attachedOrHidden)) return;
            if (Vector3.Dot(((Component)__instance).transform.up, Vector3.up) < Upright) return;
            foreach (View v in self._views)
            {
                if (v.Spectating || MemberPath.IsNull(v.Takeling) || !ReferenceEquals(v.Takeling.gameObject, status.gameObject)) continue;
                forwardVector = Quaternion.Euler(0f, v.Yaw, 0f) * Vector3.forward;
                return;
            }
        }

        private View ViewOfInput(int inputId)
        {
            if (!_split) return null;
            foreach (View v in _views)
            {
                if (v.InputId == inputId) return v;
            }
            return null;
        }
    }
}
#endif
