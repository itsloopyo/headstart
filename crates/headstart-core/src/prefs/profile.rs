// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! What a game's profile gives as that game's own default for an option row, read as the
//! backends read it (native/common/src/profile_shared.*, native/source/src/profile.cpp,
//! native/re/src/profile.cpp). A row with such a default never follows Defaults.ini: `default`
//! in the game's file means the profile's value. Which profile names a game is
//! `crate::profiled::find`.

use crate::Error;

#[derive(Debug, Clone, Default, PartialEq)]
pub struct GameDefaults {
    /// The profile has an `[ads]` table: the backend tells when the player aims, so the aim
    /// mode means something in this game. The mode itself is the player's, never the profile's.
    pub ads: bool,
    pub toggle_key: Option<String>,
    pub cycle_tracking_mode_key: Option<String>,
    pub yaw_mode_key: Option<String>,
    pub aim_mode_key: Option<String>,
    /// The backend has a first person view for this game: the profile has `[first_person]`, or
    /// the backend is ObsCure's, which has one in every game. FirstPersonKey means something
    /// only then.
    pub first_person: bool,
    pub first_person_key: Option<String>,
    /// The backend can lift this game's own frame-rate limit, or keep its timer true above the
    /// rate it holds itself to: the Gamebryo, Creation, RenderWare and Team Bondi backends read the
    /// profile's `[frame_rate]` (native/gamebryo/src/gamebryo_profile.cpp, native/creation/src/creation_profile.cpp,
    /// native/renderware/src/rw_profile.cpp, native/bondi/src/profile.cpp). FrameRateUnlock means something only then.
    pub frame_rate_unlock: bool,
    /// The backend can draw an FXAA pass into this game's frame: the RenderWare backend reads the
    /// profile's `[fxaa]` (native/renderware/src/rw_profile.h Fxaa). Fxaa means something only then.
    pub fxaa: bool,
    /// The backend can draw this game's side mirrors from where the head is: the Saber backend
    /// reads the profile's `[mirrors] enabled` (native/saber/src/profile.cpp). MirrorsEnabled
    /// means something only then.
    pub mirrors: bool,
    /// The backend can fill a wide screen where the game would draw black bars or stretch its
    /// picture: both Unity backends turn off the bars a profile's `[widescreen]` names
    /// (managed/.../Runtime/Widescreen.cs, native/unity-il2cpp/src/widescreen.cpp), and the
    /// RenderWare backend widens the 3D view by its `[widescreen]` (native/renderware/src/
    /// rw_widescreen.cpp). Widescreen means something only then.
    pub widescreen: bool,
    /// A `[[gate]]` is marked `cutscene = true`: it holds the pose for cutscenes alone, so the
    /// backend can let cutscenes through while the other gates hold (native/common/src/
    /// profile_shared.h CutsceneLifted, native/re/src/gate.cpp, managed/.../Runtime/Gates.cs).
    /// The HPL backend holds the pose itself while a script holds the player, its cutscenes, and
    /// lets them through by CutsceneTracking (native/hpl/src/game.cpp EngineHolds), so every HPL
    /// game has it too, and so does every Titanium game, whose backend holds it for in-engine
    /// cinematics and cutscene cameras (native/titanium/src/view.cpp HeldBy), and every Frostbite
    /// game, whose backend holds it while the game lets the player neither turn nor tilt the camera
    /// (native/frostbite/src/game_state.cpp LookTaken). CutsceneTracking means something only then.
    pub cutscenes: bool,
    pub light_multiplier: Option<f64>,
    /// The Unity backends' `[position]` lean limits in metres, in the order of the five
    /// PositionLimit rows (X, Y, YDown, Z, ZBack).
    pub position_limits: [Option<f64>; 5],
    /// `[view] keep_game_fov`: why the game is drawn at its own field of view whatever GameFov
    /// says (native/common/src/profile_shared.h ReadKeepGameFov). The backends that draw GameFov
    /// read it; the others refuse it at load.
    pub keep_game_fov: Option<String>,
}

