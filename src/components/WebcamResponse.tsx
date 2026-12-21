// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { memo, useEffect, useRef, useState, type PointerEvent } from "react";
import { createPortal } from "react-dom";
import { Spline } from "lucide-react";
import { num, problemOf, Said, t, type Told } from "@/lib/i18n";
import { ipc, type Axis, type ResponseEdit, type ResponseSide, type ResponseView, type ResponsePoses, type WebcamView } from "@/lib/ipc";
import { LiveWriter } from "@/lib/liveWrite";
import { palette } from "@/lib/palette";
import { amount, amountAt, AXES, presetHelp, presetLabel, sentence, SENSITIVITY, SIDES, sidesInOrder, turns } from "@/lib/response";
import { unlessSame } from "@/lib/same";
import { changeSetting, editResponse } from "@/lib/settings";
import { useWindowShown } from "@/lib/windowShown";
import { Problem, ResetButton, Segmented, Slider, Switch } from "./OptionControls";
import { Failed, type Failure } from "./Failed";
import { Card } from "./SourceCard";
import { primaryButton, secondaryButton, smallButton } from "./buttons";
import { useDialogFocus } from "./useDialogFocus";

const POSES_EVERY_MS = 66;
const LOOKS = [90, 150];

/** Player 1's head before the response and what the games get for it, about 15 times a second while `on`. */
function usePoses(on: boolean) {
  const [poses, setPoses] = useState<ResponsePoses | null>(null);
  const [error, setError] = useState<Told | null>(null);
  useEffect(() => {
    if (!on) {
      setPoses(null);
      return;
    }
    let stopped = false;
    const tick = () =>
      ipc.responsePoses().then(
        (p) => {
          if (stopped) return;
          setPoses(unlessSame(p));
          setError(null);
        },
        (e) => !stopped && setError(problemOf(e)),
      );
    void tick();
    const id = setInterval(() => void tick(), POSES_EVERY_MS);
    return () => {
      stopped = true;
      clearInterval(id);
    };
  }, [on]);
  return { poses, error };
}

/**
 * How far each axis of the webcam's pose, and of player 1's other trackers when the player asks,
 * goes for how far the head went: a sensitivity, and a curve drawn out from the centre each way, which the player shapes by its points. The card
 * draws what headshot-runtime says of the axis and sends it each edit, which is written as it
 * is made and taken at once.
 */
