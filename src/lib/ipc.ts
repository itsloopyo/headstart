// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

import { getVersion } from "@tauri-apps/api/app";
import { listen } from "@tauri-apps/api/event";
import { convertFileSrc, invoke } from "@tauri-apps/api/core";
import { problemOf, toldText, type Msg, type Told } from "./i18n";

/** What finds a game's box art: its Steam app id, else its Microsoft Store package name, else
 * `gamesdb:<id>`, its id in GOG's games database. */
export type ArtId = number | string;

const GAMESDB = "gamesdb:";

/** A game's box art, as Headstart's `boxart` scheme serves it from disk. `version` changes the
 * address, and so loads the art again, after a download may have replaced it; the scheme reads
 * only the path. */
export const boxArtUrl = (id: ArtId, version: number) => {
  const path = typeof id === "number" ? String(id) : id.startsWith(GAMESDB) ? `gamesdb-${id.slice(GAMESDB.length)}` : `microsoft-${id}`;
  return `${convertFileSrc(path, "boxart")}?v=${version}`;
};

export interface Pose {
  x: number;
  y: number;
  z: number;
  yaw: number;
  pitch: number;
  roll: number;
}

export interface ReceiverState {
  port: number;
  pose: Pose | null;
  packets: number;
  live: boolean;
  /** Recenters the tracker announced in Headcam's trailer. */
  recenters: number;
  /** Datagrams too short to be an OpenTrack packet, dropped. */
  short_datagrams: number;
  source: string | null;
  forward_ports: number[];
}

/** A UDP port Headstart could not open: who holds it, what to do, and the OS text. */
export interface PortError {
  port: number;
  kind: "in_use" | "refused" | "other";
  owner: { pid: number; exe: string | null } | null;
  /** Who holds it: the program `owner` names, one Windows won't name, Headstart, or Windows did not say. */
  who: "program" | "unnamed" | "headstart" | "unknown";
  advice: "close_or_change" | "pick_another" | "none";
  detail: string;
}

export interface TrackerView {
  port: number;
  error: PortError | null;
  stopped: boolean;
  /** Auto head tracking holds the port only because the Tracker page is in front. */
  for_page: boolean;
  idle: boolean;
  state: ReceiverState | null;
  players: PlayerView[];
  /** Why the tracker smoothing did not reach a game's file. */
  smoothing_error: Told | null;
}

interface PlayerView {
  player: number;
  port: number;
  live: boolean;
  short_datagrams: number;
  error: PortError | null;
}

interface EngineMatch {
  engine: string;
  confidence: "none" | "low" | "medium" | "high";
  evidence: string[];
}

/**
 * Whether a profile names the game: one does, none does (it is untested and runs on
 * the engine's defaults), or Headstart cannot tell yet.
 */
type Profiled =
  /** `manual_anticheat`: "PunkBuster" when the profile names it. Auto head tracking leaves the game
   * alone, and turning it on, by hand or with Play, asks the player to accept a warning first.
   * `prerelease`: what is still wrong with a pre-release profile. */
  | { state: "named"; game: string; manual_anticheat?: string | null; prerelease?: string | null }
  | { state: "untested" }
  | { state: "pending"; reason: Told };

interface EngineInfo {
  engine: string;
  label: string;
  supported: boolean;
  backend: string;
  /** Null when no backend claims the game. */
  profile: Profiled | null;
  /** The game's key, where it loads HeadStart's plugin itself, which Play puts in it once the player has set it up. */
  plugin?: string | null;
  /** 3D works in the game: its backend draws it, and its profile does not turn it off. */
  stereo: boolean;
  /** A catalog package is the game's head tracking. Whether that draws for a VR headset shows in its `vr` feature. */
  packaged?: boolean;
}

/** HeadStart's plugin in a game that loads it itself. */
export interface PluginState {
  set_up: boolean;
  /** The plugin is where the game, TruckersMP's included, would load it. */
  in_game: boolean;
  /** How many of the player's game profiles Play adds HeadStart's controls to. */
  profiles: number;
  /** The controls files HeadStart cannot add itself to. */
  skipped: string[];
}

export interface GameRow {
  pid: number;
  name: string;
  title: string;
  exe_path: string | null;
  engine: EngineMatch | null;
  info: EngineInfo | null;
  probe_error: Told | null;
  backend_loaded: boolean;
  auto_note: Told | null;
  installed_mod: string | null;
  /** Why this build of Headstart leaves the game alone: a pre-release game, which only a
   * development build turns on. */
  parked: Told | null;
  java_main: string | null;
  /** The product name in the executable's version resource. */
  product_name: string | null;
  /** What sits in the executable's folder, for a profile's `[game] files` to tell builds apart by;
   * sent only for an untested game, empty for any other. */
  files: string[];
  /** The Steam app id and the file it was read from: the install folder's app manifest or a steam_appid.txt. */
  steam: { id: number; from: string } | null;
  /** The id of the catalog package that is the game's head tracking. It keeps its own settings. */
  package: string | null;
}

export type Phase =
  | { state: "discovering" }
  | { state: "running" }
  | { state: "stopped"; reason: string }
  | { state: "fatal"; reason: string };

/** Why the backend draws the game's own view, sorted from its English reason; "other" is shown as that. */
export type WhyKind =
  | "dead"
  | "paused"
  | "menu"
  | "loading"
  | "cutscene"
  | "dialogue"
  | "multiplayer"
  | "not_playing"
  | "camera"
  | "no_player"
  | "control"
  | "screen"
  | "photo"
  | "vehicle"
  | "toggled_off"
  | "tracker"
  | "anticheat"
  | "others_server"
  | "hdr"
  | "inside"
  | "inside_flat"
  | "other";

/** `reason` is the backend's log, in English. */
export type View = { state: "applied" } | { state: "clean"; reason: string; why: WhyKind };

export interface Feature {
  name: string;
  /** Null when the feature is on; why not when it is off. */
  off: string | null;
  /** What `off` comes down to, where the page says it in the player's language. */
  why: WhyKind | null;
  /** What the game draws with, where 3D is off because it does not go with that. */
  renderer: string | null;
  /** Off because something the game's profile counts on was not found or stopped working. */
  failed: boolean;
}

interface BackendStatus {
  phase: Phase;
  view: View | null;
  last_line: string | null;
  features: Feature[];
}

export interface GameStatus {
  loaded: boolean;
  status: BackendStatus | null;
  log: string;
  /** Play starts this game with what 3D and VR work with. Only said of one that draws with something else. */
  play_picks_renderer: boolean;
  /** Why HeadStart leaves a game alone whose anti-cheat does not let it be read. */
  closed: Told | null;
}