/// The Unity profiles' `[position]` keys for the five PositionLimit rows.
const LIMIT_KEYS: [&str; 5] = ["limit_x_m", "limit_up_m", "limit_down_m", "limit_forward_m", "limit_back_m"];

fn number(v: &toml::Value) -> Option<f64> {
    v.as_float().or_else(|| v.as_integer().map(|i| i as f64))
}

fn multiplier(t: &toml::Table, what: &str) -> Result<Option<f64>, String> {
    let Some(v) = t.get("multiplier") else { return Ok(None) };
    let m = number(v).ok_or_else(|| format!("{what} multiplier is not a number"))?;
    if !(0.0..=5.0).contains(&m) {
        return Err(format!("{what} multiplier must be 0 to 5, as LightMultiplier is"));
    }
    Ok(Some(m))
}

/// A profile's TOML, and the file every refusal of it names.
struct Profile<'a> {
    source: &'a str,
    doc: toml::Table,
}

impl Profile<'_> {
    fn fail(&self, e: String) -> Error {
        Error::Invalid(format!("{}: {e}", self.source))
    }

    fn table(&self, name: &str) -> Result<Option<&toml::Table>, Error> {
        match self.doc.get(name) {
            None => Ok(None),
            Some(toml::Value::Table(t)) => Ok(Some(t)),
            Some(_) => Err(self.fail(format!("[{name}] is not a table"))),
        }
    }

    /// `None` for an empty string, as for no key.
    fn string(&self, t: &toml::Table, key: &str, what: &str) -> Result<Option<String>, Error> {
        match t.get(key) {
            None => Ok(None),
            Some(toml::Value::String(s)) if s.is_empty() => Ok(None),
            Some(toml::Value::String(s)) => Ok(Some(s.clone())),
            Some(_) => Err(self.fail(format!("{what} {key} is not a string"))),
        }
    }

    /// False for no key.
    fn flag(&self, t: &toml::Table, key: &str, what: &str) -> Result<bool, Error> {
        match t.get(key) {
            None => Ok(false),
            Some(toml::Value::Boolean(on)) => Ok(*on),
            Some(_) => Err(self.fail(format!("{what} {key} is not true or false"))),
        }
    }

    fn hotkeys(&self, d: &mut GameDefaults) -> Result<(), Error> {
        if let Some(keys) = self.table("hotkeys")? {
            d.toggle_key = self.string(keys, "toggle", "[hotkeys]")?;
            d.cycle_tracking_mode_key = self.string(keys, "cycle_tracking_mode", "[hotkeys]")?;
            d.yaw_mode_key = self.string(keys, "yaw_mode", "[hotkeys]")?;
            d.aim_mode_key = self.string(keys, "aim_mode", "[hotkeys]")?;
            d.first_person_key = self.string(keys, "first_person", "[hotkeys]")?;
        }
        Ok(())
    }

    fn keep_game_fov(&self) -> Result<Option<String>, Error> {
        let Some(view) = self.table("view")? else { return Ok(None) };
        let why = self.string(view, "keep_game_fov", "[view]")?;
        if why.as_deref().is_some_and(|why| why.trim().is_empty()) {
            return Err(self.fail("[view] keep_game_fov must say why the game's own field of view is kept".into()));
        }
        Ok(why)
    }

    fn mirrors(&self, backend: &str) -> Result<bool, Error> {
        let Some(mirrors) = self.table("mirrors")? else { return Ok(false) };
        Ok(backend == "saber" && self.flag(mirrors, "enabled", "[mirrors]")?)
    }

    fn frame_rate(&self, backend: &str, d: &mut GameDefaults) -> Result<(), Error> {
        if self.table("frame_rate")?.is_some() && ["gamebryo", "creation", "renderware", "bondi"].contains(&backend) {
            d.frame_rate_unlock = true;
        }
        Ok(())
    }

    /// Whether a `[[gate]]` is marked `cutscene`.
    fn cutscenes(&self) -> Result<bool, Error> {
        let mut cutscenes = false;
        if let Some(gates) = self.doc.get("gate") {
            let list = gates.as_array().ok_or_else(|| self.fail("gate is not an array of tables".into()))?;
            for g in list {
                let t = g.as_table().ok_or_else(|| self.fail("a [[gate]] is not a table".into()))?;
                let cutscene = self.flag(t, "cutscene", "[[gate]]")?;
                if cutscene && t.get("pvp") == Some(&toml::Value::Boolean(true)) {
                    return Err(self.fail("a [[gate]] marked pvp holds where another player could be fought, which CutsceneTracking must never lift, so it is not marked cutscene too".into()));
                }
                let conversation = self.flag(t, "conversation", "[[gate]]")?;
                if conversation && !cutscene {
                    return Err(self.fail("a [[gate]] marked conversation is a cutscene the player stays in first person through, so it is marked cutscene too".into()));
                }
                cutscenes |= cutscene;
            }
        }
        Ok(cutscenes)
    }

    /// The `[[follow]]` multiplier, which the backend's own light table replaces where the
    /// backend reads one.
    fn light_multiplier(&self, backend: &str) -> Result<Option<f64>, Error> {
        let mut light: Option<f64> = None;
        if let Some(follows) = self.doc.get("follow") {
            let list = follows.as_array().ok_or_else(|| self.fail("follow is not an array of tables".into()))?;
            for f in list {
                let t = f.as_table().ok_or_else(|| self.fail("a [[follow]] is not a table".into()))?;
                if let Some(m) = multiplier(t, "[[follow]]").map_err(|e| self.fail(e))? {
                    if light.is_some_and(|earlier| earlier != m) {
                        return Err(self.fail(
                            "every [[follow]] multiplier is the game's one LightMultiplier default, so they must agree"
                                .into(),
                        ));
                    }
                    light = Some(m);
                }
            }
        }
        let light_table = match backend {
            "source" => Some("flashlight"),
            "re-engine" | "cry" => Some("light"),
            _ => None,
        };
        if let Some(name) = light_table {
            if let Some(t) = self.table(name)? {
                light = multiplier(t, &format!("[{name}]")).map_err(|e| self.fail(e))?;
            }
        }
        Ok(light)
    }

    fn position_limits(&self, backend: &str) -> Result<[Option<f64>; 5], Error> {
        let mut limits: [Option<f64>; 5] = [None; 5];
        if backend == "unity" || backend == "unity-il2cpp" {
            if let Some(t) = self.table("position")? {
                for (limit, key) in limits.iter_mut().zip(LIMIT_KEYS) {
                    *limit = match t.get(key) {
                        None => None,
                        Some(v) => {
                            let m = number(v).ok_or_else(|| self.fail(format!("[position] {key} is not a number")))?;
                            if !(0.0..=10.0).contains(&m) {
                                return Err(self.fail(format!("[position] {key} must be 0 to 10, as the PositionLimit rows are")));
                            }
                            Some(m)
                        }
                    };
                }
            }
        }
        Ok(limits)
    }
}