export const WebcamResponse = memo(function WebcamResponse({
  webcam,
  onWebcam,
  busy,
  open,
  others,
  otherLive,
}: {
  webcam: WebcamView;
  onWebcam: (view: WebcamView) => void;
  busy: boolean;
  /** The card is on screen, not folded away. */
  open: boolean;
  /** The response shapes player 1's other trackers too. */
  others: boolean;
  /** Player 1's tracker is sending. */
  otherLive: boolean;
}) {
  const { shown } = useWindowShown();
  const [axis, setAxis] = useState<Axis>("yaw");
  const [side, setSide] = useState<ResponseSide>(sidesInOrder("yaw")[0]);
  const [picked, setPicked] = useState<number | null>(null);
  const [drawn, setDrawn] = useState<{ axis: Axis; view: ResponseView } | null>(null);
  const [measuring, setMeasuring] = useState(false);
  const [error, setError] = useState<Failure | null>(null);
  const [readError, setReadError] = useState<Told | null>(null);
  const running = webcam.session?.running ?? false;
  const { poses, error: posesError } = usePoses(shown && open && (running || others));

  // Counts the edits, so an answer from before a later edit is not drawn over that edit's.
  const asked = useRef(0);
  // All six: the preset and what a reset would change are said of the whole response.
  const stored = JSON.stringify(webcam.settings.response);
  useEffect(() => {
    let stale = false;
    const mine = asked.current;
    ipc.webcamResponse(axis).then(
      (view) => {
        if (stale || mine !== asked.current) return;
        setDrawn({ axis, view });
        setReadError(null);
      },
      (e) => !stale && setReadError(problemOf(e)),
    );
    return () => {
      stale = true;
    };
  }, [axis, stored]);

  const edit = async (to: Axis, change: ResponseEdit) => {
    setError(null);
    const mine = ++asked.current;
    try {
      const edited = await editResponse(to, change);
      if (mine !== asked.current) return;
      setDrawn({ axis: to, view: edited.response });
      if (edited.select !== null) setPicked(edited.select);
    } catch (e) {
      setError({ lead: "control.not_saved.setting", why: problemOf(e) });
    }
  };
  const setting = async (change: Parameters<typeof changeSetting>[0]) => {
    setError(null);
    try {
      await changeSetting(change);
      onWebcam(await ipc.webcamState());
    } catch (e) {
      setError({ lead: "control.not_saved.setting", why: problemOf(e) });
    }
  };

  const editNow = useRef(edit);
  editNow.current = edit;
  const writer = useRef<LiveWriter<{ axis: Axis; change: ResponseEdit }> | null>(null);
  writer.current ??= new LiveWriter(({ axis: to, change }) => editNow.current(to, change));
  useEffect(() => () => writer.current?.finish(), []);

  const pick = (to: Axis) => {
    // An edit to the axis left behind answers for that axis, which is no longer drawn.
    asked.current++;
    setAxis(to);
    setSide(sidesInOrder(to)[0]);
    setPicked(null);
  };
  const whole = (change: ResponseEdit) => {
    setPicked(null);
    void edit(axis, change);
  };
  const view = drawn?.axis === axis ? drawn.view : null;
  const how = turns(axis) ? "turn" : "move";
  const step = turns(axis) ? 1 : 0.5;

  return (
    <Card icon={<Spline className="h-4 w-4" aria-hidden />} title={t("webcam.response.title")}>
      <fieldset disabled={busy} className="space-y-3">
        <legend className="sr-only">{t("webcam.response.legend")}</legend>
        {view && (
          <div className="space-y-1">
            <div className="flex flex-wrap items-center gap-x-4 gap-y-2">
              <span className="min-w-36 max-w-56 text-sm text-ink">{t("webcam.response.preset.label")}</span>
              <Segmented
                label={t("webcam.response.preset.label")}
                options={view.presets.map((mode) => ({ mode, label: presetLabel(mode) }))}
                current={view.preset}
                onPick={(preset) => whole({ kind: "apply_preset", preset })}
              />
              {view.preset === null && <span className="rounded-md bg-raised px-2.5 py-1 text-sm text-ink">{t("webcam.response.preset.custom")}</span>}
            </div>
            <p className="max-w-3xl text-xs text-muted">{presetHelp(view.preset)}</p>
          </div>
        )}
        <Segmented label={t("webcam.response.axis")} options={AXES.map((mode) => ({ mode, label: t(`strip.${mode}`) }))} current={axis} onPick={pick} />
        {view && (
          <AxisControls
            key={axis}
            axis={axis}
            view={view}
            side={side}
            chosen={picked !== null && picked < view[side].handles.length ? picked : view[side].handles.length - 1}
            poses={poses}
            leftAlone={otherLive && !running && !others}
            busy={busy}
            how={how}
            step={step}
            onSide={(to) => {
              setSide(to);
              setPicked(null);
            }}
            onPicked={setPicked}
            onSensitivity={setting}
            onEdit={(change) => edit(axis, change)}
            onDrag={(change) => writer.current!.push({ axis, change })}
            onMeasure={() => setMeasuring(true)}
          />
        )}
        {view && (
          <div className="flex flex-wrap gap-2">
            <button type="button" disabled={!view.can_reset_axis} className={smallButton} onClick={() => whole({ kind: "reset_axis" })}>
              {t("webcam.response.reset.axis")}
            </button>
            <button type="button" disabled={!view.can_reset_all} className={smallButton} onClick={() => whole({ kind: "reset_all" })}>
              {t("webcam.response.reset.all")}
            </button>
          </div>
        )}
      </fieldset>
      {view && <p className="max-w-3xl text-sm text-ink">{sentence(axis, view)}</p>}
      <div className="space-y-2">
        <div className="flex flex-wrap items-center gap-x-4 gap-y-2">
          <span id="webcam-response-others" className="min-w-36 max-w-56 text-sm text-ink">
            {t("webcam.response.others.label")}
          </span>
          <Switch
            on={others}
            labelledBy="webcam-response-others"
            describedBy="webcam-response-others-about"
            onChange={(value) => setting({ kind: "set", setting: { key: "tracker_response", value } })}
          />
        </div>
        <p id="webcam-response-others-about" className="max-w-3xl text-xs text-muted">
          {t("webcam.response.others.about")}
        </p>
      </div>
      {error && (
        <Problem>
          <Failed {...error} />
        </Problem>
      )}
      {(readError ?? posesError) && (
        <Problem>
          <Said msg={(readError ?? posesError)!} />
        </Problem>
      )}
      {measuring && view && (
        <MeasureDialog
          axis={axis}
          limits={view.limits}
          head={poses ? poses.head[axis] : null}
          onUse={(kind, reached) => {
            setMeasuring(false);
            setPicked(null);
            void edit(axis, { kind, ...reached });
          }}
          onClose={() => setMeasuring(false)}
        />
      )}
    </Card>
  );
});