/** What a problem report for a game needs from disk. */
export interface ReportFiles {
  version: string;
  exe: string;
  dll: string;
  /** When the loaded backend DLL was written, in milliseconds since 1970. */
  dll_written_ms: number;
  profile: string | null;
  options_path: string;
  /** Null when the game's options file does not exist yet. */
  options: string | null;
  log: string;
  /** Null when the backend has written no log for this game. */
  log_tail: string[] | null;
}

interface MouseLookTuning {
  counts_per_degree: number;
  invert_yaw: boolean;
  invert_pitch: boolean;
  pause_on_cursor: boolean;
}

export interface MouseLookView {
  pid: number;
  tuning: MouseLookTuning;
  held: Told | null;
  ended: Told | null;
}

interface MouseLookValues {
  tuning: MouseLookTuning;
  /** Which of the tuning's values the player set; the others are defaults. */
  set: Record<keyof MouseLookTuning, boolean>;
}

/** A game's mouse look tuning, with the executable name its settings are kept under. */
export interface MouseLookSettings extends MouseLookValues {
  exe: string;
}

/** The filter that smooths a moving head after Headlock. */
export type MoveFilter = "one_euro" | "accela" | "off";

export type SmoothingEngine = "off" | "accela" | "one_euro" | "steady" | "headlock";

export type Axis = "yaw" | "pitch" | "roll" | "x" | "y" | "z";

/** A point of a response curve: `x` of head, and `y` for it. Degrees for yaw, pitch and roll,
 * centimetres for x, y and z. */
export interface CurvePoint {
  x: number;
  y: number;
}

/** One axis's response as the settings hold it. The curve is headshot-runtime's, and only it
 * reads or changes one: the page draws a `ResponseView` and sends a `ResponseEdit`. */
export interface AxisResponse {
  /** What the curve gives is multiplied by this. */
  sensitivity: number;
  sensitivity_set: boolean;
  curve: { linked: boolean; pos: CurvePoint[]; neg: CurvePoint[] };
}

/** A direction of an axis: `neg` is the side of its values below zero. */
export type ResponseSide = "neg" | "pos";

/** One direction of an axis, as the Tracking response card shows it. */
export interface ResponseSideView {
  /** The side has no points: what goes out is what came in, and `handles` is the one handle drawn on the straight line. */
  even: boolean;
  /** `x` of head, `y` what is sent for it at the axis's sensitivity. */
  handles: CurvePoint[];
  points: number;
  can_add: boolean;
  can_remove: boolean;
}

/** What the Tracking response card draws for one axis. */
export interface ResponseView {
  sensitivity: number;
  sensitivity_set: boolean;
  /** Both directions use one side. */
  linked: boolean;
  limits: {
    /** How far the graph goes each way, of head, and how high, of what is sent. */
    input: number;
    output: number;
    /** The least "How far you turn your head" goes to for a side with one point. */
    single_point_min: number;
    /** How far the head goes each way before a measurement can be used. */
    measure_min: number;
  };
  neg: ResponseSideView;
  pos: ResponseSideView;
  /** The curve from `-limits.input` to `limits.input` of head: `y` is the size of what is sent, held to `limits.output`. */
  samples: CurvePoint[];
  /** headshot-runtime's presets by id, in its order, and the one the six axes' curves are, or null for curves of the player's own. */
  presets: string[];
  preset: string | null;
  /** This axis has a curve, or a sensitivity other than 1. */
  can_reset_axis: boolean;
  /** Some axis has. */
  can_reset_all: boolean;
}

/** One edit to an axis's curve, or to the whole response. What is sent (`shown_y`, `shown`, `look`) is as the player sees it, at the axis's sensitivity. */
export type ResponseEdit =
  | { kind: "move_point"; side: ResponseSide; index: number; x: number; shown_y: number }
  | { kind: "set_reach"; side: ResponseSide; x: number }
  | { kind: "set_look"; side: ResponseSide; shown: number }
  | { kind: "set_linked"; linked: boolean }
  | { kind: "even"; side: ResponseSide }
  | { kind: "look_preset"; side: ResponseSide; look: number }
  | { kind: "add_point"; side: ResponseSide }
  | { kind: "remove_point"; side: ResponseSide; index: number }
  | { kind: "measure_both"; neg: number; pos: number }
  | { kind: "measure_each"; neg: number; pos: number }
  /** The curves of all six axes become the preset's. The sensitivities stay. */
  | { kind: "apply_preset"; preset: string }
  /** The axis has no curve and a sensitivity of 1 again. */
  | { kind: "reset_axis" }
  | { kind: "reset_all" };

export interface ResponseEdited {
  settings: SettingsView;
  response: ResponseView;
  /** The point to select, after an edit that names one. */
  select: number | null;
}

/** Player 1's head as tracked, and what the games get for it: a running webcam's last frame, or else the last pose of another tracker the response shaped. */
export interface ResponsePoses {
  head: Record<Axis, number>;
  sent: Record<Axis, number>;
}

export interface WebcamSettings {
  camera: string | null;
  /** The field of view the player set, or else the chosen camera's listed one, or else headshot's default. A running session may have measured another (its `fov_deg`). */
  fov_deg: number;
  /** The chosen camera's listed field of view, if it is one Headstart knows. */
  fov_listed: { product: string; fov_deg: number } | null;
  smoothing: number;
  /** How firmly Headlock holds an axis the head is not moving while it moves another, 0 not at all to 1 most. */
  moves: number;
  move_filter: MoveFilter;
  move_amount: number;
  engine: SmoothingEngine;
  /** The runtime's name for its Headlock filter. */
  headlock_label: string;
  /** Whether the window asks the player to pick a webcam when several are plugged in and none was chosen, or the chosen one is not plugged in. */
  ask_camera: boolean;
  /** Whether the webcam starts by itself while a game Headstart turned on runs (Auto webcam). */
  auto_start: boolean;
  /** A port on this PC the webcam's poses go to instead of Headstart's tracker port, or null. */
  send_port: number | null;
  /** Whether the camera's tilt is measured as the webcam starts and at each recenter, and the centre levelled by it. */
  camera_tilt: boolean;
  /** Whether other apps can pick the running webcam's picture as HeadStart Camera. */
  share: boolean;
  /** How far each axis of the webcam's pose goes for how far the head went. */
  response: Record<Axis, AxisResponse>;
  set: { fov_deg: boolean; smoothing: boolean; moves: boolean; move_filter: boolean; move_amount: boolean; engine: boolean; ask_camera: boolean };
}

/** Accela for trackers other than the webcam, which each game's backend runs. */
export interface TrackerSmoothing {
  /** Players whose tracker is smoothed, in order. */
  players: number[];
  amount: number;
  set: { players: boolean; amount: boolean };
}