/// Backends that read the game's aim state in code of their own, so their profiles name
/// none: ObsCure's (native/obscure/src/aim.cpp Aiming, found in the game's code and handed
/// to the pose as the sights up) and cdc's (native/cdc/src/view.cpp Aiming, the player
/// state the game's own "ironsightleave" binding asks for), IW's (native/iw/src/view.cpp
/// Aiming, the fraction of the way to the sights the "playerads" script function answers),
/// naughtydog's (native/naughtydog/src/view.cpp Aiming, the zoom camera the game puts on top
/// of the player's camera stack while the aim button is held), dawn's (native/dawn/src/sights.cpp
/// Up, the class of the player's stance state while the iron sights come up and are up) and
/// volition's (native/volition/src/view.cpp Enter, the camera's FOV narrower than nine tenths
/// of the zoom reference) and asobo's (native/asobo/src/view.cpp SlingUp, the camera's FOV
/// tangent under 0.85 of the zoom reference's, as A Plague Tale's sling narrows the view) and
/// titanium's (native/titanium/src/view.cpp Aiming, the same test on the camera Prototype 2
/// hands its viewport; whether its free aim narrows the view that far is not yet seen) and
/// avalanche2's (native/avalanche2/src/view.cpp Aiming, the player's aim state Just Cause 2's own
/// GetSniperZoom reads as the sniper scope up) and
/// evolution's (native/evolution/src/player.cpp Zoomed, the bit of the player avatar's
/// posture modifiers The Darkness II's HUD script reads as the weapon zoomed) and
/// decima's (native/decima/src/view.cpp Pose, the game's own Humanoid_ExportedIsAiming of the
/// player's character) and frostbite's (native/frostbite/src/aim.cpp Raised, the state the gun
/// writes into the player's character). Their Settings page shows the aim mode row, so each one's backend.cpp
/// must hand hotkeys::Register an aiming test that can be true, or TrueFreeLookKey is unbound.
pub const BACKENDS_THAT_READ_THE_SIGHTS: &[&str] = &["asobo", "avalanche2", "cdc", "dawn", "decima", "evolution", "frostbite", "iw", "naughtydog", "obscure", "titanium", "volition"];

