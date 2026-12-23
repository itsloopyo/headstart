// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

using System;
using System.Collections.Generic;
using System.Reflection;
using UnityEngine;

namespace UniversalHeadTracking.Unity
{
    /// <summary>
    /// When a scriptable render pipeline has drawn a round of cameras: RenderPipelineManager's
    /// endContextRendering since Unity 2021.1, endFrameRendering since 2019.1. The event's context
    /// type is the game's own Unity's, so the handler is bound to it by reflection.
    /// </summary>
    internal sealed class PipelineLoop : IDisposable
    {
        private readonly EventInfo _event;
        private readonly Delegate _handler;

        private PipelineLoop(EventInfo ended, Delegate handler)
        {
            _event = ended;
            _handler = handler;
            ended.AddEventHandler(null, handler);
        }

        public static bool Exists => Ended() != null;

        public static PipelineLoop Watch(Action<ICollection<Camera>> ended)
        {
            EventInfo e = Ended();
            ParameterInfo[] takes = e.EventHandlerType.GetMethod("Invoke").GetParameters();
            Type forwarder = typeof(Forwarder<,>).MakeGenericType(takes[0].ParameterType, takes[1].ParameterType);
            return new PipelineLoop(e, Delegate.CreateDelegate(e.EventHandlerType, Activator.CreateInstance(forwarder, ended), forwarder.GetMethod("Invoke")));
        }

        private static EventInfo Ended()
        {
            Type manager = typeof(Camera).Assembly.GetType("UnityEngine.Rendering.RenderPipelineManager");
            return manager?.GetEvent("endContextRendering") ?? manager?.GetEvent("endFrameRendering");
        }

        public void Dispose() => _event.RemoveEventHandler(null, _handler);

        private sealed class Forwarder<TContext, TCameras> where TCameras : ICollection<Camera>
        {
            private readonly Action<ICollection<Camera>> _to;

            public Forwarder(Action<ICollection<Camera>> to)
            {
                _to = to;
            }

            public void Invoke(TContext context, TCameras cameras) => _to(cameras);
        }
    }
}