/** Where Headstart's own update stands. */
export type UpdatePhase =
  | { state: "not_installed" }
  | { state: "unchecked" }
  | { state: "up_to_date" }
  | { state: "unreadable"; why: Told }
  | { state: "available"; version: string }
  | { state: "downloading"; version: string; done: number; total: number }
  | { state: "ready"; version: string }
  | { state: "waiting"; version: string; game: string }
  | { state: "installing"; version: string }
  | { state: "download_failed"; version: string; why: Told }
  | { state: "install_failed"; version: string; why: Told };

/** Where the profiles and engines Headstart downloads for its version stand. */
export type ContentPhase =
  | { state: "settled" }
  | { state: "available" }
  | { state: "downloading"; done: number; total: number }
  | { state: "download_failed"; why: Told }
  | { state: "unusable"; why: Told }
  | { state: "dropped"; why: Told };

export interface UpdateView {
  /** The version of the Headstart running. */
  running: string;
  phase: UpdatePhase;
  content: ContentPhase;
  /** Installing an update asks for the player's password, as the Linux .deb and .rpm do. */
  asks_password: boolean;
  /** Something that went wrong beside the phase, such as an install that did not finish. */
  problem: Told | null;
}

export interface NewGamesView {
  /** The names of the new games the Games page has not shown yet, until the player dismisses them. */
  unshown: string[];
  /** The day (YYYY-MM-DD) Headstart first listed each released game, by name. Empty until it has
   * recorded them. */
  first_listed: Record<string, string>;
}

/** Headstart's settings, every value with its default filled in. */
export interface SettingsView {
  /** The language the window is shown in. */
  language: string;
  /** The player picked it, rather than Headstart following the system. */
  language_set: boolean;
  system_language: string;
  auto_mode: boolean;
  /** The recenter key as the in-game keys' list syntax, empty for no key. */
  recenter_key: string;
  recenter_key_set: boolean;
  /** The Games page lists every game together rather than grouped by installed and not. */
  one_game_list: boolean;
  /** The Games page lists the games Headstart listed most recently first, rather than by name. */
  newest_first: boolean;
  /** The games the Games page lists before the others, by "<backend>/<game name>". */
  favourite_games: string[];
  /** The games whose message in front of the game, when Auto head tracking leaves them alone, the
   * player turned off, by "<backend>/<game name>". */
  quiet_games: string[];
  /** The window's close button keeps Headstart running in the tray rather than quitting it. */
  close_to_tray: boolean;
  /** Headstart downloads its own newer version and installs it at its next start. */
  update_automatically: boolean;
  test_updates: boolean;
  /** Every page warns that Windows Firewall may block a tracker. The Tracker page always does. */
  firewall_warning: boolean;
  tracker_port: number;
  tracker_port_set: boolean;
  tracker_smoothing: TrackerSmoothing;
  /** The webcam's response shapes player 1's other trackers too. */
  tracker_response: boolean;
  webcam: WebcamSettings;
  /** The games whose old standalone mod the player keeps beside Headstart, by "<backend>/<game name>". */
  kept_old_mods: string[];
  box_art: BoxArtSettings;
  stereo: StereoSettings;
  vr: VrSettings;
  /** settings.toml's path. */
  path: string;
}

/** How the two eyes' pictures are drawn for a 3D display. */
export type StereoOutput = "half-side-by-side" | "full-side-by-side" | "top-bottom" | "row-interleaved" | "red-cyan";

/** Games drawn in 3D, for every game Headstart is in at once. */
export interface StereoSettings {
  enabled: boolean;
  output: StereoOutput;
  /** How far apart the eyes' pictures of the far distance are, in percent of the picture's width. */
  depth: number;
  /** How much stands out in front of the screen, 1 as the game's own distances have it. */
  pop_out: number;
  /** Where the HUD sits, in percent of the picture's width: below 0 in front of the screen, above 0 behind it. */
  hud_depth: number;
  swap_eyes: boolean;
  set: { output: boolean; depth: boolean; pop_out: boolean; hud_depth: boolean };
  /** Why games do not have these settings, or whether VR is on, or null once they do. */
  unwritten: string | null;
}

/** With the player inside the game, through OpenXR, or with the game on a screen, through SteamVR. */
export type VrMode = "inside" | "screen";

/** Games shown in a VR headset, for every game Headstart is in at once. */
export interface VrSettings {
  enabled: boolean;
  mode: VrMode;
  /** A headset showing a game on a screen is player one's head tracker. */
  headset_tracking: boolean;
  /** The key that jumps between VR and flat in a game, as the in-game keys' list syntax, empty for
   * no key. It does nothing until VR has been turned on once. */
  key: string;
  /** How large each eye's picture is inside a game, in percent of the width and height the headset asks for. */
  resolution: number;
  /** HeadStart picks the size in place of `resolution`. */
  automatic_resolution: boolean;
  /** How many degrees to either side of straight ahead the aim goes inside a game before the view turns. */
  turn_at: number;
  /** How many centimetres above the game's camera the player looks from, in games they are on foot in. */
  height: number;
  set: { mode: boolean; key: boolean; resolution: boolean; turn_at: boolean; height: boolean };
}

/** What the VR headset shows (src-tauri/src/headset.rs). */
export type HeadsetView =
  /** `other_version`: the game has another version of HeadStart loaded, whose picture this one cannot read. `not_answering`: SteamVR does not answer. */
  | { kind: "off" | "not_installed" | "not_running" | "waiting" | "untracked" | "other_version" | "not_answering" }
  /** OpenXR alone. `unseen`: the runtime wants no pictures and says nothing of it. `closed`: the player closed HeadStart in the headset's own menu. */
  | { kind: "looking" | "no_runtime" | "no_headset" | "resting" | "unseen" | "closed" | "runtime_not_answering" }
  /** The player is inside the game, or its flat picture is on a screen in front of them. `no_picture`: it has none, and the headset says so. */
  | { kind: "inside" | "on_screen" | "no_picture"; pid: number }
  /** `other_tracker`: the headset is followed, and another tracker sends the head in its place. */
  | { kind: "showing"; pid: number; other_tracker: boolean }
  /** `reason` is English: SteamVR's own words, the OpenXR runtime's, Windows' or HeadStart's. After `lost` the headset is looked for again. */
  | { kind: "failed" | "lost"; reason: string };

interface BoxArtSettings {
  /** Whether the Games page offers to download missing box art. */
  ask: boolean;
  ask_set: boolean;
  /** The Steam app ids already offered, in order. */
  offered: number[];
}

export type SettingsProblem =
  | { kind: "unreadable"; path: string; message: Told }
  | { kind: "newer"; path: string; version: number };

export type SettingsState =
  | { state: "ready"; view: SettingsView }
  | { state: "unreadable"; problem: SettingsProblem; message: Told; language: string };

export type MouseLookKey = keyof MouseLookTuning;

