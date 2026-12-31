// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;

namespace UniversalHeadTracking.Unity.Profiles
{
    public sealed class ProfileException : Exception
    {
        public ProfileException(string source, string message) : base(source + ": " + message) { }
    }

    public enum GateKind { WhileTrue, WhileFalse, WhileEquals, UnlessEquals, WhileAbove, WhileBelow, Class, ViewNear }

    public enum Unreadable { Block, Pass, PassIfMissing }

    public sealed class Gate
    {
        public GateKind Kind;
        public MemberPath Path;
        public string Reason;
        /// <summary>WhileAbove/WhileBelow: the threshold.</summary>
        public double Number;
        /// <summary>WhileEquals/UnlessEquals: numbers (double) or enum member names (string), any of which matches.</summary>
        public List<object> Values = new List<object>();
        public List<string> Require = new List<string>();
        public List<string> Forbid = new List<string>();
        public double MaxCm = 60;
        public double MaxDeg = 35;
        public Unreadable Unreadable = Unreadable.Block;
        public List<MemberPath> Unless = new List<MemberPath>();
        public List<MemberPath> UnlessAny = new List<MemberPath>();
        /// <summary>[[gate]] pvp: held because another player could be fought; taken out at load when [game] anticheat = [].</summary>
        public bool Pvp;
        /// <summary>[[gate]] flat_only: holds the head on the flat screen alone, and never puts a VR player out of the game.</summary>
        public bool FlatOnly;
        /// <summary>[players]: the path starts at $item, so the gate is read on each player's own item and
        /// holds only that player's view (as the IL2CPP backend's).</summary>
        public bool PerPlayer;
        /// <summary>[[gate]] cutscene: the gate's value holds the pose for cutscenes alone, so that hold is
        /// lifted while CutsceneTracking is on (as native/common's CutsceneLifted).</summary>
        public bool Cutscene;
        /// <summary>[[gate]] conversation, beside cutscene: the cutscene is a conversation, which never
        /// holds first person.</summary>
        public bool Conversation;
    }

    public enum ApplyMode
    {
        /// <summary>The head pose goes into the camera's view matrix; the transform, and with it the game's aim, stays clean.</summary>
        ViewMatrix,
        /// <summary>The head pose is written to the camera transform before it renders and taken back after.</summary>
        Transform,
        /// <summary>As Transform, but taken back relative to the transform as it stands after rendering, for a game that moves its camera relatively in its own render callbacks.</summary>
        TransformRelative,
    }

    public sealed class CameraSection
    {
        /// <summary>
        /// The camera to track; none is Camera.main. Of several, the first that reads an enabled
        /// camera (a game that draws the player's view from one camera or another by mode). A path
        /// that reads an array or list (find_all of the game's camera script) gives its enabled
        /// camera drawn last, the highest depth.
        /// </summary>
        public List<MemberPath> Path = new List<MemberPath>();
        /// <summary>Camera.main while the path reads no camera.</summary>
        public bool ElseMain;
        /// <summary>Cameras, or arrays or lists of them, drawn with the same head pose.</summary>
        public List<MemberPath> Mirror = new List<MemberPath>();
        /// <summary>
        /// Cameras that draw the same view from a space of their own at the same scale (a cockpit
        /// interior kept apart from the world): the head's move goes on in each one's own frame,
        /// as it does in the tracked camera's.
        /// </summary>
        public List<MemberPath> MirrorLocal = new List<MemberPath>();
        /// <summary>
        /// Cameras that draw a far layer of the view at a scale of their own (a scaled-down solar
        /// system, a sky): the head's turn goes on in each one's own frame, about its own eye, and
        /// the lean, a few centimetres at that scale, does not.
        /// </summary>
        public List<MemberPath> MirrorTurn = new List<MemberPath>();
        /// <summary>Also mirror every enabled camera parented under the tracked one.</summary>
        public bool Children;
        /// <summary>A near clip plane the tracked view is drawn with at least, in metres; 0 leaves it.</summary>
        public double MinNearClip;
    }