/// The defaults the profile text gives the game. `backend` is the backend's name: only the
/// Source backend reads `[flashlight] multiplier` and only the RE Engine and Cry backends read
/// `[light] multiplier`.
pub fn game_defaults(backend: &str, source: &str, text: &str) -> Result<GameDefaults, Error> {
    let doc: toml::Table =
        toml::from_str(text).map_err(|e| Error::Invalid(format!("{source}: {}", e.to_string().trim_end())))?;
    let profile = Profile { source, doc };

    let mut d = GameDefaults {
        ads: profile.table("ads")?.is_some() || BACKENDS_THAT_READ_THE_SIGHTS.contains(&backend),
        ..GameDefaults::default()
    };
    profile.hotkeys(&mut d)?;
    d.keep_game_fov = profile.keep_game_fov()?;
    d.first_person = profile.table("first_person")?.is_some() || backend == "obscure";
    profile.frame_rate(backend, &mut d)?;
    d.fxaa = backend == "renderware" && profile.table("fxaa")?.is_some();
    d.mirrors = profile.mirrors(backend)?;
    d.widescreen = ["unity", "unity-il2cpp", "renderware"].contains(&backend) && profile.table("widescreen")?.is_some();
    d.cutscenes = profile.cutscenes()? || ["frostbite", "hpl", "titanium"].contains(&backend);
    d.light_multiplier = profile.light_multiplier(backend)?;
    d.position_limits = profile.position_limits(backend)?;
    Ok(d)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn defaults(backend: &str, text: &str) -> GameDefaults {
        game_defaults(backend, "p.toml", text).unwrap()
    }

    #[test]
    fn first_person_is_a_profile_table_or_any_obscure_game_with_the_profile_key_as_its_default() {
        let swoop = defaults("unreal", "[first_person]\nbone = \"head\"\n[hotkeys]\nfirst_person = \"ScrollLock, Shift+Alt+B\"\n");
        assert!(swoop.first_person);
        assert_eq!(swoop.first_person_key.as_deref(), Some("ScrollLock, Shift+Alt+B"));
        assert!(defaults("obscure", "[game]\nname = \"ObsCure\"\n").first_person);
        let none = defaults("unreal", "[hotkeys]\nfirst_person = \"Home\"\n");
        assert!(!none.first_person);
        assert_eq!(none.first_person_key.as_deref(), Some("Home"));
    }

    #[test]
    fn the_frame_rate_unlock_is_a_frame_rate_profile_on_a_backend_that_reads_one() {
        let text = "[frame_rate]\ntimer_clamp = \"iFPSClamp:General\"\nphysics_step = \"fMaxTime:HAVOK\"\n";
        assert!(defaults("gamebryo", text).frame_rate_unlock);
        assert!(!defaults("gamebryo", "[game]\nname = \"G\"\n").frame_rate_unlock);
        assert!(defaults("creation", "[frame_rate]\ntimer_clamp = \"iFPSClamp:General\"\n").frame_rate_unlock);
        assert!(defaults("renderware", "[frame_rate]\nfps = 60\n").frame_rate_unlock);
        assert!(!defaults("unreal", "[frame_rate]\nfps = 60\n").frame_rate_unlock);
    }

    #[test]
    fn fxaa_is_a_renderware_profile_with_fxaa() {
        let text = "[fxaa]\nbefore = \"hud_draw\"\ndevice = \"d3d_device\"\n";
        assert!(defaults("renderware", text).fxaa);
        assert!(!defaults("renderware", "[game]\nname = \"G\"\n").fxaa);
        assert!(!defaults("gamebryo", text).fxaa);
    }

    #[test]
    fn mirrors_is_a_saber_profile_that_turns_them_on() {
        assert!(defaults("saber", "[mirrors]\nenabled = true\n").mirrors);
        assert!(!defaults("saber", "[mirrors]\nenabled = false\n").mirrors);
        assert!(!defaults("saber", "[game]\nname = \"G\"\n").mirrors);
        assert!(!defaults("renderware", "[mirrors]\nenabled = true\n").mirrors);
        assert!(game_defaults("saber", "p.toml", "[mirrors]\nenabled = 1\n").is_err());
    }

    #[test]
    fn widescreen_is_a_unity_or_renderware_profile_with_widescreen() {
        let text = "[widescreen]\nbars = \"find(GameBars)\"\n";
        assert!(defaults("unity", text).widescreen);
        assert!(defaults("unity-il2cpp", text).widescreen);
        assert!(defaults("renderware", "[widescreen]\nset_view_window = \"f\"\n").widescreen);
        assert!(!defaults("unity", "[game]\nname = \"G\"\n").widescreen);
        assert!(!defaults("unreal", text).widescreen);
    }

    #[test]
    fn what_a_profile_says_of_3d_sets_no_row() {
        assert_eq!(defaults("unity", "[stereo]\noff = \"draws its HUD into the scene\"\nscreen_m = 3.5\n"), defaults("unity", ""));
    }

    #[test]
    fn reads_the_rows_a_profile_defaults() {
        assert_eq!(defaults("unreal", "[game]\nname = \"G\"\n"), GameDefaults::default());
        let d = defaults(
            "exported",
            "[ads]\naiming = [\"view.zoomed\"]\n[hotkeys]\ntoggle = \"End, Shift+Alt+Y\"\nyaw_mode = \"\"\naim_mode = \"Insert, Shift+Alt+U\"\n[[follow]]\ncomponent = \"a\"\nmultiplier = 1\n[[follow]]\ncomponent = \"b\"\nmultiplier = 1.0\n",
        );
        assert_eq!(
            d,
            GameDefaults {
                ads: true,
                toggle_key: Some("End, Shift+Alt+Y".into()),
                cycle_tracking_mode_key: None,
                yaw_mode_key: None,
                aim_mode_key: Some("Insert, Shift+Alt+U".into()),
                first_person: false,
                first_person_key: None,
                frame_rate_unlock: false,
                fxaa: false,
                mirrors: false,
                widescreen: false,
                cutscenes: false,
                light_multiplier: Some(1.0),
                position_limits: [None; 5],
                keep_game_fov: None,
            }
        );
        assert!(defaults("unreal", "[ads]\naiming = \"x\"\n").ads);
    }

    #[test]
    fn cutscenes_is_a_gate_marked_cutscene_or_any_game_of_a_backend_that_tells_them_itself() {
        let gate = |extra: &str| format!("[[gate]]\nkind = \"while_true\"\npath = \"a\"\n{extra}[[gate]]\nkind = \"while_true\"\npath = \"b\"\n");
        assert!(defaults("unreal", &gate("cutscene = true\n")).cutscenes);
        assert!(!defaults("unreal", &gate("cutscene = false\n")).cutscenes);
        assert!(!defaults("unreal", &gate("")).cutscenes);
        assert!(defaults("re-engine", "[[gate]]\nsingleton = \"s\"\nmethod = \"m\"\nholds_when = \"true\"\nreason = \"r\"\ncutscene = true\n").cutscenes);
        assert!(game_defaults("unreal", "p.toml", &gate("cutscene = \"yes\"\n")).is_err());
        assert!(game_defaults("unreal", "p.toml", &gate("pvp = true\ncutscene = true\n")).is_err());
        assert!(defaults("unreal", &gate("pvp = false\ncutscene = true\n")).cutscenes);
        assert!(defaults("unreal", &gate("cutscene = true\nconversation = true\n")).cutscenes);
        assert!(game_defaults("unreal", "p.toml", &gate("conversation = true\n")).is_err());
        assert!(game_defaults("unreal", "p.toml", &gate("cutscene = true\nconversation = \"yes\"\n")).is_err());
        for backend in ["frostbite", "hpl", "titanium"] {
            assert!(defaults(backend, "").cutscenes, "{backend}");
        }
    }

    #[test]
    fn keep_game_fov_is_the_profiles_reason() {
        let kept = defaults("unreal", "[view]\nkeep_game_fov = \"Each shot sets its own lens.\"\n");
        assert_eq!(kept.keep_game_fov.as_deref(), Some("Each shot sets its own lens."));
        assert_eq!(defaults("unreal", "[view]\nyaw_mode = \"world\"\n").keep_game_fov, None);
        assert!(game_defaults("unreal", "p.toml", "[view]\nkeep_game_fov = \" \"\n").is_err());
        assert!(game_defaults("unreal", "p.toml", "[view]\nkeep_game_fov = 1\n").is_err());
    }

    #[test]
    fn a_light_table_counts_only_for_its_backend() {
        assert_eq!(defaults("source", "[flashlight]\nmultiplier = 2.0\n").light_multiplier, Some(2.0));
        assert_eq!(
            defaults("re-engine", "[light]\ncomponent = \"c\"\nfield = \"f\"\nmultiplier = 0.5\n").light_multiplier,
            Some(0.5)
        );
        assert_eq!(defaults("cry", "[light]\nmultiplier = 1.5\n").light_multiplier, Some(1.5));
        assert_eq!(defaults("idtech5", "[light]\nmultiplier = 1.5\n").light_multiplier, None);
        assert_eq!(defaults("unreal", "[flashlight]\nmultiplier = 2.0\n").light_multiplier, None);
    }

    #[test]
    fn the_unity_backends_give_lean_limits() {
        let text = "[position]
limit_x_m = 0.25
limit_back_m = 0
";
        assert_eq!(defaults("unity-il2cpp", text).position_limits, [Some(0.25), None, None, None, Some(0.0)]);
        assert_eq!(defaults("unity", text).position_limits[0], Some(0.25));
        assert_eq!(defaults("unreal", text).position_limits, [None; 5]);
        assert!(game_defaults("unity", "p.toml", "[position]
limit_up_m = -1
").is_err());
    }

    #[test]
    fn each_refusal_names_the_profile_and_what_is_wrong() {
        let pvp_cutscene = "a [[gate]] marked pvp holds where another player could be fought, which CutsceneTracking must never lift, so it is not marked cutscene too";
        let lone_conversation = "a [[gate]] marked conversation is a cutscene the player stays in first person through, so it is marked cutscene too";
        for (backend, text, why) in [
            ("unreal", "ads = 1\n", "[ads] is not a table"),
            ("unreal", "[hotkeys]\ntoggle = 1\n", "[hotkeys] toggle is not a string"),
            ("unreal", "[hotkeys]\nfirst_person = 1\n[view]\nkeep_game_fov = 1\n", "[hotkeys] first_person is not a string"),
            ("unreal", "[view]\nkeep_game_fov = 1\n", "[view] keep_game_fov is not a string"),
            ("unreal", "[view]\nkeep_game_fov = \" \"\n", "[view] keep_game_fov must say why the game's own field of view is kept"),
            ("unreal", "frame_rate = 1\n", "[frame_rate] is not a table"),
            ("unreal", "gate = 1\n", "gate is not an array of tables"),
            ("unreal", "gate = [1]\n", "a [[gate]] is not a table"),
            ("unreal", "[[gate]]\ncutscene = \"yes\"\n", "[[gate]] cutscene is not true or false"),
            ("unreal", "[[gate]]\npvp = true\ncutscene = true\n", pvp_cutscene),
            ("unreal", "[[gate]]\ncutscene = true\nconversation = \"yes\"\n", "[[gate]] conversation is not true or false"),
            ("unreal", "[[gate]]\nconversation = true\n", lone_conversation),
            ("unreal", "follow = 1\n", "follow is not an array of tables"),
            ("unreal", "follow = [1]\n", "a [[follow]] is not a table"),
            ("unreal", "[[follow]]\nmultiplier = \"x\"\n", "[[follow]] multiplier is not a number"),
            ("unreal", "[[follow]]\nmultiplier = 6\n", "[[follow]] multiplier must be 0 to 5, as LightMultiplier is"),
            (
                "unreal",
                "[[follow]]\nmultiplier = 1\n[[follow]]\nmultiplier = 2\n",
                "every [[follow]] multiplier is the game's one LightMultiplier default, so they must agree",
            ),
            ("source", "[flashlight]\nmultiplier = 9\n", "[flashlight] multiplier must be 0 to 5, as LightMultiplier is"),
            ("cry", "[light]\nmultiplier = \"x\"\n", "[light] multiplier is not a number"),
            ("unity", "[position]\nlimit_x_m = \"a\"\n", "[position] limit_x_m is not a number"),
            ("unity", "[position]\nlimit_up_m = -1\n", "[position] limit_up_m must be 0 to 10, as the PositionLimit rows are"),
            ("unity", "[position]\nlimit_x_m = 12\n", "[position] limit_x_m must be 0 to 10, as the PositionLimit rows are"),
            ("unity-il2cpp", "[position]\nlimit_up_m = inf\n", "[position] limit_up_m must be 0 to 10, as the PositionLimit rows are"),
        ] {
            let refused = game_defaults(backend, "p.toml", text).unwrap_err().to_string();
            assert_eq!(refused, format!("p.toml: {why}"), "{text}");
        }
        assert!(game_defaults("unreal", "p.toml", "not toml").unwrap_err().to_string().starts_with("p.toml: "));
    }

    #[test]
    fn a_light_table_without_a_multiplier_takes_the_follows_multiplier_away() {
        let text = "[[follow]]\ncomponent = \"a\"\nmultiplier = 2\n[light]\ncomponent = \"c\"\n";
        assert_eq!(defaults("cry", text).light_multiplier, None);
        assert_eq!(defaults("unreal", text).light_multiplier, Some(2.0));
    }

    #[test]
    fn refuses_what_the_backend_refuses() {
        for text in [
            "[[follow]]\nmultiplier = 6\n",
            "[[follow]]\nmultiplier = 1\n[[follow]]\nmultiplier = 2\n",
        ] {
            assert!(game_defaults("unreal", "p.toml", text).is_err(), "{text}");
        }
    }

    #[test]
    fn every_backend_that_reads_the_sights_binds_the_aim_mode_key() {
        let native = std::path::Path::new(env!("CARGO_MANIFEST_DIR")).join("../../native");
        for backend in BACKENDS_THAT_READ_THE_SIGHTS {
            let text = std::fs::read_to_string(native.join(backend).join("src/backend.cpp")).unwrap();
            let calls: Vec<&str> = text.split("hotkeys::Register(").skip(1).collect();
            assert!(!calls.is_empty(), "native/{backend}/src/backend.cpp registers no hotkeys");
            for call in calls {
                let aiming = call.split([',', ')']).nth(2).unwrap_or("").trim();
                assert_ne!(aiming, "false", "native/{backend}/src/backend.cpp registers its hotkeys with no aiming test, so TrueFreeLookKey does nothing");
            }
        }
    }
}