export type Setting =
  | { key: "auto_mode"; value: boolean }
  | { key: "language"; value: string }
  | { key: "recenter_key"; value: string }
  | { key: "one_game_list"; value: boolean }
  | { key: "newest_first"; value: boolean }
  | { key: "favourite_game"; value: string }
  | { key: "quiet_game"; value: string }
  | { key: "close_to_tray"; value: boolean }
  | { key: "update_automatically"; value: boolean }
  | { key: "test_updates"; value: boolean }
  | { key: "firewall_warning"; value: boolean }
  | { key: "tracker_port"; value: number }
  | { key: "tracker_smoothing_player"; value: { player: number; on: boolean } }
  | { key: "tracker_smoothing_amount"; value: number }
  | { key: "tracker_response"; value: boolean }
  | { key: "webcam_camera"; value: string }
  | { key: "webcam_fov"; value: number }
  | { key: "webcam_smoothing_engine"; value: SmoothingEngine }
  | { key: "webcam_smoothing_amount"; value: number }
  | { key: "webcam_smoothing_moves"; value: number }
  | { key: "webcam_smoothing_move_filter"; value: MoveFilter }
  | { key: "webcam_smoothing_move_amount"; value: number }
  | { key: "webcam_ask_camera"; value: boolean }
  | { key: "webcam_auto_start"; value: boolean }
  | { key: "webcam_send_port"; value: number }
  | { key: "webcam_camera_tilt"; value: boolean }
  | { key: "webcam_share"; value: boolean }
  | { key: "webcam_response_sensitivity"; value: { axis: Axis; value: number } }
  | { key: "keep_old_mod"; value: string }
  | { key: "box_art_ask"; value: boolean }
  | { key: "box_art_offered"; value: ArtId[] }
  | { key: "stereo_enabled" | "stereo_swap_eyes" | "vr_enabled" | "vr_headset_tracking" | "vr_automatic_resolution"; value: boolean }
  | { key: "vr_mode"; value: VrMode }
  | { key: "vr_resolution" | "vr_turn_at" | "vr_height"; value: number }
  | { key: "vr_key"; value: string }
  | { key: "stereo_output"; value: StereoOutput }
  | { key: "stereo_depth" | "stereo_pop_out" | "stereo_hud_depth"; value: number }
  | {
      key: "mouse_look";
      value: {
        exe: string;
        field:
          | { key: "counts_per_degree"; value: number }
          | { key: "invert_yaw" | "invert_pitch" | "pause_on_cursor"; value: boolean };
      };
    };

export type SettingKey =
  | { key: "language" }
  | { key: "recenter_key" }
  | { key: "one_game_list" }
  | { key: "newest_first" }
  | { key: "favourite_game"; game: string }
  | { key: "quiet_game"; game: string }
  | { key: "close_to_tray" }
  | { key: "update_automatically" }
  | { key: "test_updates" }
  | { key: "firewall_warning" }
  | { key: "tracker_port" }
  | { key: "tracker_smoothing_players" }
  | { key: "tracker_smoothing_amount" }
  | { key: "webcam_fov" }
  | { key: "webcam_smoothing_engine" }
  | { key: "webcam_smoothing_amount" }
  | { key: "webcam_smoothing_moves" }
  | { key: "webcam_smoothing_move_filter" }
  | { key: "webcam_smoothing_move_amount" }
  | { key: "webcam_ask_camera" }
  | { key: "webcam_auto_start" }
  | { key: "webcam_send_port" }
  | { key: "webcam_camera_tilt" }
  | { key: "webcam_share" }
  | { key: "webcam_response_sensitivity"; axis: Axis }
  | { key: "mouse_look"; exe: string; field: MouseLookKey }
  | { key: "keep_old_mod"; game: string }
  | { key: "box_art_ask" }
  | { key: "box_art_offered" }
  | { key: "stereo_enabled" | "stereo_output" | "stereo_depth" | "stereo_pop_out" | "stereo_hud_depth" | "stereo_swap_eyes" }
  | { key: "vr_mode" | "vr_key" | "vr_headset_tracking" | "vr_resolution" | "vr_automatic_resolution" | "vr_turn_at" | "vr_height" };

/** One change to one setting. Reset removes it from the file, so it takes its default. */
export type SettingsEdit = { kind: "set"; setting: Setting } | { kind: "reset"; key: SettingKey };

/** Why a settings change was not made. */
export interface SettingsFailure {
  /** settings.toml was edited by hand since Headstart read it. */
  changed_outside: boolean;
  message: Told;
}

export interface CameraInfo {
  id: string;
  name: string;
}

export interface Rect {
  left: number;
  top: number;
  right: number;
  bottom: number;
}

interface WebcamTrackerStatus {
  tracking: boolean;
  frame_width: number;
  frame_height: number;
  roi: Rect | null;
  localizer: Rect | null;
  localizer_score: number;
  head: [number, number] | null;
  rate_hz: number;
  pace_hz: number;
  pose_ms: number;
  localizer_ms: number;
  latency_p50_ms: number;
  latency_p95_ms: number;
}

export interface WebcamSession {
  running: boolean;
  camera: string | null;
  format: { width: number; height: number; fps: number } | null;
  exposure:
    | { state: "manual"; shutter_ms: number; gain: number }
    | { state: "auto"; reason: Told; frame_rate_held: boolean }
    | null;
  focus: { state: "not_auto" } | { state: "auto" } | { state: "locked"; at: number } | null;
  tracker: WebcamTrackerStatus | null;
  sender: { target: string; local: string; pose_rate_hz: number; send_failures: number; last_error: string | null } | null;
  /** The session has a centre, kept from an earlier session, taken once the head held still, or at a press of the recenter key. */
  centred: boolean;
  last_recenter: { at_ms: number } | null;
  /** When the last press that found no tracked frame in time was made, ms since the session started. */
  recenter_missed: number | null;
  no_picture_s: number | null;
  /** The camera's diagonal field of view the session runs at, and whether it was measured from the picture. */
  fov_deg: number;
  fov_measured: boolean;
  /** The camera's tilt, while the setting is on. Degrees; pitch is positive for a camera looking up. */
  camera_tilt:
    | { state: "measuring" }
    | { state: "measured"; roll_deg: number; pitch_deg: number; fov_deg: number }
    | { state: "failed"; reason: Told }
    | null;
  error: Told | null;
}

/** What other apps can see of HeadStart Camera. `waiting` is on with no webcam running. */
export type SharedCamera =
  | { state: "off" | "waiting" | "starting" | "ready" | "viewing" }
  | { state: "failed"; reason: Told };

/** What Windows Firewall does to a tracker on another device. `closed` is what allowThroughFirewall puts right. */
export type FirewallState = { state: "open" } | { state: "closed" | "all_blocked" | "managed" } | { state: "rule"; name: string };