    public sealed class ApplySection
    {
        /// <summary>Null: view_matrix, or transform under HDRP.</summary>
        public ApplyMode? Mode;
        /// <summary>
        /// hold = "frame": the tracked view matrix stays on the camera between renders, and on the
        /// built-in pipeline so does the projection it was drawn through, so game code that
        /// projects through the camera (map markers, mouse picking, motion blur's previous frame)
        /// sees what is on screen. view_matrix only; the transform, and with it the aim, stays
        /// clean either way, and fieldOfView reads the game's own.
        /// </summary>
        public bool HoldFrame;
        /// <summary>
        /// hold = "tick": on the built-in pipeline the transform pose goes on at the frame tick,
        /// after the game's LateUpdate and before any camera culls, and comes off when the camera
        /// has drawn, as it does on a scriptable pipeline. For a camera script that builds what it
        /// draws from the camera in its own OnPreCull, which runs before the backend's onPreCull.
        /// Transform modes only.
        /// </summary>
        public bool HoldTick;
        /// <summary>
        /// pose_first: on the built-in pipeline the pose goes on ahead of the Camera.onPreCull
        /// callbacks the game added before the backend was injected, for one that draws from the
        /// camera there (Nature Renderer culls its grass and trees against the camera's frustum).
        /// The camera's own scripts' OnPreCull still runs first, with the clean camera.
        /// </summary>
        public bool PoseFirst;
    }

    /// <summary>[[scale]]: while its condition holds, the pose eases down to factor of itself.</summary>
    public sealed class PoseScale
    {
        public Gate When;
        public double Factor;
    }

    /// <summary>
    /// [players]: local split screen. Each camera the path lists is a player's, numbered by the
    /// index path read on it ($item); player n's tracker listens on the configured port + n.
    /// </summary>
    public sealed class PlayersSection
    {
        public MemberPath Cameras;
        public MemberPath Index;
        public int Count;
        /// <summary>
        /// The camera read on each listed item ($item), for a list of players rather than cameras:
        /// the first of the paths that reads an enabled camera (a cockpit view before the chase
        /// one). Empty: the item is the camera (or sits on it).
        /// </summary>
        public List<MemberPath> Camera = new List<MemberPath>();
        /// <summary>The index player one reads: 0, or 1 for a game that numbers its players from 1.</summary>
        public int First;
        /// <summary>Each player's own crosshair, read on its item ($item) and moved onto that player's aim; null: only player one's [reticle].</summary>
        public MemberPath Reticle;
    }

    public sealed class AimSection
    {
        public List<string> Layers = new List<string>();
        public List<string> ExcludeLayers = new List<string>();
        /// <summary>One path or several, their masks or'd together.</summary>
        public List<MemberPath> Mask = new List<MemberPath>();
        public bool Triggers;
        /// <summary>Layers whose trigger colliders stop the aim too (hit boxes a game keeps on triggers).</summary>
        public List<string> TriggerLayers = new List<string>();
        public double MinDistanceM = 0.5;
        public double MaxDistanceM = 1000;
        /// <summary>Colliders under this transform (the player) are stepped through.</summary>
        public MemberPath Skip;
        /// <summary>
        /// The collider the game itself picked along the clean aim (its own click or shot target).
        /// While it reads one, the aim ends on it, not on the first thing the trace meets; null
        /// means no pick, and the trace stands.
        /// </summary>
        public MemberPath Target;
    }

