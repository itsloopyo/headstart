// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo
//
// The Unity 4 reference surface the legacy host builds against: cameraunlock-core's
// csharp/stubs/UnityStubs.cs as net35 compiles it, less every type and member that Unity
// 4.3's UnityEngine.dll does not declare, with Unity 4.3's own values for the enums that
// changed since (HideFlags) and its overloads where later versions took optional
// parameters instead (PlayerPrefs). Checked type by type and member by member, with shape
// (field or property, static, accessors, parameters and defaults, enum values), against
// Tesla Effect's UnityEngine.dll (Unity 4.3.3f1): every declaration here is in it.
//
// Its purpose is the build error. A shared host file that names something Unity 4 lacks
// (Camera.onPreCull, Canvas, Time.unscaledTime, Transform.SetParent, a QueryTriggerInteraction
// overload) fails to compile in the legacy build instead of throwing MissingMethodException or
// TypeLoadException in the game, and goes through a seam (Seams/ in each host project).
//
// The rules in UnityStubs.cs hold here too: one assembly named UnityEngine, a property is
// never a field, a const and an enum member are inlined so their values are the contract,
// class and struct are not interchangeable. Anything added here is checked against a Unity 4
// game's UnityEngine.dll first.
namespace UnityEngine {
    public class Object {
        public static void Destroy(Object obj) { }
        public static void DestroyImmediate(Object obj) { }
        public static void DontDestroyOnLoad(Object target) { }
        public string name { get; set; }
        public HideFlags hideFlags { get; set; }
        public int GetInstanceID() => 0;
        public static implicit operator bool(Object exists) => exists != null;
        public static bool operator ==(Object x, Object y) => ReferenceEquals(x, y);
        public static bool operator !=(Object x, Object y) => !ReferenceEquals(x, y);
        public override bool Equals(object other) => ReferenceEquals(this, other);
        public override int GetHashCode() => base.GetHashCode();
        public static T FindObjectOfType<T>() where T : Object => default;
        public static T[] FindObjectsOfType<T>() where T : Object => new T[0];
        public static Object FindObjectOfType(System.Type type) => default;
        public static Object[] FindObjectsOfType(System.Type type) => new Object[0];
    }
    public class ScriptableObject : Object { }
    public class Component : Object {
        public Transform transform { get; }
        public GameObject gameObject { get; }
        public T GetComponent<T>() => default;
        public Component GetComponent(System.Type type) => default;
        public T GetComponentInChildren<T>() => default;
        public T[] GetComponentsInChildren<T>() => new T[0];
        public T[] GetComponentsInChildren<T>(bool includeInactive) => new T[0];
    }
    public class Behaviour : Component {
        public bool enabled { get; set; }
    }
    public class MonoBehaviour : Behaviour {
        public bool useGUILayout { get; set; }
        public Coroutine StartCoroutine(System.Collections.IEnumerator routine) => default;
        public void StopAllCoroutines() { }
    }
    public class YieldInstruction { }
    public class Coroutine : YieldInstruction { internal Coroutine() { } }
    public class WaitForSeconds : YieldInstruction { public WaitForSeconds(float seconds) { } }
    public class Transform : Component {
        internal Transform() { }
        public Transform parent { get; set; }
        public Quaternion localRotation { get; set; }
        public Quaternion rotation { get; set; }
        public Vector3 position { get; set; }
        public Vector3 localPosition { get; set; }
        public Vector3 eulerAngles { get; set; }
        public Vector3 localEulerAngles { get; set; }
        public Vector3 forward { get; }
        public Vector3 up { get; }
        public Vector3 right { get; }
        public Vector3 localScale { get; set; }
        public Vector3 lossyScale { get; }
        public int childCount { get; }
        public Matrix4x4 localToWorldMatrix { get; }
        public Matrix4x4 worldToLocalMatrix { get; }
        public Transform GetChild(int index) => default;
        // True for the transform itself as well as its descendants, which is what
        // makes it the whole test for "does this camera render the player's view"
        // in a rig whose helper cameras hang off the player camera.
        public bool IsChildOf(Transform parent) => false;
        public Transform Find(string n) => default;
        public Vector3 TransformDirection(Vector3 direction) => default;
        public Vector3 InverseTransformDirection(Vector3 direction) => default;
        public Vector3 TransformPoint(Vector3 position) => default;
        public Vector3 InverseTransformPoint(Vector3 position) => default;
    }
    public class GameObject : Object {
        public GameObject() { }
        public GameObject(string name) { }
        public Transform transform { get; }
        public bool activeSelf { get; }
        public bool activeInHierarchy { get; }
        public int layer { get; set; }
        public string tag { get; set; }
        public T GetComponent<T>() => default;
        public Component GetComponent(System.Type type) => default;
        public T GetComponentInChildren<T>() => default;
        public T[] GetComponents<T>() => default;
        public T[] GetComponentsInChildren<T>() => default;
        public T AddComponent<T>() where T : Component => default;
        public Component AddComponent(System.Type componentType) => default;
        public void SetActive(bool value) { }
        public static GameObject Find(string name) => default;
        public static GameObject FindWithTag(string tag) => default;
    }
    [System.Flags]
    public enum HideFlags { None = 0, HideInHierarchy = 1, HideInInspector = 2, DontSave = 4, NotEditable = 8, HideAndDontSave = 13 }
    public class Camera : Behaviour {
        public static Camera main { get; }
        public static Camera current { get; }
        public static Camera[] allCameras { get; }
        public float fieldOfView { get; set; }
        public float aspect { get; set; }
        // An orthographic camera is a screen-space overlay - a HUD or a map pass -
        // and a head basis has no meaning for one. It is the general test for
        // "should this camera be given the head rotation", which a rig full of
        // helper cameras needs and a culling-mask comparison cannot give.
        public bool orthographic { get; set; }
        public float orthographicSize { get; set; }
        public float nearClipPlane { get; set; }
        public float farClipPlane { get; set; }
        public RenderTexture targetTexture { get; set; }
        public Matrix4x4 worldToCameraMatrix { get; set; }
        public Matrix4x4 cameraToWorldMatrix { get; }
        public Matrix4x4 projectionMatrix { get; set; }
        public CameraClearFlags clearFlags { get; set; }
        public Color backgroundColor { get; set; }
        public int cullingMask { get; set; }
        public float depth { get; set; }
        public Rect rect { get; set; }
        public Vector3 WorldToScreenPoint(Vector3 position) => default;
        public Vector3 WorldToViewportPoint(Vector3 position) => default;
        public Vector3 ScreenToWorldPoint(Vector3 position) => default;
        public Ray ScreenPointToRay(Vector3 pos) => default;
        public void Render() { }
        public void ResetWorldToCameraMatrix() { }
        public void ResetProjectionMatrix() { }
    }
    public enum CameraClearFlags { Skybox = 1, Color = 2, SolidColor = 2, Depth = 3, Nothing = 4 }
    // VR and Reflection arrived in Unity 5.4; Painscreek and Crawl declare only the first
    // three. An enum member is a literal at the use site, so naming one costs nothing at
    // run - the comparison simply never matches on those games.
    public class RenderTexture : Object { internal RenderTexture() { } }
    public struct Matrix4x4 {
        public float m00, m01, m02, m03, m10, m11, m12, m13, m20, m21, m22, m23, m30, m31, m32, m33;
        public static Matrix4x4 identity => default;
        public Vector4 GetColumn(int index) => default;
        public void SetColumn(int index, Vector4 column) { }
        public Vector4 GetRow(int index) => default;
        public void SetRow(int index, Vector4 row) { }
        public static Matrix4x4 TRS(Vector3 pos, Quaternion q, Vector3 s) => default;
        public static Matrix4x4 Perspective(float fov, float aspect, float zNear, float zFar) => default;
        public static Matrix4x4 Scale(Vector3 v) => default;
        public static Matrix4x4 operator *(Matrix4x4 lhs, Matrix4x4 rhs) => default;
        public Matrix4x4 inverse => default;
        public static Vector4 operator *(Matrix4x4 lhs, Vector4 vector) => default;
        public static bool operator ==(Matrix4x4 lhs, Matrix4x4 rhs) => false;
        public static bool operator !=(Matrix4x4 lhs, Matrix4x4 rhs) => true;
        public override bool Equals(object other) => false;
        public override int GetHashCode() => 0;
        public Vector3 MultiplyPoint(Vector3 point) => default;
        public Vector3 MultiplyPoint3x4(Vector3 point) => default;
        public Vector3 MultiplyVector(Vector3 vector) => default;
        public float this[int row, int column] { get => 0; set { } }
    }
    public struct Vector4 {
        public float x, y, z, w;
        public Vector4(float x, float y, float z, float w) { this.x = x; this.y = y; this.z = z; this.w = w; }
    }
    public struct Quaternion {
        public float x, y, z, w;
        private Vector3 _eulerAngles;
        public Quaternion(float x, float y, float z, float w) { this.x = x; this.y = y; this.z = z; this.w = w; _eulerAngles = default; }
        public Vector3 eulerAngles { get => _eulerAngles; set => _eulerAngles = value; }
        public static Quaternion identity => new Quaternion(0, 0, 0, 1);
        public static Quaternion Euler(float x, float y, float z) => default;
        public static Quaternion Euler(Vector3 euler) => default;
        public static Quaternion AngleAxis(float angle, Vector3 axis) => default;
        public static Quaternion LookRotation(Vector3 forward) => default;
        public static Quaternion LookRotation(Vector3 forward, Vector3 upwards) => default;
        public static Quaternion Slerp(Quaternion a, Quaternion b, float t) => default;
        public static Quaternion Lerp(Quaternion a, Quaternion b, float t) => default;
        public static Quaternion Inverse(Quaternion rotation) => default;
        public static float Angle(Quaternion a, Quaternion b) => 0;
        public static Quaternion operator *(Quaternion lhs, Quaternion rhs) => default;
        public static Vector3 operator *(Quaternion rotation, Vector3 point) => default;
        public static bool operator ==(Quaternion lhs, Quaternion rhs) => false;
        public static bool operator !=(Quaternion lhs, Quaternion rhs) => true;
        public override bool Equals(object other) => false;
        public override int GetHashCode() => 0;
    }
    public struct Vector3 {
        public float x, y, z;
        public Vector3(float x, float y, float z) { this.x = x; this.y = y; this.z = z; }
        public float magnitude => default;
        public float sqrMagnitude => default;
        public Vector3 normalized => default;
        public static Vector3 zero => new Vector3(0, 0, 0);
        public static Vector3 one => new Vector3(1, 1, 1);
        public static Vector3 up => new Vector3(0, 1, 0);
        public static Vector3 down => new Vector3(0, -1, 0);
        public static Vector3 forward => new Vector3(0, 0, 1);
        public static Vector3 back => new Vector3(0, 0, -1);
        public static Vector3 left => new Vector3(-1, 0, 0);
        public static Vector3 right => new Vector3(1, 0, 0);
        public static Vector3 Lerp(Vector3 a, Vector3 b, float t) => default;
        public static float Dot(Vector3 lhs, Vector3 rhs) => 0;
        public static Vector3 Cross(Vector3 lhs, Vector3 rhs) => default;
        public static float Distance(Vector3 a, Vector3 b) => 0;
        public static float Angle(Vector3 from, Vector3 to) => 0;
        public static Vector3 Scale(Vector3 a, Vector3 b) => new Vector3(a.x * b.x, a.y * b.y, a.z * b.z);
        public static Vector3 operator +(Vector3 a, Vector3 b) => default;
        public static Vector3 operator -(Vector3 a, Vector3 b) => default;
        public static Vector3 operator -(Vector3 a) => new Vector3(-a.x, -a.y, -a.z);
        public static Vector3 operator *(Vector3 a, float d) => default;
        public static Vector3 operator *(float d, Vector3 a) => default;
        public static Vector3 operator /(Vector3 a, float d) => default;
        public static bool operator ==(Vector3 lhs, Vector3 rhs) => false;
        public static bool operator !=(Vector3 lhs, Vector3 rhs) => true;
        public override bool Equals(object other) => false;
        public override int GetHashCode() => 0;
    }
    public struct Vector2 {
        public float x, y;
        public Vector2(float x, float y) { this.x = x; this.y = y; }
        public static Vector2 zero => new Vector2(0, 0);
        public static Vector2 one => new Vector2(1, 1);
        public static Vector2 Lerp(Vector2 a, Vector2 b, float t) => default;
        public static Vector2 operator +(Vector2 a, Vector2 b) => default;
        public static Vector2 operator -(Vector2 a, Vector2 b) => default;
        public static Vector2 operator *(Vector2 a, float d) => default;
        public static Vector2 operator *(float d, Vector2 a) => default;
        public static Vector2 operator /(Vector2 a, float d) => default;
        public static implicit operator Vector3(Vector2 v) => new Vector3(v.x, v.y, 0);
        public static implicit operator Vector2(Vector3 v) => new Vector2(v.x, v.y);
    }
    public struct Ray {
        public Vector3 origin { get; set; }
        public Vector3 direction { get; set; }
        public Ray(Vector3 origin, Vector3 direction) { this.origin = origin; this.direction = direction; }
    }
    public static class Time {
        public static float time { get; }
        public static float deltaTime { get; }
        public static float fixedDeltaTime { get; set; }
        public static float timeScale { get; set; }
        public static int frameCount { get; }
        public static float realtimeSinceStartup { get; }
    }
    public static class Input {
        public static bool GetKeyDown(KeyCode key) => false;
        public static bool GetKeyUp(KeyCode key) => false;
        public static bool GetKey(KeyCode key) => false;
        public static bool GetMouseButton(int button) => false;
        public static bool GetMouseButtonDown(int button) => false;
        public static bool GetMouseButtonUp(int button) => false;
        public static float GetAxis(string axisName) => 0;
        public static float GetAxisRaw(string axisName) => 0;
        public static Vector3 mousePosition { get; }
        public static bool anyKey { get; }
        public static bool anyKeyDown { get; }
    }
    public enum KeyCode {
        None = 0, Backspace = 8, Tab = 9, Clear = 12, Return = 13, Pause = 19, Escape = 27, Space = 32,
        Alpha0 = 48, Alpha1 = 49, Alpha2 = 50, Alpha3 = 51, Alpha4 = 52, Alpha5 = 53, Alpha6 = 54,
        Alpha7 = 55, Alpha8 = 56, Alpha9 = 57, A = 97, B = 98, C = 99, D = 100, E = 101, F = 102, G = 103,
        H = 104, I = 105, J = 106, K = 107, L = 108, M = 109, N = 110, O = 111, P = 112, Q = 113, R = 114,
        S = 115, T = 116, U = 117, V = 118, W = 119, X = 120, Y = 121, Z = 122, Delete = 127, Keypad0 = 256,
        Keypad1 = 257, Keypad2 = 258, Keypad3 = 259, Keypad4 = 260, Keypad5 = 261, Keypad6 = 262,
        Keypad7 = 263, Keypad8 = 264, Keypad9 = 265, F1 = 282, F2 = 283, F3 = 284, F4 = 285, F5 = 286,
        F6 = 287, F7 = 288, F8 = 289, F9 = 290, F10 = 291, F11 = 292, F12 = 293, F13 = 294, F14 = 295,
        F15 = 296, UpArrow = 273, DownArrow = 274, RightArrow = 275, LeftArrow = 276, Insert = 277,
        Home = 278, End = 279, PageUp = 280, PageDown = 281, RightShift = 303, LeftShift = 304,
        RightControl = 305, LeftControl = 306, RightAlt = 307, LeftAlt = 308, Mouse0 = 323, Mouse1 = 324,
        Mouse2 = 325
    }
    // A struct in the shipped engine, like LayerMask. Every member is static and no
    // signature anywhere mentions the type, so the old `static class` bound correctly;
    // it is a struct here so the file has one rule for class-vs-struct rather than two.
    public struct Mathf {
        public const float PI = 3.14159274f;
        public const float Deg2Rad = 0.0174532924f;
        public const float Rad2Deg = 57.29578f;
        public static float Abs(float f) => System.Math.Abs(f);
        public static int Abs(int value) => System.Math.Abs(value);
        public static float Min(float a, float b) => a < b ? a : b;
        public static int Min(int a, int b) => a < b ? a : b;
        public static float Max(float a, float b) => a > b ? a : b;
        public static int Max(int a, int b) => a > b ? a : b;
        public static float Clamp(float value, float min, float max) => value < min ? min : value > max ? max : value;
        public static int Clamp(int value, int min, int max) => value < min ? min : value > max ? max : value;
        public static float Clamp01(float value) => Clamp(value, 0, 1);
        public static float Lerp(float a, float b, float t) => a + (b - a) * Clamp01(t);
        public static float InverseLerp(float a, float b, float value) => (value - a) / (b - a);
        public static float Sin(float f) => (float)System.Math.Sin(f);
        public static float Cos(float f) => (float)System.Math.Cos(f);
        public static float Tan(float f) => (float)System.Math.Tan(f);
        public static float Asin(float f) => (float)System.Math.Asin(f);
        public static float Acos(float f) => (float)System.Math.Acos(f);
        public static float Atan(float f) => (float)System.Math.Atan(f);
        public static float Atan2(float y, float x) => (float)System.Math.Atan2(y, x);
        public static float Sqrt(float f) => (float)System.Math.Sqrt(f);
        public static float Floor(float f) => (float)System.Math.Floor(f);
        public static float Ceil(float f) => (float)System.Math.Ceiling(f);
        public static float Round(float f) => (float)System.Math.Round(f);
        public static int FloorToInt(float f) => (int)System.Math.Floor(f);
        public static int CeilToInt(float f) => (int)System.Math.Ceiling(f);
        public static int RoundToInt(float f) => (int)System.Math.Round(f);
        public static float Pow(float f, float p) => (float)System.Math.Pow(f, p);
        public static float Exp(float power) => (float)System.Math.Exp(power);
        public static float SmoothStep(float from, float to, float t) { t = Clamp01(t); return from + (to - from) * t * t * (3f - 2f * t); }
    }
    public static class Debug {
        public static void Log(object message) { }
        public static void LogWarning(object message) { }
        public static void LogError(object message) { }
        public static void DrawLine(Vector3 start, Vector3 end) { }
        public static void DrawRay(Vector3 start, Vector3 dir) { }
    }
    public static class GUIUtility {
        public static int keyboardControl { get; set; }
        public static int hotControl { get; set; }
    }
    public class GUIStyle {
        public GUIStyle() { }
        public GUIStyle(GUIStyle other) { }
        public int fontSize { get; set; }
        public TextAnchor alignment { get; set; }
        public GUIStyleState normal { get; set; }
        public Font font { get; set; }
        public bool wordWrap { get; set; }
        public FontStyle fontStyle { get; set; }
        public Vector2 CalcSize(GUIContent content) => default;
    }
    public enum FontStyle { Normal, Bold, Italic, BoldAndItalic }
    public class GUIStyleState {
        public Color textColor { get; set; }
        public Texture2D background { get; set; }
    }
    public class Font : Object { }
    public enum TextAnchor { UpperLeft, UpperCenter, UpperRight, MiddleLeft, MiddleCenter, MiddleRight, LowerLeft, LowerCenter, LowerRight }
    public static class GUI {
        public static Color color { get; set; }
        public static Color backgroundColor { get; set; }
        public static Color contentColor { get; set; }
        public static Matrix4x4 matrix { get; set; }
        public static GUISkin skin { get; set; }
        public static void Label(Rect position, string text) { }
        public static void Label(Rect position, string text, GUIStyle style) { }
        public static void Label(Rect position, GUIContent content) { }
        public static void Label(Rect position, GUIContent content, GUIStyle style) { }
        public static void Box(Rect position, string text) { }
        public static void Box(Rect position, string text, GUIStyle style) { }
        public static void Box(Rect position, GUIContent content) { }
        public static void Box(Rect position, GUIContent content, GUIStyle style) { }
        public static bool Button(Rect position, string text) => false;
        public static bool Button(Rect position, string text, GUIStyle style) => false;
        public static void DrawTexture(Rect position, Texture image) { }
        public static void DrawTexture(Rect position, Texture image, ScaleMode scaleMode) { }
        public static void BeginGroup(Rect position) { }
        public static void EndGroup() { }
    }
    public class GUIContent {
        // A static FIELD in the real engine; a property here emits call get_none.
        public static GUIContent none = new GUIContent();
        public string text { get; set; }
        public Texture image { get; set; }
        public GUIContent() { }
        public GUIContent(string text) { this.text = text; }
    }
    public class GUISkin : Object {
        public GUIStyle label { get; }
        public GUIStyle button { get; }
        public GUIStyle box { get; }
    }
    public class Texture : Object {
        public int width { get; }
        public int height { get; }
        // Declared on Texture in the real engine, not on Texture2D.
        public FilterMode filterMode { get; set; }
    }
    public class Sprite : Object {
        public Texture2D texture { get; }
        public Rect rect { get; }
    }
    public class Texture2D : Texture {
        public Texture2D(int width, int height) { }
        public Texture2D(int width, int height, TextureFormat format, bool mipChain) { }
        public void SetPixel(int x, int y, Color color) { }
        public void SetPixels(Color[] colors) { }
        public Color GetPixel(int x, int y) => default;
        public Color[] GetPixels() => new Color[0];
        public void Apply() { }
    }
    // Read out of the shipped enum, unanimous across eight games from Unity 5.3 (Crawl,
    // Painscreek) to Unity 6 (Valheim). The numbering is NOT sequential and never was: the
    // bare 0..8 that stood here shipped ARGB32 as 4, which the engine reads as RGBA32, and
    // would have baked RGB24 as ARGB4444 and DXT5 as RGB565.
    public enum TextureFormat {
        Alpha8 = 1, ARGB4444 = 2, RGB24 = 3, RGBA32 = 4, ARGB32 = 5, RGB565 = 7,
        DXT1 = 10, DXT5 = 12
    }
    public enum FilterMode { Point, Bilinear, Trilinear }
    public enum ScaleMode { StretchToFill, ScaleAndCrop, ScaleToFit }
    // x/y/width/height are PROPERTIES in the real UnityEngine, not fields.
    // Declaring them as fields makes the compiler emit ldfld, which throws
    // MissingFieldException against the shipped assembly.
    public struct Rect {
        private float _x, _y, _width, _height;
        public Rect(float x, float y, float width, float height) { _x = x; _y = y; _width = width; _height = height; }
        public float x { get => _x; set => _x = value; }
        public float y { get => _y; set => _y = value; }
        public float width { get => _width; set => _width = value; }
        public float height { get => _height; set => _height = value; }
        public float xMin { get => _x; set => _x = value; }
        public float xMax { get => _x + _width; set => _width = value - _x; }
        public float yMin { get => _y; set => _y = value; }
        public float yMax { get => _y + _height; set => _height = value - _y; }
        public Vector2 center { get => new Vector2(_x + _width / 2, _y + _height / 2); set { _x = value.x - _width / 2; _y = value.y - _height / 2; } }
        public bool Contains(Vector2 point) => false;
    }
    public struct Color {
        public float r, g, b, a;
        public Color(float r, float g, float b) { this.r = r; this.g = g; this.b = b; this.a = 1; }
        public Color(float r, float g, float b, float a) { this.r = r; this.g = g; this.b = b; this.a = a; }
        public static Color white => new Color(1, 1, 1, 1);
        public static Color black => new Color(0, 0, 0, 1);
        public static Color red => new Color(1, 0, 0, 1);
        public static Color green => new Color(0, 1, 0, 1);
        public static Color blue => new Color(0, 0, 1, 1);
        public static Color yellow => new Color(1, 1, 0, 1);
        public static Color cyan => new Color(0, 1, 1, 1);
        public static Color magenta => new Color(1, 0, 1, 1);
        public static Color gray => new Color(0.5f, 0.5f, 0.5f, 1);
        public static Color grey => gray;
        public static Color clear => new Color(0, 0, 0, 0);
        public static Color Lerp(Color a, Color b, float t) => default;
        public static bool operator ==(Color lhs, Color rhs) => lhs.r == rhs.r && lhs.g == rhs.g && lhs.b == rhs.b && lhs.a == rhs.a;
        public static bool operator !=(Color lhs, Color rhs) => !(lhs == rhs);
        public override bool Equals(object other) => false;
        public override int GetHashCode() => 0;
    }
    public struct Color32 {
        public byte r, g, b, a;
        public Color32(byte r, byte g, byte b, byte a) { this.r = r; this.g = g; this.b = b; this.a = a; }
        public static implicit operator Color(Color32 c) => new Color(c.r / 255f, c.g / 255f, c.b / 255f, c.a / 255f);
        public static implicit operator Color32(Color c) => new Color32((byte)(c.r * 255), (byte)(c.g * 255), (byte)(c.b * 255), (byte)(c.a * 255));
    }
    public class Material : Object {
        public Material(Shader shader) { }
        public Material(Material source) { }
        public Color color { get; set; }
        public Shader shader { get; set; }
        public int renderQueue { get; set; }
        public void SetFloat(string name, float value) { }
        public void SetColor(string name, Color value) { }
        public void SetTexture(string name, Texture value) { }
    }
    public class Shader : Object { public static Shader Find(string name) => default; }
    public static class Screen {
        public static int width { get; }
        public static int height { get; }
        public static float dpi { get; }
        public static Resolution currentResolution { get; }
        public static bool fullScreen { get; set; }
        public static bool showCursor { get; set; }
        public static bool lockCursor { get; set; }
    }
    public static class SystemInfo { public static string graphicsDeviceVersion { get; } }
    public static class QualitySettings {
        public static int vSyncCount { get; set; }
        public static int GetQualityLevel() => 0;
        public static void SetQualityLevel(int index) { }
        public static void SetQualityLevel(int index, bool applyExpensiveChanges) { }
        public static string[] names { get; }
    }
    public struct Resolution { public int width { get; set; } public int height { get; set; } public int refreshRate { get; set; } }
    public static class Application {
        public static string dataPath { get; }
        public static string persistentDataPath { get; }
        public static string streamingAssetsPath { get; }
        public static RuntimePlatform platform { get; }
        // Unity 4's scene name; SceneManager came in Unity 5.3.
        public static string loadedLevelName { get; }
        public static bool isPlaying { get; }
        public static bool isEditor { get; }
        public static int targetFrameRate { get; set; }
        public static bool runInBackground { get; set; }
        public static void Quit() { }
    }
    // Same eight games, same unanimity. The bare 0..7 that stood here made
    // `Application.platform == RuntimePlatform.WindowsPlayer` compile to a comparison
    // against 1, which is OSXPlayer, so the Windows branch never ran on Windows.
    public enum RuntimePlatform {
        OSXEditor = 0, OSXPlayer = 1, WindowsPlayer = 2, WindowsEditor = 7,
        IPhonePlayer = 8, Android = 11, LinuxPlayer = 13
    }
    public static class PlayerPrefs {
        public static void SetFloat(string key, float value) { }
        public static float GetFloat(string key) => 0;
        public static float GetFloat(string key, float defaultValue) => defaultValue;
        public static void SetInt(string key, int value) { }
        public static int GetInt(string key) => 0;
        public static int GetInt(string key, int defaultValue) => defaultValue;
        public static void SetString(string key, string value) { }
        public static string GetString(string key) => "";
        public static string GetString(string key, string defaultValue) => defaultValue;
        public static bool HasKey(string key) => false;
        public static void DeleteKey(string key) { }
        public static void Save() { }
    }
    public class Rigidbody : Component {
        public Vector3 velocity { get; set; }
        public Vector3 angularVelocity { get; set; }
        public bool isKinematic { get; set; }
        public bool useGravity { get; set; }
    }
    public class Collider : Component {
        public bool enabled { get; set; }
        public bool isTrigger { get; set; }
    }
    public struct RaycastHit {
        public Vector3 point { get; }
        public Vector3 normal { get; }
        public float distance { get; }
        public Collider collider { get; }
        public Transform transform { get; }
    }
    public static class Physics {
        // Read out of the Constant table of two shipped UnityEngine.PhysicsModule.dll
        // (Unity 2021.3.45 mono and an IL2CPP interop assembly): IgnoreRaycastLayer = 4,
        // DefaultRaycastLayers = -5, AllLayers = -1. These are consts, so the literal is
        // inlined into every mod that reads one. Four of the fifteen copies of this file
        // had DefaultRaycastLayers = ~0 (-1), which is AllLayers - their aim raycasts hit
        // colliders on the Ignore Raycast layer.
        public const int IgnoreRaycastLayer = 1 << 2;
        public const int DefaultRaycastLayers = ~(1 << 2);
        public const int AllLayers = ~0;
        public static bool Raycast(Ray ray, out RaycastHit hitInfo) { hitInfo = default; return false; }
        public static bool Raycast(Ray ray, out RaycastHit hitInfo, float maxDistance) { hitInfo = default; return false; }
        public static bool Raycast(Ray ray, out RaycastHit hitInfo, float maxDistance, int layerMask) { hitInfo = default; return false; }
        public static bool Raycast(Vector3 origin, Vector3 direction, out RaycastHit hitInfo, float maxDistance) { hitInfo = default; return false; }
        public static bool Raycast(Vector3 origin, Vector3 direction, out RaycastHit hitInfo, float maxDistance, int layerMask) { hitInfo = default; return false; }
        public static bool Raycast(Vector3 origin, Vector3 direction, float maxDistance) => false;
        public static bool Raycast(Vector3 origin, Vector3 direction, float maxDistance, int layerMask) => false;
        // Unity 4 has no NonAlloc casts and no QueryTriggerInteraction.
        public static RaycastHit[] RaycastAll(Vector3 origin, Vector3 direction, float maxDistance, int layerMask) => new RaycastHit[0];
        public static RaycastHit[] SphereCastAll(Vector3 origin, float radius, Vector3 direction, float distance, int layerMask) => new RaycastHit[0];
        public static Collider[] OverlapSphere(Vector3 position, float radius, int layerMask) => new Collider[0];
    }
    public static class Resources {
        public static T Load<T>(string path) where T : Object => default;
        public static Object Load(string path) => default;
        public static T[] FindObjectsOfTypeAll<T>() where T : Object => new T[0];
        public static Object[] FindObjectsOfTypeAll(System.Type type) => new Object[0];
    }
    // A STRUCT in the shipped engine, verified on Unity 5.3 and Unity 6. Declared as a class
    // here, `LayerMask m = 8;` emitted `call class LayerMask op_Implicit(int32)` and the
    // reference did not bind at run.
    public struct LayerMask {
        public int value { get; set; }
        public static int NameToLayer(string layerName) => 0;
        public static string LayerToName(int layer) => "";
        public static implicit operator int(LayerMask mask) => mask.value;
        public static implicit operator LayerMask(int intVal) => new LayerMask { value = intVal };
    }
    public static class GL {
        public static void PushMatrix() { }
        public static void PopMatrix() { }
        public static void LoadPixelMatrix() { }
        public static void LoadOrtho() { }
        public static void Clear(bool clearDepth, bool clearColor, Color backgroundColor, float depth) { }
        public static void Begin(int mode) { }
        public static void End() { }
        public static void Vertex3(float x, float y, float z) { }
        public static void Color(Color c) { }
        public const int LINES = 1;
        public const int TRIANGLES = 4;
        public const int QUADS = 7;
    }