export interface WebcamView {
  settings: WebcamSettings;
  session: WebcamSession | null;
  /** What Auto webcam last did with the webcam, or why the webcam stopped for another tracker. */
  auto: Told | null;
  /** A session runs and its poses go into Headstart's tracker port, not another app's. */
  feeds_headstart: boolean;
  /** The id of the camera a running session is on. */
  camera: string | null;
  share: SharedCamera;
}

/** The Start with Windows switch, as the registry has it. */
export interface StartupView {
  on: boolean;
  /** Another executable the Run value starts, such as an old install. */
  other: string | null;
}

/** A start that did not start, or that Play could not turn head tracking on in (play.rs). `key`
 * is "<backend>/<game name>". */
interface PlayFailed {
  key: string;
  name: string;
  message: Told;
}

/** What came of Play (play.rs View). */
export interface PlayView {
  /** The games Play started that are still on their way, by key. */
  starting: string[];
  failed: PlayFailed[];
}

/** What Headstart's window in front of a game says (src-tauri/src/alert.rs). */
export type AlertSaid =
  /** The warning before a load into a game that may ban players online, a paragraph each. */
  | { kind: "online"; paragraphs: Msg[] }
  /** Auto head tracking left a game with `anticheat` (PunkBuster) alone; Turn on loads into `pid`. */
  | { kind: "manual"; pid: number; anticheat: string }
  /** Auto head tracking left alone a game it turns on only when Headstart's Play started it. */
  | { kind: "only_play" }
  /** The game `key` loads HeadStart's plugin itself, and the player has not set it up. */
  | { kind: "set_up"; key: string }
  /** A game that is set up was started without the plugin; Restart closes it and starts it as Play does. */
  | { kind: "restart" }
  /** The game runs its own Linux build, which Headstart cannot load into (src-tauri/src/linux_build.rs). */
  | { kind: "linux_build" };

export interface AlertShown {
  id: number;
  game: string;
  said: AlertSaid;
  /** The player may turn this message off for the game. */
  quiet: boolean;
  /** Windows kept the game in front, so Headstart minimised it until the player answers. */
  minimised: boolean;
}

export interface AlertView {
  language: string;
  shown: AlertShown | null;
}