    public sealed class ReticleSection
    {
        /// <summary>The game's crosshair and prompts: GameObjects, Components or RectTransforms moved onto the aim.</summary>
        public List<MemberPath> Elements = new List<MemberPath>();
        /// <summary>
        /// Crosshair parts the game itself puts at a screen point every frame (a uGUI image it
        /// sets the position of, rather than one that rests where the layout left it): each is
        /// moved from wherever the game put it this frame, so the game's own placement is kept.
        /// One under a listed element moves with that element instead. With any placed part, the
        /// elements are put back after each frame along with the parts, so the game places its
        /// parts under unmoved parents.
        /// </summary>
        public List<MemberPath> Placed = new List<MemberPath>();
        /// <summary>
        /// keep_between_frames: the elements keep the aim's move between frames instead of going
        /// back to the game's place after each frame is drawn, and come off when the aim stops.
        /// Only for elements whose position nothing writes between frames (game code, a layout
        /// group, an animator), which the profile cites: a write that lands near the moved place
        /// is taken as the game's own, offset included.
        /// </summary>
        public bool KeepBetweenFrames;
        /// <summary>Hidden while the head pose is applied (the backend draws its own dot instead).</summary>
        public List<MemberPath> Hide = new List<MemberPath>();
        /// <summary>
        /// Type.Method of each method that draws the crosshair with Unity's immediate-mode GUI
        /// (from an OnGUI): while it runs, GUI.matrix is moved by the pixels the aim is off centre.
        /// A method that sets GUI.matrix itself undoes the move, so name the one that draws.
        /// </summary>
        public List<string> Imgui = new List<string>();
        public bool Dot;
        /// <summary>Where the mark goes down the aim when the trace hits nothing.</summary>
        public double DistanceM = 100;
        /// <summary>
        /// The camera that draws the elements, for a crosshair that is a mesh or sprite on the
        /// game's own HUD camera rather than a uGUI element: each element's transform is moved
        /// through that camera by the pixels the aim is off centre. Null: uGUI elements.
        /// </summary>
        public MemberPath UiCamera;
        /// <summary>
        /// A pointer the game draws itself from a screen position field (pixels from the bottom
        /// left): while Type.PointerMethod runs, the field holds where the clean aim lands.
        /// Done by the IL2CPP backend; the Mono host refuses it.
        /// </summary>
        public string PointerType;
        public string PointerField;
        public string PointerMethod;
    }

    public sealed class CollisionSection
    {
        public bool Enabled = true;
        public double RadiusCm = 15;
        public List<string> Layers = new List<string>();
        public List<string> ExcludeLayers = new List<string>();
        /// <summary>One path or several, their masks or'd together.</summary>
        public List<MemberPath> Mask = new List<MemberPath>();
        public MemberPath Skip;
        /// <summary>A layer whose collisions the lean shares: every named layer it passes through is left out.</summary>
        public string SolidTo;
    }

    public sealed class ZoomSection
    {
        public bool Enabled = true;
        public MemberPath Base;
    }

    public sealed class Follow
    {
        public MemberPath Component;
        /// <summary>
        /// False for something worn on the face (a dive mask), which turns exactly with the view
        /// rather than at the player's LightMultiplier.
        /// </summary>
        public bool Light = true;
        /// <summary>
        /// Moved in onPreRender rather than with the pose in onPreCull, for something the game places
        /// in its own render callbacks (OnWillRenderObject). Its renderers are drawn after culling,
        /// so they are made never to cull.
        /// </summary>
        public bool AfterCull;
    }

    public sealed class AdsSection
    {
        public List<MemberPath> Aiming = new List<MemberPath>();
    }

    /// <summary>
    /// Cameras under the tracked one that draw the held weapon at a projection of their own, each
    /// turned so the clean aim lands on the weapon where the world's projection puts it.
    /// </summary>
    public sealed class WeaponSection
    {
        public List<MemberPath> Cameras = new List<MemberPath>();
        /// <summary>
        /// Type.Method of a render pass on the tracked camera that draws what is held from a fixed
        /// view. Done by the IL2CPP backend; the Mono host refuses it.
        /// </summary>
        public string Pass;
    }

    public sealed class AxesSection
    {
        public double PivotForwardM;
    }