    // A game's animator state layer, for mods that read what the player character is
    // doing rather than driving it. shortNameHash is the state's own name; fullPathHash
    // includes the layer and any sub-state machine, so the two differ and a mod that
    // compares StringToHash("someState") must read the short one.
    public struct AnimatorStateInfo {
        public int tagHash { get; }
        public float normalizedTime { get; }
        public float length { get; }
    }
    public class Animator : Behaviour {
        public float GetFloat(string name) => 0;
        public float GetFloat(int id) => 0;
        public void SetFloat(string name, float value) { }
        public void SetFloat(int id, float value) { }
        public bool GetBool(string name) => false;
        public void SetBool(string name, bool value) { }
        public int GetInteger(string name) => 0;
        public void SetInteger(string name, int value) { }
        public void SetTrigger(string name) { }
        public int layerCount { get; }
        public AnimatorStateInfo GetCurrentAnimatorStateInfo(int layerIndex) => default(AnimatorStateInfo);
        public AnimatorStateInfo GetNextAnimatorStateInfo(int layerIndex) => default(AnimatorStateInfo);
        public bool IsInTransition(int layerIndex) => false;
        public static int StringToHash(string name) => 0;
    }
    public class Renderer : Component {
        public bool enabled { get; set; }
        public Material material { get; set; }
        public Material[] materials { get; set; }
        public Material sharedMaterial { get; set; }
        public Bounds bounds { get; }
        // Unity 4's switch; shadowCastingMode came in Unity 5.
        public bool castShadows { get; set; }
    }
    public class MeshRenderer : Renderer { }
    public class SkinnedMeshRenderer : Renderer { public bool updateWhenOffscreen { get; set; } }
    public class MeshFilter : Component { public Mesh mesh { get; set; } public Mesh sharedMesh { get; set; } }
    public class Mesh : Object {
        public Bounds bounds { get; set; }
        public Vector3[] vertices { get; set; }
        public Color[] colors { get; set; }
        public int[] triangles { get; set; }
        public void RecalculateBounds() { }
    }
    public struct Bounds {
        private Vector3 _center, _size;
        public Bounds(Vector3 center, Vector3 size) { _center = center; _size = size; }
        public Vector3 center { get => _center; set => _center = value; }
        public Vector3 size { get => _size; set => _size = value; }
        public Vector3 extents { get => _size * 0.5f; set => _size = value * 2f; }
        public Vector3 min { get => _center - _size * 0.5f; }
        public Vector3 max { get => _center + _size * 0.5f; }
        public bool Contains(Vector3 point) => false;
        public void Encapsulate(Vector3 point) { }
        public void Encapsulate(Bounds bounds) { }
    }
    [System.AttributeUsage(System.AttributeTargets.Field)] public class SerializeField : System.Attribute { }
    [System.AttributeUsage(System.AttributeTargets.Field)] public class HideInInspector : System.Attribute { }
    [System.AttributeUsage(System.AttributeTargets.Field)] public class RangeAttribute : System.Attribute { public RangeAttribute(float min, float max) { } }
}
namespace UnityEngine.Rendering {
}