/** One axis's controls, from top to bottom as the player sets it up. */
function AxisControls({
  axis,
  view,
  side,
  chosen,
  poses,
  leftAlone,
  busy,
  how,
  step,
  onSide,
  onPicked,
  onSensitivity,
  onEdit,
  onDrag,
  onMeasure,
}: {
  axis: Axis;
  view: ResponseView;
  /** The side the sliders and buttons change. */
  side: ResponseSide;
  /** The selected handle of that side. */
  chosen: number;
  poses: ResponsePoses | null;
  /** Another tracker is sending, which the response is not used on. */
  leftAlone: boolean;
  busy: boolean;
  how: "turn" | "move";
  step: number;
  onSide: (side: ResponseSide) => void;
  onPicked: (index: number | null) => void;
  onSensitivity: (change: Parameters<typeof changeSetting>[0]) => Promise<void>;
  onEdit: (change: ResponseEdit) => Promise<void>;
  onDrag: (change: ResponseEdit) => void;
  onMeasure: () => void;
}) {
  const { limits } = view;
  const shownSide = view[side];
  const outermost = shownSide.handles.at(-1)!;
  const said = sentence(axis, view);
  const clear = (change: ResponseEdit) => {
    onPicked(null);
    void onEdit(change);
  };
  return (
    <>
      <div className="flex flex-wrap items-center gap-x-4 gap-y-1">
        <label className="min-w-36 max-w-56 text-sm text-ink" htmlFor="webcam-response-sensitivity">
          {t("webcam.response.sensitivity")}
        </label>
        <Slider
          id="webcam-response-sensitivity"
          label={t("webcam.response.sensitivity")}
          {...SENSITIVITY}
          value={view.sensitivity}
          text={(value) => t("webcam.response.times", { value: num(value, 2) })}
          onSet={(value) => onSensitivity({ kind: "set", setting: { key: "webcam_response_sensitivity", value: { axis, value } } })}
        />
        {view.sensitivity_set && (
          <ResetButton label={t("webcam.response.sensitivity")} onReset={() => void onSensitivity({ kind: "reset", key: { key: "webcam_response_sensitivity", axis } })} />
        )}
      </div>
      <Live axis={axis} poses={poses} leftAlone={leftAlone} />
      <Graph
        axis={axis}
        view={view}
        side={side}
        chosen={chosen}
        poses={poses}
        busy={busy}
        label={said}
        onGrab={(grabbed, index) => {
          onSide(grabbed);
          onPicked(index);
        }}
        onDrag={(grabbed, index, x, shown_y) => onDrag({ kind: "move_point", side: grabbed, index, x, shown_y })}
      />
      <div className="flex flex-wrap items-center gap-x-4 gap-y-2">
        <span id="webcam-response-same" className="min-w-36 max-w-56 text-sm text-ink">
          {t("webcam.response.same")}
        </span>
        <Switch on={view.linked} labelledBy="webcam-response-same" onChange={(linked) => clear({ kind: "set_linked", linked })} />
        {!view.linked && (
          <Segmented
            label={t("webcam.response.side")}
            options={sidesInOrder(axis).map((mode) => ({ mode, label: t(`webcam.response.side.${SIDES[axis][mode]}`) }))}
            current={side}
            onPick={onSide}
          />
        )}
      </div>
      <div className="flex flex-wrap items-center gap-x-4 gap-y-1">
        <label className="min-w-36 max-w-56 text-sm text-ink" htmlFor="webcam-response-head">
          {t(`webcam.response.head.${how}`)}
        </label>
        <Slider
          key={side}
          id="webcam-response-head"
          label={t(`webcam.response.head.${how}`)}
          min={limits.single_point_min}
          max={limits.input}
          step={step}
          value={outermost.x}
          text={(v) => amount(axis, v)}
          onSet={(x) => onEdit({ kind: "set_reach", side, x })}
        />
        <button type="button" disabled={!poses} className={smallButton} onClick={onMeasure}>
          {t("webcam.response.measure")}
        </button>
      </div>
      <div className="flex flex-wrap items-center gap-x-4 gap-y-1">
        <label className="min-w-36 max-w-56 text-sm text-ink" htmlFor="webcam-response-game">
          {t(`webcam.response.game.${how}`)}
        </label>
        <Slider
          key={side}
          id="webcam-response-game"
          label={t(`webcam.response.game.${how}`)}
          min={step}
          max={limits.output}
          step={step}
          value={outermost.y}
          text={(v) => amount(axis, v)}
          onSet={(shown) => onEdit({ kind: "set_look", side, shown })}
        />
      </div>
      <div className="flex flex-wrap items-center gap-x-4 gap-y-2">
        <span className="min-w-36 max-w-56 text-sm text-ink">{t("webcam.response.this_side")}</span>
        <div className="flex flex-wrap gap-2">
          <button type="button" className={smallButton} onClick={() => clear({ kind: "even", side })}>
            {t("webcam.response.one_to_one")}
          </button>
          {turns(axis) &&
            LOOKS.map((look) => (
              <button key={look} type="button" className={smallButton} onClick={() => clear({ kind: "look_preset", side, look })}>
                {t("webcam.response.look", { degrees: look })}
              </button>
            ))}
        </div>
      </div>
      <div className="flex flex-wrap items-center gap-x-4 gap-y-2">
        <span className="min-w-36 max-w-56 text-sm text-ink">{t("webcam.response.fine")}</span>
        <div className="flex flex-wrap items-center gap-2">
          <button type="button" disabled={!shownSide.can_add} className={smallButton} onClick={() => void onEdit({ kind: "add_point", side })}>
            {t("webcam.response.add")}
          </button>
          <button
            type="button"
            disabled={!shownSide.can_remove}
            className={smallButton}
            onClick={() => void onEdit({ kind: "remove_point", side, index: chosen })}
          >
            {t("webcam.response.remove")}
          </button>
          <span className="tabular text-xs text-muted">{t("webcam.response.count", { count: shownSide.points })}</span>
        </div>
      </div>
    </>
  );
}