export const ipc = {
  /** The version of the Headstart running. */
  version: () => getVersion(),
  listGames: () => invoke<GameRow[]>("list_games"),
  /** `acceptedWarning`: the player accepted the warning for a game with PunkBuster, for this load. */
  enableGame: (pid: number, tryUntested: boolean, acceptedWarning = false) =>
    invoke<{ pid: number; relay_port: number | null; log: string | null; waiting: Told | null }>("enable_game", { pid, tryUntested, acceptedWarning }),
  /** Lets the Flatpak app a game runs in see HeadStart's folders. It holds from the app's next start. */
  allowFlatpak: (pid: number) => invoke<void>("allow_flatpak", { pid }),
  /** Null once the game has ended: the games list drops it a moment later. */
  gameStatus: (pid: number) => invoke<GameStatus | null>("game_status", { pid }),
  reportFiles: (pid: number) => invoke<ReportFiles>("report_files", { pid }),
  /** The text with the player's home folder shown as %USERPROFILE%, for text that is copied to be pasted elsewhere. */
  shownText: (text: string) => invoke<string>("shown_text", { text }),
  mouseLookTuning: (pid: number) => invoke<MouseLookSettings>("mouse_look_tuning", { pid }),
  startMouseLook: (pid: number) => invoke<MouseLookView>("start_mouse_look", { pid }),
  stopMouseLook: () => invoke<void>("stop_mouse_look"),
  mouseLookState: () => invoke<MouseLookView | null>("mouse_look_state"),
  supportedGames: () => invoke<CatalogBackend[]>("supported_games"),
  packageState: () => invoke<PackagesView>("package_state"),
  /** Downloads a package, or with `dev` its dev build, which only a development build of Headstart does. */
  downloadPackage: (id: string, dev: boolean) => invoke<void>("download_package", { id, dev }),
  /** Has a package take its pre-releases too, or only its releases, and brings in the version that then is the one to load. */
  followPrereleases: (id: string, on: boolean) => invoke<void>("follow_prereleases", { id, on }),
  /** Deletes what was downloaded of a package, or with `dev` of its dev build. Play downloads it again. */
  deletePackage: (id: string, dev: boolean) => invoke<void>("delete_package", { id, dev }),
  /** Deletes every downloaded package. */
  deletePackages: () => invoke<void>("delete_packages"),
  /** The bytes the downloaded packages take on this PC. */
  packagesSize: () => invoke<number>("packages_size"),
  /** Where Headstart's own update stands. */
  updateState: () => invoke<UpdateView>("update_state"),
  checkForUpdate: () => invoke<UpdateView>("check_for_update"),
  /** Downloads the version on offer: Download, and Try again after a failure. */
  downloadUpdate: () => invoke<UpdateView>("download_update"),
  /** Installs the downloaded version and restarts Headstart. It answers only when the update did not go in. */
  installUpdate: () => invoke<UpdateView>("install_update"),
  /** Downloads the profiles and engines on offer: Download, and Try again after a failure. */
  downloadContent: () => invoke<UpdateView>("download_content"),
  /** A package's own settings as its version on this PC lists them, null when it lists none. */
  packageSettings: (id: string, dev: boolean) => invoke<PackageSettings | null>("package_settings", { id, dev }),
  /** Writes edits into a package's settings file, which must still be the one `expected` names. */
  packageSetSettings: (id: string, dev: boolean, expected: string | null, edits: PackageRowEdit[]) =>
    invoke<PackageSettings>("package_set_settings", { id, dev, expected, edits }),
  installedGames: () => invoke<Installed>("installed_games"),
  /** Which of these games have box art on this PC, and which of the rest Headstart cannot download. */
  boxArt: (ids: ArtId[]) => invoke<BoxArt>("box_art", { ids }),
  /** Downloads a portrait from Steam, the Microsoft Store or GOG's games database for each game
   * with none yet, telling `onProgress` after each game. */
  downloadBoxArt: async (ids: ArtId[], onProgress: (p: BoxArtProgress) => void) => {
    // Listening before the download starts, so no game's progress goes by unheard.
    const unlisten = await listen<BoxArtProgress>("box-art-progress", (e) => onProgress(e.payload));
    let result: BoxArtDownloaded;
    try {
      result = await invoke<BoxArtDownloaded>("download_box_art", { ids });
    } catch (e) {
      try {
        // Typed as returning nothing, but at run time it is a promise that can reject.
        await unlisten();
      } catch (u) {
        throw new Error(`${toldText(problemOf(e))}, and HeadStart could not stop listening for its progress: ${String(u)}`);
      }
      throw e;
    }
    await unlisten();
    return result;
  },
  /** With `attach`, Headstart turns head tracking on in the game once it comes up: a game with
   * PunkBuster only with `acceptedWarning`, the player's yes to its warning, and one whose
   * profile warns about online play only with `acceptedOnline`, the player's yes to that warning (`playOnlineWarning`). */
  startGame: (key: string, attach: boolean, acceptedWarning = false, acceptedOnline = false) =>
    invoke<void>("start_game", { key, attach, acceptedWarning, acceptedOnline }),
  /** The warning about playing the game online, a paragraph each, for Play to ask before it starts
   * the game; null for a game with none. */
  playOnlineWarning: (key: string) => invoke<Msg[] | null>("play_online_warning", { key }),
  /** The games Play started that are on their way, and the starts that did not start or that
   * Play could not turn head tracking on in. */
  playState: () => invoke<PlayView>("play_state"),
  playDismiss: (key: string) => invoke<void>("play_dismiss", { key }),
  trackerState: () => invoke<TrackerView>("tracker_state"),
  /** With Auto head tracking on, keeps the tracker port open for 5 s while Headstart's window has the focus. Stop still wins. */
  holdTrackerPort: () => invoke<void>("hold_tracker_port"),
  settingsState: () => invoke<SettingsState>("settings_state"),
  /** Rejects with a SettingsFailure. */
  changeSettings: (edit: SettingsEdit) => invoke<SettingsView>("change_settings", { edit }),
  reloadSettings: () => invoke<SettingsState>("reload_settings"),
  settingsStartWithDefaults: () => invoke<SettingsState>("settings_start_with_defaults"),
  setTracking: (on: boolean) => invoke<TrackerView>("set_tracking", { on }),
  retryTracker: () => invoke<TrackerView>("retry_tracker"),
  /** Whether a text field or a key recorder has focus, where the recenter key is only typed. */
  setTyping: (typing: boolean) => invoke<void>("set_typing", { typing }),
  openPath: (path: string) => invoke<void>("open_path", { path }),
  /** Null for a game that takes no plugin, or that no store has installed. */
  pluginState: (key: string) => invoke<PluginState | null>("plugin_state", { key }),
  pluginSetUp: (key: string) => invoke<PluginState>("plugin_set_up", { key }),
  pluginTakeOut: (key: string) => invoke<PluginState>("plugin_take_out", { key }),
  /** The old mod offers still open, for when the window was not listening as they were made. */
  oldmodOffers: () => invoke<OldModOffer[]>("oldmod_offers"),
  /** The old mod installed in the game in `pid`, kept or not. */
  oldmodCheck: (pid: number) => invoke<OldModOffer | null>("oldmod_check", { pid }),
  oldmodKeep: (gameKey: string) => invoke<void>("oldmod_keep", { gameKey }),
  /** Rejects with an OldModFailure. */
  oldmodUninstall: (gameKey: string, pid: number, endIt: boolean) =>
    invoke<OldModUninstalled>("oldmod_uninstall", { gameKey, pid, endIt }),
  onOldModFound: (f: (offer: OldModOffer) => void) => listen<OldModOffer>("oldmod-found", (e) => f(e.payload)),
  alertState: () => invoke<AlertView>("alert_state"),
  /** `accept`: the button that goes ahead; `quiet`: Don't tell me again was ticked. */
  alertAnswer: (id: number, accept: boolean, quiet: boolean) => invoke<void>("alert_answer", { id, accept, quiet }),
  alertFit: (id: number, height: number) => invoke<void>("alert_fit", { id, height }),
  onAlertChanged: (f: () => void) => listen<null>("alert-changed", () => f()),
  /** Settings changed from outside the window: "Don't tell me again" in the window in front of a game. */
  onSettingsChanged: (f: () => void) => listen<null>("settings-changed", () => f()),
  /** A change made outside the window, by the VR key, that was not saved. */
  onSettingsRefused: (f: (why: SettingsFailure) => void) => listen<SettingsFailure>("settings-refused", (e) => f(e.payload)),
  /** The tray's Attach menu opened the window on a running game, with the warning to ask for it. */
  onTrayAttach: (f: (pick: TrayAttach) => void) => listen<TrayAttach>("tray-attach", (e) => f(e.payload)),
  /** The games Headstart lists that are new since the player last dismissed them, and the day it
   * first listed each game. */
  newGames: () => invoke<NewGamesView>("new_games"),
  /** The player dismissed these new games on the Games page. */
  dismissNewGames: (names: string[]) => invoke<void>("dismiss_new_games", { names }),
  /** Headstart listed a game for the first time. */
  onNewGames: (f: () => void) => listen<null>("new-games", () => f()),
  /** Headstart downloaded newer profiles, so the games it supports may be others. */
  onGamesChanged: (f: () => void) => listen<null>("games-changed", () => f()),
  /** A click on the tray's notification of new games opened the window. */
  onShowNewGames: (f: () => void) => listen<null>("show-new-games", () => f()),
  /** A tray item opened the window on the Tracker page. */
  onTrayTracker: (f: (told: TrayTracker) => void) => listen<TrayTracker>("tray-tracker", (e) => f(e.payload)),
  startWithWindows: () => invoke<StartupView>("start_with_windows"),
  setStartWithWindows: (on: boolean) => invoke<StartupView>("set_start_with_windows", { on }),
  webcamCameras: () => invoke<CameraInfo[]>("webcam_cameras"),
  webcamState: () => invoke<WebcamView>("webcam_state"),
  headsetState: () => invoke<HeadsetView>("headset_state"),
  startWebcam: (camera: string) => invoke<WebcamView>("start_webcam", { camera }),
  /** Moves a running webcam to `camera`, and does nothing while none runs. */
  moveWebcam: (camera: string) => invoke<WebcamView>("move_webcam", { camera }),
  stopWebcam: () => invoke<WebcamView>("stop_webcam"),
  /** Sets HeadStart Camera up if it is not, with the system's permission prompt, and has a running webcam that could not be shared try again. */
  setUpSharedCamera: () => invoke<WebcamView>("set_up_shared_camera"),
  /** See parsePreview in webcam.ts for the layout. */
  webcamPreview: () => invoke<ArrayBuffer>("webcam_preview"),
  /** Null while no webcam tracks a head and no other tracker's pose is shaped. */
  responsePoses: () => invoke<ResponsePoses | null>("response_poses"),
  webcamResponse: (axis: Axis) => invoke<ResponseView>("webcam_response", { axis }),
  /** Rejects with a SettingsFailure. */
  editWebcamResponse: (axis: Axis, edit: ResponseEdit) => invoke<ResponseEdited>("edit_webcam_response", { axis, edit }),
  openHeadcamSite: () => invoke<void>("open_headcam_site"),
  openSupportPage: (site: "patreon" | "kofi" | "sponsors" | "discord") => invoke<void>("open_support_page", { site }),
  /** `key` is "<backend>/<game name>". */
  storeOffers: (key: string) => invoke<StoreOffers>("store_offers", { key }),
  openStoreOffer: (key: string, store: StoreName, link: "install" | "page") => invoke<void>("open_store_offer", { key, store, link }),
  lanAddress: () => invoke<string>("lan_address"),
  firewallState: () => invoke<FirewallState>("firewall_state"),
  /** Windows asks for an administrator's permission first. Says how the firewall stands after. */
  allowThroughFirewall: () => invoke<FirewallState>("allow_through_firewall"),
  defaultsState: () => invoke<DefaultsState>("defaults_state"),
  /** `expected` is the identity of the file the view read, null when there was none. */
  defaultsSetRows: (expected: string | null, edits: DefaultsEdit[]) =>
    invoke<DefaultsReport>("defaults_set_rows", { expected, edits }),
  /** Null once the game has ended, as gameStatus. */
  gameOptions: (pid: number) => invoke<GameOptions | null>("game_options", { pid }),
  gameSetRows: (pid: number, expected: string | null, edits: GameEdit[]) =>
    invoke<GameReport>("game_set_rows", { pid, expected, edits }),
  /** A game the catalog lists, by "<backend>/<game name>", whether or not it runs. */
  catalogGameOptions: (key: string) => invoke<GameOptions>("catalog_game_options", { key }),
  /** Written to the file of every executable the game's profile names. */
  catalogGameSetRows: (key: string, expected: string | null, edits: GameEdit[]) =>
    invoke<GameReport>("catalog_game_set_rows", { key, expected, edits }),
};

