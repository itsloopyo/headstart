// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { memo, useEffect, useMemo, useRef } from "react";
import { Canvas, useFrame, useThree } from "@react-three/fiber";
import * as THREE from "three";
import type { PoseFeed } from "@/lib/pose";
import { headPalette, palette } from "@/lib/palette";

const DEG = Math.PI / 180;
const ACTION = new THREE.Color(palette.action);
const GOOD = new THREE.Color(palette.good);
const IDLE = new THREE.Color(palette.idle);
// One head unit is about 10 cm, so the wire's centimetres divide by 10.
const CM = 0.1;
// Where the head turns about: the top of the neck, not the middle of the skull.
const PIVOT_Y = -0.85;

// Close and low, so the head fills the strip instead of the compass.
const CAMERA_AT = [0, 0.7, 8.0] as const;
const LOOK_AT_Y = -0.2;

/**
 * The head drawn facing you, as a mirror would show it, turned by the pose exactly as
 * the tracker sends it. It draws only when the pose or `live` changes, and while the visor
 * eases to its new colour.
 */
export const HeadView = memo(function HeadView({ pose, live }: { pose: PoseFeed; live: boolean }) {
  return (
    <Canvas
      frameloop="demand"
      camera={{ fov: 26, near: 0.1, far: 60, position: [...CAMERA_AT] }}
      onCreated={({ camera }) => camera.lookAt(0, LOOK_AT_Y, 0)}
      dpr={[1, 2]}
      gl={{ antialias: true, alpha: true }}
    >
      <Redraw pose={pose} live={live} />
      <ambientLight intensity={0.35} />
      <directionalLight position={[3, 4, 5]} intensity={1.1} />
      <directionalLight position={[-4, 1, -3]} intensity={0.6} color={palette.action} />
      <Compass pose={pose} live={live} />
      <Head pose={pose} live={live} />
    </Canvas>
  );
});

/** Asks for a frame whenever the pose changes or the tracker goes live or quiet. */
function Redraw({ pose, live }: { pose: PoseFeed; live: boolean }) {
  const invalidate = useThree((s) => s.invalidate);
  useEffect(() => pose.subscribe(() => invalidate()), [pose, invalidate]);
  useEffect(() => invalidate(), [live, invalidate]);
  return null;
}

/** Close enough to its target that a further step would not show. */
const SETTLED = 1e-3;

function Head({ pose, live }: { pose: PoseFeed; live: boolean }) {
  const body = useRef<THREE.Group>(null);
  const group = useRef<THREE.Group>(null);
  const visor = useRef<THREE.MeshStandardMaterial>(null);
  const beam = useRef<THREE.MeshBasicMaterial>(null);
  const wire = useMemo(() => new THREE.EdgesGeometry(new THREE.IcosahedronGeometry(1.03, 2)), []);

  useFrame((state, delta) => {
    const g = group.current;
    const b = body.current;
    if (!g || !b) return;
    const p = pose.current;
    if (p) {
      // Signs set by watching this view with a live tracker (2026-11-01): yaw, roll
      // and z come out mirrored otherwise.
      g.rotation.order = "YXZ";
      g.rotation.set(-p.pitch * DEG, -p.yaw * DEG, p.roll * DEG);
      b.position.set(p.x * CM, p.y * CM, -p.z * CM);
    }
    const target = live ? GOOD : IDLE;
    // Frames come only on demand, so the first after a quiet spell would jump the whole way.
    const dt = Math.min(delta, 1 / 30);
    const k = 1 - Math.exp(-dt * 6);
    const v = visor.current;
    const opacity = live ? 0.55 : 0;
    v?.emissive.lerp(target, k);
    v?.color.lerp(target, k);
    if (beam.current) beam.current.opacity += (opacity - beam.current.opacity) * k;
    const settled =
      (!v || (colourGap(v.emissive, target) < SETTLED && colourGap(v.color, target) < SETTLED)) &&
      (!beam.current || Math.abs(beam.current.opacity - opacity) < SETTLED);
    if (!settled) state.invalidate();
  });

  return (
    <group ref={body}>
      <mesh position={[0, -1.15, -0.08]}>
        <cylinderGeometry args={[0.36, 0.44, 0.6, 32]} />
        <meshStandardMaterial color={headPalette.neck} roughness={0.7} />
      </mesh>
      <group ref={group} position={[0, PIVOT_Y, 0]}>
        <group position={[0, -PIVOT_Y, 0]}>
          <mesh scale={[0.84, 1, 0.94]}>
            <sphereGeometry args={[1, 48, 32]} />
            <meshStandardMaterial color={headPalette.skull} roughness={0.55} metalness={0.15} />
          </mesh>
          <lineSegments geometry={wire} scale={[0.84, 1, 0.94]}>
            <lineBasicMaterial color={ACTION} transparent opacity={0.28} />
          </lineSegments>
          {/* The visor marks where the face points. */}
          <mesh position={[0, 0.12, 0]} scale={[0.86, 1, 0.96]}>
            <cylinderGeometry args={[1.02, 1.02, 0.17, 48, 1, true, -0.95, 1.9]} />
            <meshStandardMaterial ref={visor} color={IDLE} emissive={IDLE} emissiveIntensity={0.9} side={THREE.DoubleSide} />
          </mesh>
          <mesh position={[0, 0.12, 2.05]} rotation={[Math.PI / 2, 0, 0]}>
            <cylinderGeometry args={[0.006, 0.035, 2.2, 12, 1, true]} />
            <meshBasicMaterial ref={beam} color={GOOD} transparent opacity={0} depthWrite={false} />
          </mesh>
        </group>
      </group>
    </group>
  );
}

const colourGap = (a: THREE.Color, b: THREE.Color) => Math.max(Math.abs(a.r - b.r), Math.abs(a.g - b.g), Math.abs(a.b - b.b));

/** A ring of degree ticks under the head with a marker that follows yaw. */
function Compass({ pose, live }: { pose: PoseFeed; live: boolean }) {
  const marker = useRef<THREE.Group>(null);
  const ticks = useMemo(() => {
    const out: { angle: number; major: boolean }[] = [];
    for (let a = 0; a < 360; a += 10) out.push({ angle: a * DEG, major: a % 30 === 0 });
    return out;
  }, []);

  useFrame(() => {
    const p = pose.current;
    if (marker.current && p) marker.current.rotation.y = -p.yaw * DEG;
  });

  return (
    <group position={[0, -1.6, 0]}>
      <mesh rotation={[-Math.PI / 2, 0, 0]}>
        <ringGeometry args={[2.3, 2.33, 128]} />
        <meshBasicMaterial color={palette.line} />
      </mesh>
      {ticks.map((t) => (
        <mesh
          key={t.angle}
          position={[Math.sin(t.angle) * 2.45, 0, Math.cos(t.angle) * 2.45]}
          rotation={[-Math.PI / 2, 0, -t.angle]}
        >
          <planeGeometry args={[0.025, t.major ? 0.22 : 0.1]} />
          <meshBasicMaterial color={t.major ? palette.idle : headPalette.minorTick} />
        </mesh>
      ))}
      <group ref={marker}>
        <mesh position={[0, 0.01, 2.08]} rotation={[-Math.PI / 2, 0, 0]}>
          <circleGeometry args={[0.1, 3]} />
          <meshBasicMaterial color={live ? palette.good : palette.idle} />
        </mesh>
      </group>
    </group>
  );
}