/** A head within this of the centre, in degrees or centimetres, is looking straight ahead. */
const CENTRE = 1;

/** Where the head is and what the game gets for it, or how to see that. */
function Live({ axis, poses, leftAlone }: { axis: Axis; poses: ResponsePoses | null; leftAlone: boolean }) {
  if (!poses) {
    return (
      <p className="text-sm text-muted">
        {leftAlone ? t("webcam.response.live.others", { label: t("webcam.response.others.label") }) : t("webcam.response.live.none")}
      </p>
    );
  }
  const [head, game] = [poses.head[axis], poses.sent[axis]];
  return (
    <dl className="grid max-w-md grid-cols-[auto_1fr] gap-x-4 gap-y-1 text-sm">
      <dt className="text-muted">{t("webcam.response.live.head")}</dt>
      <dd className="tabular text-ink">{amountAt(axis, head)}</dd>
      <dt className="text-muted">{t("webcam.response.live.game")}</dt>
      <dd className="tabular text-ink">{amountAt(axis, game)}</dd>
      <dd className="tabular col-span-2 text-muted">
        {Math.abs(head) <= CENTRE ? t("webcam.response.live.centre") : t(`webcam.response.live.gain.${turns(axis) ? "turn" : "move"}`, { gain: num(game / head, 1) })}
      </dd>
    </dl>
  );
}