    /// <summary>
    /// [first_person]: a view from the character's eyes for a game that has none. The eye sits
    /// on the body's head bone, faces the way the body faces, and the head pose goes on top.
    /// </summary>
    public sealed class FirstPersonSection
    {
        /// <summary>eye = "game": the game's own camera is the eye, put there by a [[module]]
        /// (IL2CPP's unity.vrising.camera); body, bone and the offset are not read.</summary>
        public bool GameEye;
        /// <summary>The character: a Transform, Component or GameObject.</summary>
        public MemberPath Body;
        /// <summary>A humanoid bone name on the body's Animator, else null and BonePath or BoneChild set.</summary>
        public string Bone = "Head";
        public MemberPath BonePath;
        /// <summary>bone_child: the name of a transform anywhere under the body, for a rig with no
        /// humanoid avatar whose head sits under a model the game swaps per character.</summary>
        public string BoneChild;
        /// <summary>From the bone to the eye, in the body's facing: right, up, forward.</summary>
        public double[] EyeOffsetM = { 0, 0.1, 0.1 };
        /// <summary>Vertical FOV for the view; 0 keeps the game camera's.</summary>
        public double Fov;
        public double NearClipM = 0.05;
        /// <summary>Far clip plane for the view; 0 keeps the game camera's.</summary>
        public double FarClipM;
        /// <summary>Whether the view starts in first person; the hotkey switches it.</summary>
        public bool StartOn = true;
        /// <summary>shrink_head: the eye's bone is scaled to a point while the view is at the eye, so the
        /// character's own head, and what hangs from it, is not drawn around the camera. On by default.
        /// With a body on $item it is shrunk only while that player's own camera renders.</summary>
        public bool ShrinkHead = true;
        /// <summary>Body reads $item: every [players] player has a first person of its own, from its own
        /// character, read on its item; otherwise first person is player one's.</summary>
        public bool OnItem;
        /// <summary>facing = "camera": the eye looks where the game's camera looks, with the horizon level
        /// (a game whose mouse turns the camera and moves the character relative to it).</summary>
        public FirstPersonFacing Facing = FirstPersonFacing.Body;
        /// <summary>up = "body": the eye's horizon is levelled about the body's own up rather than the
        /// world's Y, for a game whose gravity is not along Y (a round planet in a world frame of its own).</summary>
        public bool UpFromBody;
        /// <summary>smoothing_s: how long the eye takes to follow the bone's offset from the body (0: at
        /// once). The body's own travel is never smoothed, so the eye does not trail a moving character.</summary>
        public double SmoothingS;
        /// <summary>upright: reads true while the body holds itself up; while it reads false (a ragdoll gone loose), limp_smoothing_s is the smoothing instead.</summary>
        public MemberPath Upright;
        public double LimpSmoothingS;
        /// <summary>limp_hides_body: while upright reads false, none of the body (nor what is skinned to
        /// it) is drawn while that player's own camera renders: a body lying at the eye's height fills
        /// the view from inside. Needs upright, shrink_head and a body on $item (turned off for that
        /// render only, so the other players see it).</summary>
        public bool LimpHidesBody;
        /// <summary>look_behind: while this reads true (the game's look-back key), the eye looks the other way.</summary>
        public MemberPath LookBehind;
        /// <summary>[first_person.controls], or null: the first-person view played like a shooter.</summary>
        public FirstPersonControlsSection Controls;
        /// <summary>hold: what the game reads to pick its own strafe or aim movement, held while first person is played.
        /// With a body on $item, a bool method of the item itself, answered for each player whose view is at the eye.</summary>
        public List<FirstPersonHold> Holds = new List<FirstPersonHold>();
    }

