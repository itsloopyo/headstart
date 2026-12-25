// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;
using UniversalHeadTracking.Unity.Pose;
using UniversalHeadTracking.Unity.Profiles;
using UnityEngine;

namespace UniversalHeadTracking.Unity.Runtime
{
    /// <summary>Names a module class: the name a profile's [[module]] gives, "unity.&lt;what&gt;".</summary>
    [AttributeUsage(AttributeTargets.Class)]
    public sealed class ModuleAttribute : Attribute
    {
        public ModuleAttribute(string name) { Name = name; }
        public string Name { get; }
    }

    /// <summary>What a module is handed: the profile, its own [[module]] table and the backend's parts.</summary>
    public sealed class ModuleContext
    {
        public Profile Profile;
        public TomlTable Settings;
        public Profile.Reader Reader;
        public TypeIndex Types;
        public IPathRoots Roots;
        public CameraRig Rig;
        public Host Host;
    }

    /// <summary>
    /// Code for what a profile cannot say: built into the backend, picked by name, never loaded
    /// from a path a profile gives. Each hook runs at the point of the frame its name says.
    /// </summary>
    public abstract class Module
    {
        private const BindingFlags AnyMember = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static;

        protected ModuleContext Context { get; private set; }

        internal void Bind(ModuleContext context) => Context = context;

        private string Name => ((ModuleAttribute)GetType().GetCustomAttributes(typeof(ModuleAttribute), false)[0]).Name;

        // The game's own types and members, by name: the host is not built against any game.
        protected Type GameType(string name) =>
            Context.Types.Find(name) ?? throw new InvalidOperationException(Name + ": the game has no type " + name);

        protected static FieldInfo Field(Type type, string name) => type.GetField(name, AnyMember) ?? throw new MissingFieldException(type.Name, name);

        protected static MethodInfo Method(Type type, string name) => type.GetMethod(name, AnyMember) ?? throw new MissingMethodException(type.Name, name);

        protected static PropertyInfo Property(Type type, string name) => type.GetProperty(name, AnyMember) ?? throw new MissingMemberException(type.Name, name);

        /// <summary>Reads the module's settings (unknown keys throw) and sets up. Main thread.</summary>
        public abstract void Start();

        /// <summary>Each frame, first thing in the backend's LateUpdate, before the camera is read.</summary>
        public virtual void BeginFrame() { }

        /// <summary>Each frame, after the pose for the frame is shaped and before it renders.</summary>
        public virtual void LateUpdate(bool applying, HeadPose head) { }

        /// <summary>Shapes the pose before it is drawn; a module that owns the view may replace it.</summary>
        public virtual void ShapePose(ref HeadPose head) { }

        /// <summary>Shapes the pose after the lean is cut back against the world, while it is drawn.</summary>
        public virtual void ShapeClampedPose(ref HeadPose head) { }

        /// <summary>
        /// The module tells when the player has the sights up, so the aim mode applies, and in
        /// sights locked carries the lean on a rig of its own rather than have it eased out.
        /// </summary>
        public virtual bool AimTest => false;

        /// <summary>Whether the sights are up this frame, asked before the pose is shaped.</summary>
        public virtual bool Aiming() => false;

        /// <summary>A reason to hold the pose off this frame, or null.</summary>
        public virtual string Blocked() => null;

        /// <summary>
        /// Each frame at the frame tick (Canvas.willRenderCanvases) after the backend's LateUpdate,
        /// once the game's code for the frame has run and before any camera draws. What is changed
        /// here for the render goes back in AfterRender.
        /// </summary>
        public virtual void BeforeRender() { }

        /// <summary>Each frame after every camera has drawn, before the game's next FixedUpdate or Update.</summary>
        public virtual void AfterRender() { }

        public virtual void Dispose() { }
    }

    /// <summary>
    /// A module of a game that makes its picture by hand: one of its scripts has the player's cameras draw into
    /// textures, works on those and lays the result over the screen, so drawing the cameras on the screen from an eye
    /// gives no whole picture. VR and 3D have the module make it instead, for each eye.
    /// </summary>
    public interface IComposer
    {
        /// <summary>
        /// Adds the cameras that draw the scene, the player's among them, and those that draw the HUD over it. None while
        /// the game does not make its picture so.
        /// </summary>
        void Collect(List<Camera> scene, List<Camera> hud);

        /// <summary>
        /// This frame's picture is made so. Each such frame at the frame tick, after Collect and before any canvas or
        /// camera draws.
        /// </summary>
        void Begin();

        /// <summary>
        /// The game reads what its camera sees between the draws that make one picture, so the view stays on the camera
        /// from the first to the last. The scene is then one camera's.
        /// </summary>
        bool KeepsView { get; }

        /// <summary>The share of the screen's width that the picture DrawScene draws there takes, once it has drawn one.</summary>
        float ShareOfScreen { get; }

        /// <summary>
        /// The whole picture without the HUD, seen from where the cameras are. `into` null is the screen, with
        /// everything at the size the game has it. What the game lays flat over the world in the picture has its middle
        /// `flatAt` from the picture's, to the right and up in halves of it, for both eyes to see it in one place.
        /// </summary>
        void DrawScene(RenderTexture into, int width, int height, Vector2 flatAt);

        /// <summary>The HUD, on the screen.</summary>
        void DrawHud();
    }

    public static class ModuleRegistry
    {
        private static Dictionary<string, Type> _byName;

        public static Module Create(string name)
        {
            if (_byName == null)
            {
                _byName = new Dictionary<string, Type>();
                foreach (Type t in typeof(ModuleRegistry).Assembly.GetTypes())
                {
                    object[] a = t.GetCustomAttributes(typeof(ModuleAttribute), false);
                    if (a.Length == 1) _byName.Add(((ModuleAttribute)a[0]).Name, t);
                }
            }
            if (!_byName.TryGetValue(name, out Type type))
                throw new InvalidOperationException("[[module]] " + name + " is not a module this backend has (it has: " + string.Join(", ", new List<string>(_byName.Keys).ToArray()) + ")");
            return (Module)Activator.CreateInstance(type);
        }
    }
}