const VIEW = { width: 560, height: 240 };
const PLOT = { left: 36, right: 548, top: 10, bottom: 216 };
const MIDDLE = (PLOT.left + PLOT.right) / 2;
const HALF = (PLOT.right - PLOT.left) / 2;
const TALL = PLOT.bottom - PLOT.top;
/** Half the least size a handle takes a press in, so a finger or a pen finds it. */
const HIT_RADIUS = 22;

/**
 * The curve with the centre in the middle and a direction out to each side: how far the head
 * went across, what is sent for it up, held to the top of the graph. The dashed line is what
 * goes out with no curve and a sensitivity of 1.
 */
function Graph({
  axis,
  view,
  side,
  chosen,
  poses,
  busy,
  label,
  onGrab,
  onDrag,
}: {
  axis: Axis;
  view: ResponseView;
  side: ResponseSide;
  chosen: number;
  poses: ResponsePoses | null;
  /** The webcam is starting or stopping, and nothing is changed meanwhile. */
  busy: boolean;
  label: string;
  onGrab: (side: ResponseSide, index: number) => void;
  /** Handle `index` of `side` dragged to `x` of head, sending `shown`. */
  onDrag: (side: ResponseSide, index: number, x: number, shown: number) => void;
}) {
  const svg = useRef<SVGSVGElement>(null);
  const held = useRef<{ side: ResponseSide; index: number } | null>(null);
  const { input, output } = view.limits;
  const order = sidesInOrder(axis);
  const way = (s: ResponseSide) => (s === order[0] ? -1 : 1);
  const across = (s: ResponseSide, head: number) => MIDDLE + way(s) * (Math.min(head, input) / input) * HALF;
  const up = (sent: number) => PLOT.bottom - (Math.min(Math.max(sent, 0), output) / output) * TALL;
  const sideOf = (v: number): ResponseSide => (v < 0 ? "neg" : "pos");
  // Every 15 degrees, or every 5 centimetres.
  const lines = turns(axis) ? 3 : 4;
  const ticks = Array.from({ length: lines }, (_, i) => (input * (i + 1)) / lines);
  const line = view.samples
    .map((p) => ({ px: across(sideOf(p.x), Math.abs(p.x)), py: up(p.y) }))
    .sort((a, b) => a.px - b.px)
    .map(({ px, py }) => [px.toFixed(1), py.toFixed(1)].join(" "))
    .join("L");
  const path = (...corners: [number, number][]) => corners.map((c) => c.join(" ")).join("L");
  const move = (e: PointerEvent<SVGElement>) => {
    const grabbed = held.current;
    if (!grabbed) return;
    const box = svg.current!.getBoundingClientRect();
    const px = ((e.clientX - box.left) / box.width) * VIEW.width;
    const py = ((e.clientY - box.top) / box.height) * VIEW.height;
    onDrag(grabbed.side, grabbed.index, ((way(grabbed.side) * (px - MIDDLE)) / HALF) * input, ((PLOT.bottom - py) / TALL) * output);
  };
  const drop = () => {
    held.current = null;
  };

  return (
    <div className="max-w-xl space-y-1">
      <svg ref={svg} role="img" aria-label={label} viewBox={`0 0 ${VIEW.width} ${VIEW.height}`} className="block w-full select-none rounded-lg border border-line bg-base">
        {[1, 2, 3, 4].map((i) => (
          <g key={i}>
            <line x1={PLOT.left} x2={PLOT.right} y1={up((output * i) / 4)} y2={up((output * i) / 4)} stroke={palette.line} strokeWidth={1} />
            <text x={PLOT.left - 6} y={up((output * i) / 4) + 4} textAnchor="end" fontSize={11} fill={palette.muted}>
              {num((output * i) / 4)}
            </text>
          </g>
        ))}
        {order.flatMap((s) =>
          ticks.map((head) => (
            <g key={`${s} ${head}`}>
              <line x1={across(s, head)} x2={across(s, head)} y1={PLOT.top} y2={PLOT.bottom} stroke={palette.line} strokeWidth={1} />
              <text x={across(s, head)} y={PLOT.bottom + 15} textAnchor="middle" fontSize={11} fill={palette.muted}>
                {num(head)}
              </text>
            </g>
          )),
        )}
        <line x1={MIDDLE} x2={MIDDLE} y1={PLOT.top} y2={PLOT.bottom} stroke={palette.idle} strokeWidth={1} />
        <line x1={PLOT.left} x2={PLOT.right} y1={PLOT.bottom} y2={PLOT.bottom} stroke={palette.idle} strokeWidth={1} />
        <text x={MIDDLE} y={PLOT.bottom + 15} textAnchor="middle" fontSize={11} fill={palette.muted}>
          {num(0)}
        </text>
        <path d={`M${path([PLOT.left, up(input)], [MIDDLE, PLOT.bottom], [PLOT.right, up(input)])}`} fill="none" stroke={palette.muted} strokeWidth={1} strokeDasharray="4 4" />
        <path d={["M", line, "L", path([PLOT.right, PLOT.bottom], [PLOT.left, PLOT.bottom]), "Z"].join("")} fill={palette.action} fillOpacity={0.12} />
        <path data-curve d={`M${line}`} fill="none" stroke={palette.action} strokeWidth={2} strokeLinejoin="round" />
        {poses && (
          <circle
            data-live
            cx={across(sideOf(poses.head[axis]), Math.abs(poses.head[axis]))}
            cy={up(Math.abs(poses.sent[axis]))}
            r={4}
            fill={palette.ink}
            stroke={palette.base}
            strokeWidth={1.5}
          />
        )}
        {order.flatMap((s) =>
          view[s].handles.map((p, index) => {
            const on = index === chosen && (view.linked || s === side);
            const [cx, cy] = [across(s, p.x), up(p.y)];
            return (
              <g
                key={`${s} ${index}`}
                data-handle={`${s} ${index}`}
                data-chosen={on || undefined}
                className="cursor-grab touch-none"
                onPointerDown={(e) => {
                  if (busy) return;
                  e.currentTarget.setPointerCapture(e.pointerId);
                  held.current = { side: s, index };
                  onGrab(s, index);
                }}
                onPointerMove={move}
                onPointerUp={drop}
                onPointerCancel={drop}
              >
                <circle cx={cx} cy={cy} r={HIT_RADIUS} fill="transparent" />
                {on && <circle cx={cx} cy={cy} r={11} fill={palette.action} fillOpacity={0.25} />}
                <circle cx={cx} cy={cy} r={6} fill={on ? palette.action : palette.panel} stroke={palette.action} strokeWidth={2} />
              </g>
            );
          }),
        )}
      </svg>
      <div className="flex justify-between px-1 text-xs text-muted">
        {order.map((s) => (
          <span key={s}>{t(`webcam.response.side.${SIDES[axis][s]}`)}</span>
        ))}
      </div>
    </div>
  );
}