    /// <summary>
    /// One entry of [first_person] hold: a bool or enum field (field = "Type.field"), or a bool
    /// method or property getter (method = "Type.Method", a getter as get_Name), of a component
    /// on the character, held at `value` on player one's character while first person is played.
    /// A method with `scale` instead has its first argument, a Vector3, multiplied by it for that
    /// character (a root motion step whose clips are slower than the game's run).
    /// </summary>
    public sealed class FirstPersonHold
    {
        /// <summary>The component's type, by full name or a simple name only one loaded type has.</summary>
        public string Type;
        /// <summary>A field of the type or of a type it is built on; a method the type itself declares, once.</summary>
        public string Member;
        public bool IsMethod;
        /// <summary>A bool, or for an enum field the name of one of its values; null for a scaled method.</summary>
        public object Value;
        /// <summary>scale: the factor a method's first argument, a Vector3, is multiplied by; 0 when the method is answered with value.</summary>
        public double Scale;
        /// <summary>max_speed_mps: a scaled step is shortened to at most this many metres a second of the
        /// frame's time, and never below the game's own step; 0 leaves it uncapped.</summary>
        public double MaxSpeedMps;
        /// <summary>along_push_s: for this many seconds after the hold takes, and through fade_out_s, a
        /// scaled step's part across the character's up is laid along the push [first_person.controls]
        /// read, keeping its length, so the animator's crossfade between the run and the sidestep goes
        /// the way the character is pushed. After it the game's own direction stands. 0: never.</summary>
        public double AlongPushS;
        /// <summary>fade_out_s: when a hold with pushed_off_ahead_deg lets go for the push (it came back
        /// inside the line, or stopped), the scale eases from scale to 1 over this many seconds instead
        /// of dropping at once, while the game's animator crossfades from the slow clips back to its
        /// own. 0: dropped at once.</summary>
        public double FadeOutS;
        /// <summary>unless: the hold lets go while any of these reads true (the game has the body: a seat, an emote).</summary>
        public List<MemberPath> Unless = new List<MemberPath>();
        /// <summary>pushed_off_ahead_deg: held from when the character is pushed more than this many degrees off
        /// straight ahead in the view, as [first_person.controls] read the push through move, until the push
        /// is 5 degrees inside it (a strafe mode that is slower straight ahead than the game's run).
        /// Negative: held whatever the push.</summary>
        public double PushedOffAheadDeg = -1;
        /// <summary>world_while_held: Vector3 fields of the same component that the game keeps in the
        /// component's own frame at the field's own value and in the world at the held value (a move
        /// vector one mode smooths along the body and the other in the world). Turned from one frame to
        /// the other on the frame the hold changes the field, so the game does not read the other
        /// mode's vector while it catches up.</summary>
        public List<string> WorldWhileHeld = new List<string>();
    }

    /// <summary>
    /// [first_person.controls]: while the view is at the eye and nothing holds it, the mouse (and a
    /// stick axis, if named) turns the view, and the game's code that turns the move input into a
    /// world direction by a camera of its own is handed a camera that faces the view's yaw, so
    /// forward is forward in the view. Only player one's component of exactly that type is. With
    /// a pitch axis the view looks up and down as well; the camera handed to the game stays level.
    /// </summary>
    public sealed class FirstPersonControlsSection
    {
        /// <summary>control: the game's component type on the body that turns the move input into a world direction.</summary>
        public string ControlType;
        /// <summary>method: the method on it that does so, reading the camera field.</summary>
        public string Method = "Update";
        /// <summary>camera: the Transform field the method reads the camera's rotation from.</summary>
        public string CameraField;
        /// <summary>move: the fields, outermost first, down to the world Vector3 the method leaves the move in; with it the
        /// W, A, S and D keys move the character when the game's own input moves it nowhere. Null for none.</summary>
        public List<string> Move;
        /// <summary>mouse_axis: the legacy Input axis the view turns by, and how many degrees one unit of it turns.</summary>
        public string MouseAxis = "Mouse X";
        public double DegreesPerUnit;
        /// <summary>stick_axis: a legacy Input axis (-1 to 1) that turns the view at stick_degrees_per_second at full tilt; null for none.</summary>
        public string StickAxis;
        public double StickDegreesPerSecond;
        /// <summary>mouse_pitch_axis: the legacy Input axis the view looks up by for a positive value, at
        /// degrees_per_unit; null leaves the mouse turning yaw only.</summary>
        public string MousePitchAxis;
        /// <summary>stick_pitch_axis: a legacy Input axis (-1 to 1) the view looks up by for a positive value, at
        /// stick_degrees_per_second at full tilt; null for none.</summary>
        public string StickPitchAxis;
    }

    public enum FirstPersonFacing { Body, Camera }