export type Codec =
  | { kind: "bool" }
  | { kind: "int"; min: number; max: number }
  | { kind: "float"; min: number; max: number }
  | { kind: "hotkeys" }
  /** Player numbers. Only AccelaPlayers, which Headstart writes and never shows. */
  | { kind: "players" };

/** A key a hotkey may name, with its Windows virtual-key code. */
export interface KeyInfo {
  name: string;
  vk: number;
}

export interface Binding {
  /** Any of Ctrl, Shift and Alt. */
  modifiers: string[];
  key: string;
}

export type Value =
  | { kind: "bool"; value: boolean }
  | { kind: "int"; value: number }
  | { kind: "float"; value: number }
  | { kind: "hotkeys"; value: Binding[] }
  | { kind: "players"; value: number[] };

type RowRead =
  | { state: "missing" }
  | { state: "accepted"; line: number; text: string; value: Value }
  | { state: "refused"; line: number; text: string; reason: Told; builtIn: string };

/** Where a row is listed. A hidden row is Headstart's to write, or one its backends do not apply. */
export type OptionGroup = "tracking" | "aim" | "leaning" | "light" | "view" | "hotkeys" | "advanced" | "hidden";

/** An old standalone head tracking mod found in a running game. */
export interface OldModOffer {
  /** "<backend>/<game name>". */
  game_key: string;
  game_name: string;
  pid: number;
  /** As its installer names it, several joined with commas. */
  mod_name: string;
  /** Its files that load into the game, relative to `place`. */
  files: string[];
  /** Where the files are: "the game's folder", or "OWML's Mods folder" for Outer Wilds. */
  place: Told;
  /** Why Headstart cannot take it out itself, when it cannot. */
  cannot_remove: Told | null;
  /** What having both in the game does. */
  both_loaded_note: Told;
}

export interface OldModUninstalled {
  /** Where the removed files were kept. */
  kept: string;
  log: string;
  files: number;
  /** A sentence saying how the game was started again. */
  started: Told;
}

export interface OldModFailure {
  step: "close" | "remove" | "start";
  /** The game is still running after it was asked to close. */
  still_running: boolean;
  /** Why: the game has no window to ask to close, or it was asked and is still open. */
  reason: "no_window" | "still_open" | "other";
  message: Told;
}

export interface DefaultsRow {
  id: string;
  section: string;
  key: string;
  codec: Codec;
  builtIn: string;
  /** Defaults.ini's own comment for the row. */
  help: string;
  group: OptionGroup;
  /** Null when there is no Defaults.ini. */
  read: RowRead | null;
}

export type DefaultsState =
  | { kind: "absent"; path: string; rows: DefaultsRow[]; keys: KeyInfo[] }
  | { kind: "unopenable"; path: string; reason: Told }
  | { kind: "present"; path: string; identity: string; notEdited: Told | null; rows: DefaultsRow[]; keys: KeyInfo[] };

export type TrackingMode = "both" | "rotation" | "position";
export type AimMode = "sightsLocked" | "freeLookMarker" | "trueFreeLook" | "stockSights";

export type DefaultsEdit =
  | { kind: "set"; id: string; value: Value }
  | { kind: "trackingMode"; mode: TrackingMode }
  | { kind: "aimMode"; mode: AimMode };

export type GameEdit = DefaultsEdit | { kind: "useDefault"; id: string };

export type Outcome =
  | { kind: "written" }
  | { kind: "changed"; message: Told }
  | { kind: "refused"; message: Told }
  | { kind: "failed"; message: Told };

export interface DefaultsReport {
  outcome: Outcome;
  state: DefaultsState;
}

export type Held =
  | { state: "missing" }
  | { state: "default" }
  | { state: "set"; text: string }
  | { state: "invalid"; text: string; reason: Told };

export interface Fallback {
  from: "profile" | "defaults" | "builtIn";
  text: string;
  value: Value | null;
}

export interface GameOptionRow {
  id: string;
  section: string;
  key: string;
  codec: Codec;
  help: string;
  group: OptionGroup;
  held: Held;
  /** What a set row holds, null when it names a key code Headstart has no control for. */
  value: Value | null;
  /** The game's profile gives this row a default, so Defaults.ini never reaches it. */
  own: boolean;
  fallback: Fallback;
  note: Told | null;
}

export interface GameOptions {
  path: string;
  /** Null when the file does not exist yet. */
  identity: string | null;
  notEdited: Told | null;
  profile: string | null;
  /** The profile has [ads], so the aim mode means something in this game. */
  ads: boolean;
  /** The backend has a first person view for this game, so FirstPersonKey means something. */
  firstPerson: boolean;
  /** The backend can lift this game's own frame-rate limit, so FrameRateUnlock means something. */
  frameRateUnlock: boolean;
  /** The backend can draw an FXAA pass into this game's frame, so Fxaa means something. */
  fxaa: boolean;
  /** The backend can draw this game's side mirrors from where the head is, so MirrorsEnabled means something. */
  mirrors: boolean;
  /** The backend can fill a wide screen where this game would draw black bars or stretch its picture, so Widescreen means something. */
  widescreen: boolean;
  /** A gate in this game's profile holds the pose for cutscenes alone, so CutsceneTracking means something. */
  cutscenes: boolean;
  /** Why this game keeps its own field of view whatever GameFov says (its backend cannot draw another, or its profile keeps the game's own); null where GameFov applies. */
  gameFovOwnOnly: Told | null;
  rows: GameOptionRow[];
  keys: KeyInfo[];
}