const GAUGE = { width: 400, height: 28, left: 8, right: 392, middle: 200, y: 14 };

/**
 * The player moves their head as far as is comfortable each way, and the furthest it reached
 * becomes how far out the curve goes: the same both ways, or each way its own.
 */
function MeasureDialog({
  axis,
  limits,
  head,
  onUse,
  onClose,
}: {
  axis: Axis;
  limits: ResponseView["limits"];
  /** The head on this axis, or null while none is tracked. */
  head: number | null;
  onUse: (kind: "measure_both" | "measure_each", reached: Record<ResponseSide, number>) => void;
  onClose: () => void;
}) {
  const [far, setFar] = useState<Record<ResponseSide, number>>({ neg: 0, pos: 0 });
  const dialog = useRef<HTMLDivElement>(null);
  const first = useRef<HTMLButtonElement>(null);
  useDialogFocus(dialog, first, null, onClose);
  useEffect(() => {
    if (head === null) return;
    const [s, a] = [head < 0 ? "neg" : "pos", Math.min(Math.abs(head), limits.input)] as const;
    setFar((f) => (a > f[s] ? { ...f, [s]: a } : f));
  }, [head, limits.input]);

  const order = sidesInOrder(axis);
  // As the buttons say it: whole degrees, or centimetres to a tenth.
  const reach = (s: ResponseSide) => (turns(axis) ? Math.round(far[s]) : Math.round(far[s] * 10) / 10);
  const reached = { neg: reach("neg"), pos: reach("pos") };
  const ready = reached.neg >= limits.measure_min && reached.pos >= limits.measure_min;
  const across = (s: ResponseSide, a: number) => GAUGE.middle + (s === order[0] ? -1 : 1) * (Math.min(a, limits.input) / limits.input) * (GAUGE.right - GAUGE.middle);

  return createPortal(
    <div className="fixed inset-0 z-50 flex items-center justify-center bg-black/60 p-6">
      <div
        ref={dialog}
        tabIndex={-1}
        role="dialog"
        aria-modal="true"
        aria-labelledby="webcam-response-measure-title"
        aria-describedby="webcam-response-measure-body"
        className="scroll-quiet max-h-full w-full max-w-lg space-y-4 overflow-y-auto rounded-2xl border border-line bg-panel p-5 shadow-2xl outline-none"
      >
        <h2 id="webcam-response-measure-title" className="font-display text-lg font-semibold text-ink">
          {t(`webcam.response.measure.title.${axis}`)}
        </h2>
        <p id="webcam-response-measure-body" className="text-sm text-ink">
          {t("webcam.response.measure.body")}
        </p>
        <svg viewBox={`0 0 ${GAUGE.width} ${GAUGE.height}`} className="block w-full" aria-hidden>
          <line x1={GAUGE.left} x2={GAUGE.right} y1={GAUGE.y} y2={GAUGE.y} stroke={palette.line} strokeWidth={4} strokeLinecap="round" />
          <line x1={across(order[0], far[order[0]])} x2={across(order[1], far[order[1]])} y1={GAUGE.y} y2={GAUGE.y} stroke={palette.action} strokeWidth={4} strokeLinecap="round" />
          <line x1={GAUGE.middle} x2={GAUGE.middle} y1={GAUGE.y - 8} y2={GAUGE.y + 8} stroke={palette.idle} strokeWidth={1} />
          {head !== null && <circle cx={across(head < 0 ? "neg" : "pos", Math.abs(head))} cy={GAUGE.y} r={6} fill={palette.ink} stroke={palette.base} strokeWidth={1.5} />}
        </svg>
        <dl className="grid grid-cols-[auto_1fr] gap-x-4 gap-y-1 text-sm">
          {order.map((s) => (
            <div key={s} className="contents">
              <dt className="text-muted">{t(`webcam.response.side.${SIDES[axis][s]}`)}</dt>
              <dd className="tabular text-ink">{amount(axis, reached[s])}</dd>
            </div>
          ))}
          <dt className="text-muted">{t("webcam.response.measure.now")}</dt>
          <dd className="tabular text-ink">{head === null ? t("webcam.response.live.none") : amountAt(axis, head)}</dd>
        </dl>
        <div className="flex flex-wrap justify-end gap-2">
          <button ref={first} type="button" className={secondaryButton} onClick={onClose}>
            {t("webcam.response.measure.cancel")}
          </button>
          <button type="button" className={secondaryButton} onClick={() => setFar({ neg: 0, pos: 0 })}>
            {t("webcam.response.measure.again")}
          </button>
          <button type="button" disabled={!ready} className={secondaryButton} onClick={() => onUse("measure_each", reached)}>
            {t("webcam.response.measure.use_each", {
              first: t(`webcam.response.at.${SIDES[axis][order[0]]}`, { amount: amount(axis, reached[order[0]]) }),
              second: t(`webcam.response.at.${SIDES[axis][order[1]]}`, { amount: amount(axis, reached[order[1]]) }),
            })}
          </button>
          <button type="button" disabled={!ready} className={primaryButton} onClick={() => onUse("measure_both", reached)}>
            {t("webcam.response.measure.use_both", { amount: amount(axis, Math.min(reached.neg, reached.pos)) })}
          </button>
        </div>
      </div>
    </div>,
    document.body,
  );
}