    /// <summary>[position] limits in metres on the lean, the game's PositionLimit defaults; null leaves that side to Defaults.ini.</summary>
    public sealed class PositionLimits
    {
        public double? X, Up, Down, Forward, Back;
    }

    public sealed class HotkeysSection
    {
        public string Toggle = "";
        public string CycleTrackingMode = "";
        public string YawMode = "";
        // This game's own FirstPersonKey default, given only where the fleet's key (Scroll Lock) clashes
        // with one of the game's; empty follows Defaults.ini.
        public string FirstPerson = "";
    }

    public sealed class HeadSection
    {
        public bool Enabled = true;
        /// <summary>The player's Animator; null finds the humanoid Animator above the tracked camera.</summary>
        public MemberPath Animator;
        /// <summary>A HumanBodyBones name ("Head", "Neck") or, with a path, a transform.</summary>
        public string Bone = "Head";
        public MemberPath BonePath;
        public double Multiplier = 1;
        /// <summary>
        /// The game tips the bone as its camera looks up and down. False for a head seen from a camera of its own (a chase
        /// camera's driver): in a headset, whose room stays level, the camera's pitch is then left out of the turn.
        /// </summary>
        public bool PitchesWithView = true;
        /// <summary>While any of these reads true the bone is left as the game poses it (the game copies it onto the camera then).</summary>
        public List<MemberPath> Unless = new List<MemberPath>();
    }

    /// <summary>
    /// Clean or Tracked: the method runs with the camera so. Drawn: the method runs with the
    /// camera as it is drawn, the pose on its transform as well as its view matrix and the lens at
    /// GameFov, for game code that only reads the camera to cull or pick LODs from its transform
    /// and field of view between renders. HeadDirection: the method returns
    /// a world direction (a scanner's, a tool's) and returns where the head looks instead.
    /// Eye: with [first_person] on (or the swoop flying), the method runs with the camera's
    /// transform at the first-person eye, facing the clean view, so a game ray cast from the
    /// camera (hover, building placement) starts where the player sees from.
    /// </summary>
    public enum ScopeView { Clean, Tracked, Drawn, HeadDirection, Eye, Skipped, AfterEyes }

    public sealed class Scope
    {
        public string Type;
        public string Method;
        public ScopeView View;
        /// <summary>HeadDirection: while any of these reads true the game's own direction stands.</summary>
        public List<MemberPath> Unless = new List<MemberPath>();
        /// <summary>Eye: a point inside the character the game keeps out of walls (its own eye); the eye
        /// is stopped short of anything between it and there, so the method cannot reach through a wall.</summary>
        public MemberPath From;
        /// <summary>each_eye: inside a VR headset the method runs for each eye, with the camera there, once the frame is done.</summary>
        public bool EachEye;
        /// <summary>fills_view: what the method places is centred on the camera and covers its whole picture.</summary>
        public bool FillsView;
        /// <summary>on_hud: the method places something on the HUD by where the camera sees it.</summary>
        public bool OnHud;
    }

    /// <summary>
    /// [widescreen]: the bars the game draws itself to hold its picture to one aspect. Each path
    /// reads a Behaviour (the Canvas they are drawn on, an Image), which is kept turned off so the
    /// picture fills a wider screen.
    /// </summary>
    public sealed class WidescreenSection
    {
        public List<MemberPath> Bars = new List<MemberPath>();
    }