interface GameReport {
  outcome: Outcome;
  options: GameOptions;
}

type StoreName = "steam" | "epic" | "gog" | "microsoft" | "ubisoft";

/** One store that sells a game that is not installed. */
export interface StoreOffer {
  store: StoreName;
  label: string;
  /** The store's app is on this PC, so its links open. */
  client: boolean;
  /** GOG Galaxy lists the game as owned in this store. */
  owned: boolean;
  /** Opens the store's app on the game; null where it has no such link or its app is not here. */
  install: string | null;
  page: { kind: "url" | "search"; target: string } | { kind: "gog"; target: number } | null;
}

export interface StoreOffers {
  /** Owned first, then those whose app is on this PC. */
  offers: StoreOffer[];
  /** Why ownership could not be read; the stores are still listed. */
  problems: Told[];
}

interface StoreIds {
  steam?: number;
  epic?: string;
  gog?: number;
  microsoft?: string;
  ubisoft?: number;
}

/** Drawn for two eyes, or with the player inside the game and a VR headset on. */
export type SeenIn = "3d" | "vr";

interface CatalogGame {
  name: string;
  exes: string[];
  java_mains: string[];
  stores: StoreIds;
  /** The game's id in GOG's games database, which finds its box art when no store id does. A
   * string, since the ids run past the integers a number holds exactly. */
  gamesdb?: string | null;
  /** "PunkBuster" when the profile names it: Auto head tracking leaves the game alone, and Play asks first. */
  manual_anticheat?: string | null;
  /** "Easy Anti-Cheat" or "BattlEye" when the profile names it: Headstart loads into the game only
   * when Play starts it the way `no_anticheat` gives, and never without that. */
  refused_anticheat?: string | null;
  no_anticheat?: object | null;
  /** What is still wrong with a pre-release profile. Only a development build of Headstart lists one. */
  prerelease?: string | null;
  /** What the game has been seen working in, in play, besides flat on a monitor. */
  seen_in?: SeenIn[];
  /** The id of the catalog package that is the game's head tracking. It has no settings Headstart edits. */
  package?: string | null;
  /** The game stands for its package's dev build, which a development build of Headstart lists
   * beside the game itself, as a pre-release game. */
  dev_build?: boolean;
}

/** One release of a package from Headstart's catalog, and what of it is on this PC. A
 * development build of Headstart has two for a package with a dev release: the released package
 * and its dev build. */
export interface PackageView {
  id: string;
  name: string;
  game: string;
  /** The version the catalog names. */
  latest: string;
  /** It is the package's dev build, for the game's dev build tile. */
  dev: boolean;
  /** The version loaded next, when one is downloaded. */
  here: string | null;
  /** `here` is a pre-release. */
  here_prerelease: boolean;
  /** The player has the package take its pre-releases. */
  prereleases: boolean;
  /** The version of the pre-release that is out now and newer than the release, taken or not. */
  prerelease: string | null;
  /** Bytes in and to come, while it downloads. */
  downloading: [number, number] | null;
  error: Told | null;
}

/** What a row of a package's settings file holds, and what it may hold. */
type PackageRowKind =
  | { kind: "bool" }
  | { kind: "int"; min: number; max: number }
  | { kind: "float"; min: number; max: number }
  | { kind: "enum"; choices: string[] }
  | { kind: "text" }
  | { kind: "hotkeys" };

/** One row a package lists of its settings file, with what the file holds for it. */
export type PackageRow = PackageRowKind & {
  section: string;
  key: string;
  label: string;
  help: string;
  /** What the row has when the file does not set it, as the file spells it. */
  default: string;
  /** The row takes Defaults.ini's value unless the file sets one. */
  followsDefaults: boolean;
  /** The package reads the row again while the game runs; any other at the next start. */
  live: boolean;
  held: Held;
  /** What the game has for the row while the file does not set it. */
  fallback: string;
};

export interface PackageSettings {
  path: string;
  identity: string | null;
  /** Why Headstart does not edit the file, when it does not. */
  notEdited: Told | null;
  rows: PackageRow[];
  keys: KeyInfo[];
}

/** A value for a row, or null to put it back to what a new file gives it. */
export interface PackageRowEdit {
  section: string;
  key: string;
  value: string | null;
}

export interface PackagesView {
  packages: PackageView[];
  /** Why the catalog could not be read or fetched; what Headstart kept is still used. */
  catalog_error: Told | null;
  /** What went wrong tidying the packages folder, or looking for updates. */
  store_error: Told | null;
}

/** A game the tray's Attach menu picked: its process, and the anti-cheat whose warning to ask about. */
export interface TrayAttach {
  pid: number;
  /** The game's name: its profile's, else its executable's. Empty when the pick failed before
   * the game could be probed. */
  name: string;
  warn: string | null;
  /** Why Headstart could not turn it on. */
  error: Told | null;
}

/** Why the tray opened the window on the Tracker page. */
export interface TrayTracker {
  /** Why a tray item could not do its job, or null when the page is where it is done (choosing a camera). */
  error: Told | null;
}

interface BoxArt {
  /** The games with portrait art, in Steam's cache or downloaded by Headstart. */
  found: ArtId[];
  /** Games with no art that Headstart cannot download on this PC: Microsoft Store games that are
   * not installed, since the store's catalog finds a game only by its installed package. */
  unavailable: ArtId[];
  /** A game whose art could not be looked for, so it shows its name instead. */
  problems: Told[];
}

/** How far a box art download has got. */
export interface BoxArtProgress {
  /** The games tried or passed over so far. */
  done: number;
  total: number;
  /** Of those done, the ones whose art did not download. */
  failed: number;
}

export interface BoxArtDownloaded {
  /** The games whose art is now on this PC. */
  got: ArtId[];
  /** One line per game whose art did not download, saying why. */
  failed: Told[];
}

export interface Installed {
  /** The store each game Play can start starts through, by "<backend>/<game name>". */
  games: Record<string, Told>;
  /** Every game a store lists as installed, Play or not, by "<backend>/<game name>". */
  on_disk: string[];
  /** The games Steam installed as their own Linux build, which Headstart cannot load into. */
  linux_builds: string[];
  tracking_only: string[];
  problems: Told[];
}

export interface CatalogBackend {
  name: string;
  label: string;
  games: CatalogGame[];
  others: string[];
}