    /// <summary>[stereo]: how the game is drawn in 3D.</summary>
    public sealed class StereoSection
    {
        /// <summary>screen_m: how far off, in the game's own metres, what sits on the screen itself is. Nearer stands out of it.</summary>
        public double ScreenM = AtEyeM;
        /// <summary>The same from the character's eye, where hands and walls are closer than anything a camera far off sees.</summary>
        private const double AtEyeM = 1;
        public double ScreenAt(bool atEye) => atEye ? Math.Min(ScreenM, AtEyeM) : ScreenM;
        /// <summary>screen_at: what 3D has on the screen itself while it is there, or null.</summary>
        public MemberPath ScreenAtPath;
        /// <summary>off: why 3D is not drawn in this game, or null.</summary>
        public string Off;
        /// <summary>without: the game's own components that are off while 3D is drawn, and inside a VR headset.</summary>
        public List<MemberPath> Without = new List<MemberPath>();
        /// <summary>hud_cameras: those that the game itself has draw into the picture of the player's camera, HUD and all.</summary>
        public List<MemberPath> HudCameras = new List<MemberPath>();
        /// <summary>scene_effects: the types of the image effects on the HUD's camera that are over the whole picture in the flat game.</summary>
        public List<string> SceneEffects = new List<string>();
        /// <summary>per_eye: fields, as Type.field, that a component on a camera of the scene goes on from in its next picture.</summary>
        public List<string> PerEye = new List<string>();
        /// <summary>per_eye_textures: textures of all shaders that such a component reads its last picture from.</summary>
        public List<string> PerEyeTextures = new List<string>();
        /// <summary>per_eye_restart: fields of such a component, as Type.field, that hold another object once it has dropped its last picture.</summary>
        public List<string> PerEyeRestart = new List<string>();
        /// <summary>hold: fields that have another value while the eyes of a headset are drawn.</summary>
        public List<StereoHold> Holds = new List<StereoHold>();
    }

    /// <summary>One entry of [stereo] hold: a component's field, at `value` in each run of the component's method `during`.</summary>
    public sealed class StereoHold
    {
        public string Type;
        public string Member;
        /// <summary>A bool, a number, or for an enum field the name of one of its values.</summary>
        public object Value;
        public string During;
    }

    /// <summary>[vr] up, as VrSection.Up has it.</summary>
    public enum VrUp
    {
        World,
        Camera,
        Path,
    }

    /// <summary>[vr] under_glass: a part of the HUD that stands below the glass while that is up.</summary>
    public sealed class UnderGlassSection
    {
        /// <summary>A component on a RectTransform, or that itself.</summary>
        public MemberPath Path;
        /// <summary>How far below the middle of the game's screen its top is, in heights of that screen.</summary>
        public double Top;
    }

    /// <summary>[vr]: how the player stands inside the game with a VR headset on.</summary>
    public sealed class VrSection
    {
        /// <summary>scale: the game's units to a metre as the player's character is now, a number or a path; 1 without it.</summary>
        public double Scale = 1;
        public MemberPath ScalePath;
        /// <summary>eye_offset_m: how far to the right of, above and ahead of the game's camera the player's eyes are with the head at
        /// the centre, in metres. The aim stays the game's camera's.</summary>
        public double[] EyeOffsetM = { 0, 0, 0 };
        /// <summary>near_clip_m: the eyes see what is this near, in metres, where the game's camera cuts away more; 0 leaves the game's.</summary>
        public double NearClipM;
        public double MinReticleM;

        public float ReticleDepth(float hit, float scale, float leanForward) =>
            Math.Max(hit, (float)MinReticleM * scale + Math.Max(0, leanForward));

        /// <summary>up: which way is up for the player, however the game's camera is tipped: "world" (y, and without the key), "camera" (its own up,
        /// where nothing else is) or a path to a Vector3.</summary>
        public VrUp Up = VrUp.World;
        public bool UpGiven;
        /// <summary>centred: each eye looks at the middle of its picture, for shaders of the game's that take it for so.</summary>
        public bool Centred;
        /// <summary>flat_detail: a mesh changes its level of detail as far from the player as at the game's own field of view.</summary>
        public bool FlatDetail;
        /// <summary>glass: while all of these read true the player looks through a scope or binoculars, and what is in it is
        /// magnified. False at the hip.</summary>
        public List<MemberPath> Glass = new List<MemberPath>();
        /// <summary>glass_fields: fields, as Type.field or Type.field.field, that the eyes share and the glass has its own set of.</summary>
        public List<string> GlassFields = new List<string>();
        /// <summary>[vr] under_glass: what of the game's HUD stands lower while the glass is up, which would cover it.</summary>
        public List<UnderGlassSection> UnderGlass = new List<UnderGlassSection>();
        /// <summary>without: the game's own components that are off inside a headset only.</summary>
        public List<MemberPath> Without = new List<MemberPath>();
        /// <summary>carried: while one of these holds the game turns the player's camera itself, as a craft or a cutscene does, and the
        /// view turns all the way with it, and for a second after (CarriedHold).</summary>
        public List<MemberPath> Carried = new List<MemberPath>();
        /// <summary>ground: a path to a component of what the player stands on or rides, where the game turns the player with it. The
        /// view turns as much, so it stays with the game's aim. Null without the key.</summary>
        public MemberPath Ground;
        public MemberPath UpPath;

        /// <summary>Whether it is the camera's own up now: also without the key, while a [[camera_yaw]] has the head turn about that.</summary>
        public bool UpIsCameras(bool cameraYaw) => Up == VrUp.Camera || (cameraYaw && !UpGiven);
    }

    public sealed class HideSection
    {
        public List<MemberPath> Under = new List<MemberPath>();
        /// <summary>Empty: every renderer under the paths.</summary>
        public List<string> Names = new List<string>();
    }

    /// <summary>
    /// [[put_away]]: what the player does not hold while the gate holds, everything under the path.
    /// Done by the IL2CPP backend; the Mono host refuses it.
    /// </summary>
    public sealed class PutAwaySection
    {
        public Gate While;
        public MemberPath Under;
    }

    public enum OnlineValue
    {
        /// <summary>A Transform member: the backend's own transform, placed along the head's look, is put there.</summary>
        LookTarget,
    }

    /// <summary>
    /// [online]: the member the game already sends to other players, which their stock client
    /// animates the head from and which leaves the aim alone, written from the head pose.
    /// </summary>
    public sealed class OnlineSection
    {
        public const double MaxRateHz = 30;

        /// <summary>The path up to the object holding the member, and the member's name.</summary>
        public MemberPath Owner;
        public string Member;
        public string Path;
        public OnlineValue Value;
        /// <summary>A transform whose position the look starts from and whose rotation is the game's aim; null: the clean camera.</summary>
        public MemberPath From;
        public double DistanceM = 100;
        public double RateHz = 20;
    }

    /// <summary>
    /// [backdrop]: what is drawn behind the world, for a game whose distance is a flat backdrop
    /// in front of its camera that a head turn sees past (an arcade racer's sky plane). It
    /// changes only the renders the head pose is on.
    /// </summary>
    public sealed class BackdropSection
    {
        /// <summary>
        /// A Color, read each render: the camera the head pose is on (the rig's camera, not its
        /// mirrors), where it clears to a solid colour, clears to this one (its alpha kept), so what a head turn sees past the backdrop is the sky's
        /// colour rather than the game's own clear colour.
        /// </summary>
        public MemberPath ClearColor;

        /// <summary>
        /// The backdrop's objects (one, or an array or list): every MeshRenderer on or under each
        /// gets a copy hinged to each of its side edges (its mesh's least and greatest x) and
        /// folded about its own up axis toward the camera, on its -z side, by FoldDeg. Drawn
        /// beside a backdrop whose picture repeats across its width, the picture runs on round
        /// the turn. Null: no folds.
        /// </summary>
        public MemberPath Meshes;

        /// <summary>
        /// How far each copy turns from the backdrop's plane, above 0 and below 180 degrees; 90
        /// stands it straight back along the view, and 120 closes the backdrop and its two copies
        /// into a triangle round the camera.
        /// </summary>
        public double FoldDeg = 90;

        /// <summary>
        /// The far clip plane the camera the head pose is on draws with at least, in metres, for a backdrop
        /// whose edges, or the copies folded at them, lie past the game's own far plane; 0 leaves
        /// the game's. Written into a projection matrix the game set itself.
        /// </summary>
        public double FarClipM;
    }

    public sealed class ModuleEntry
    {
        public string Name;
        public TomlTable Settings;
    }
}
