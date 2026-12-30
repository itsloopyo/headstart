// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The warning before Headstart first loads into a game that may ban players online
//! (`[game] online_warning`), or that has an online mode to leave head tracking off for
//! (`[game] online_mode`; owner, 2026-12-15, of DOOM Eternal's Battlemode). Owner, 2026-12-04: "pop up a foregrounded 'hey don't play online
//! with this, if you're going to play online click CANCEL' type thing so they have to actively
//! choose to enable it ... this should show up however they launch". Every load goes through
//! `relays::load_backend`, which asks here after the anti-cheat checks have let the game
//! through, so a game they refuse never gets the question. The warning is Headstart's window in
//! front of the game (`alert`), waited for on a thread of its own, so Headstart goes on serving
//! other games while it is up. OK turns the game on as the load that asked would have; Cancel
//! leaves that process alone until it closes.

use std::collections::BTreeMap;

use headstart_core::catalog::OnlineWarning;
use headstart_core::locale::{Language, Msg};
use headstart_core::{msg, process};
use headstart_core::profiled::{online_declined, online_warning, Profiled};
use tauri::{AppHandle, Manager};

use crate::alert::{self, Said};
use crate::enable::{enable_by_hand, Turned};
use crate::games::backends;
use crate::packages::Packages;
use crate::{applog, language, App};

/// What a load does about the warning, for one process.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Step {
    /// Nobody has asked this process yet: show the warning now.
    Ask,
    /// The warning is up: the load waits for the player.
    Waiting,
    /// The player clicked OK.
    Go,
    /// The process is left alone, and why: the player clicked Cancel, or the warning could not be shown.
    Refused(Msg),
}

/// Where a process stands with the warning.
#[derive(Debug, Clone, PartialEq, Eq)]
enum Standing {
    /// The warning is up. The loads that asked meanwhile turn the game on when the player
    /// clicks OK: by hand (try untested, accepted warning) if any load was by hand, else by
    /// Auto head tracking looking again (`None`).
    Asking(Option<(bool, bool)>),
    Answered(Result<(), Msg>),
}

/// The answers given for each process, by id, with when the process started, so a later process
/// given the same id is asked again.
#[derive(Default)]
pub struct Answers(BTreeMap<u32, (u64, Standing)>);

impl Answers {
    /// What a load into process `pid`, started at `started`, does now, `by_hand` being the load's
    /// (try untested, accepted warning) or `None` for Auto head tracking. The first asks, and marks the
    /// warning up, so a second load meanwhile waits rather than asking again, and is kept for OK.
    pub fn step(&mut self, pid: u32, started: u64, by_hand: Option<(bool, bool)>) -> Step {
        match self.0.get_mut(&pid) {
            Some((s, standing)) if *s == started => match standing {
                Standing::Asking(kept) => {
                    if by_hand.is_some() {
                        *kept = by_hand;
                    }
                    Step::Waiting
                }
                Standing::Answered(Ok(())) => Step::Go,
                Standing::Answered(Err(why)) => Step::Refused(why.clone()),
            },
            _ => {
                self.0.insert(pid, (started, Standing::Asking(by_hand)));
                Step::Ask
            }
        }
    }

    /// Keeps the player's answer for the process, `Err` with why it is left alone, and gives back
    /// how the loads that asked turn it on. `None` when the process is no longer the one asked about.
    pub fn answer(&mut self, pid: u32, started: u64, answer: Result<(), Msg>) -> Option<Option<(bool, bool)>> {
        let (_, standing) = self.0.get_mut(&pid).filter(|(s, _)| *s == started)?;
        let Standing::Asking(by_hand) = *standing else { return None };
        *standing = Standing::Answered(answer);
        Some(by_hand)
    }

    /// Keeps an answer given for process `pid` (started at `started`) before it was asked: the
    /// player's answer to the warning before Play started the game. One already given or asked
    /// for this process stands.
    /// True when it was kept.
    pub fn settle(&mut self, pid: u32, started: u64, answer: Result<(), Msg>) -> bool {
        if self.0.get(&pid).is_some_and(|(s, _)| *s == started) {
            return false;
        }
        self.0.insert(pid, (started, Standing::Answered(answer)));
        true
    }

    /// Whether the warning is up for process `pid`.
    pub fn asking(&self, pid: u32) -> bool {
        matches!(self.0.get(&pid), Some((_, Standing::Asking(_))))
    }

    /// Forgets an ask whose warning never went up.
    fn forget(&mut self, pid: u32) {
        self.0.remove(&pid);
    }

    /// Drops the processes `running` says have closed (id, start).
    pub fn forget_closed(&mut self, running: impl Fn(u32, u64) -> bool) {
        self.0.retain(|&pid, (started, _)| running(pid, *started));
    }
}

/// What came of the warning for a load.
pub enum Consent {
    /// The game's profile has no warning, or the player clicked OK.
    Given,
    /// The warning is up; once the player clicks OK the game is turned on as the load asked.
    /// The note, already on the game's page.
    Waiting(Msg),
}

/// Whether a load into the game in `pid` with `dll` may go ahead as far as the online warning
/// goes. `by_hand` is the load's (try untested, accepted warning), or `None` for Auto head tracking,
/// which looks at the game again once the player clicks OK. Err when the process is left alone.
pub fn consent(app: &AppHandle, pid: u32, dll: &std::path::Path, by_hand: Option<(bool, bool)>) -> Result<Consent, Msg> {
    // A backend already in the game was asked about when it went in, by this run of Headstart or the last.
    if headstart_core::inject::is_loaded(pid, dll).map_err(|e| e.to_string())? {
        return Ok(Consent::Given);
    }
    let probe = process::probe(pid).map_err(|e| e.to_string())?;
    let catalog = app.state::<Packages>().catalog();
    let (id, _) = backends(app)?.identify_packaged(&probe, &process::Live(pid), catalog.as_deref()).map_err(|e| e.to_string())?;
    let Some(Profiled::Named { game, online_warning: Some(warning), path, .. }) = id.info.profile else { return Ok(Consent::Given) };
    let started = process::started(pid).map_err(|e| e.to_string())?;
    let state = app.state::<App>();
    // Play asked before it started the game, and Play is still waiting for it.
    let before_play = state.plays.lock().online_answer(&path, std::time::Instant::now());
    let step = {
        let mut answers = state.online.lock();
        answers.forget_closed(|p, s| process::started(p).is_ok_and(|now| now == s));
        if let Some(accepted) = before_play {
            if answers.settle(pid, started, if accepted { Ok(()) } else { Err(started_without_note(&game)) }) {
                applog::line(&format!("online warning: {game} (process {pid}) takes the answer the player gave before Play started it"));
            }
        }
        answers.step(pid, started, by_hand)
    };
    let note = msg!("online.waiting", game = &game);
    match step {
        Step::Go => return Ok(Consent::Given),
        Step::Refused(why) => return Err(why),
        Step::Waiting => return Ok(Consent::Waiting(note)),
        Step::Ask => {}
    }
    state.auto_done.lock().insert(pid, Some(note.clone()));
    applog::line(&format!("online warning: asking the player about {game} (process {pid}) before HeadStart loads into it"));
    let handle = app.clone();
    let named = game.clone();
    let spawned = std::thread::Builder::new()
        .name("online-warning".into())
        .spawn(move || answered(&handle, pid, started, &game, show(&handle, &game, &warning, pid)));
    if let Err(e) = spawned {
        state.online.lock().forget(pid);
        state.auto_done.lock().remove(&pid);
        return Err(msg!("online.not_shown", game = named).because(e));
    }
    Ok(Consent::Waiting(note))
}

/// Acts on the player's answer (`shown`: OK is true) for the process.
fn answered(app: &AppHandle, pid: u32, started: u64, game: &str, shown: Result<bool, String>) {
    let state = app.state::<App>();
    // A process that closed while the warning was up may have passed its id on to another.
    if !process::started(pid).is_ok_and(|now| now == started) {
        applog::line(&format!("online warning: {game} (process {pid}) closed before the player answered"));
        return;
    }
    let answer = match shown {
        Ok(true) => Ok(()),
        Ok(false) => {
            applog::line(&format!("online warning: the player clicked Cancel for {game} (process {pid}); HeadStart leaves it alone until it closes"));
            Err(online_declined(game))
        }
        Err(e) => {
            applog::line(&format!("online warning: the warning for {game} (process {pid}) could not be shown, so HeadStart leaves it alone: {e}"));
            Err(msg!("online.not_shown", game = game).because(e))
        }
    };
    let by_hand = state.online.lock().answer(pid, started, answer.clone());
    let Some(by_hand) = by_hand else {
        applog::line(&format!("online warning: {game} (process {pid}) closed before the player answered"));
        return;
    };
    if let Err(why) = answer {
        state.auto_done.lock().insert(pid, Some(why));
        return;
    }
    applog::line(&format!("online warning: the player clicked OK for {game} (process {pid})"));
    let Some((try_untested, accepted_warning)) = by_hand else {
        // Auto head tracking looks at it again, as after a package download.
        state.auto_done.lock().remove(&pid);
        return;
    };
    let ok = || msg!("online.button.ok");
    let note = match enable_by_hand(app, pid, try_untested, accepted_warning) {
        Ok(Turned::On { .. }) => msg!("online.on", ok = ok()),
        Ok(Turned::Waiting(why)) => why,
        Err(e) => e.within(msg!("online.failed_unsaid", ok = ok()), |why| msg!("online.failed", ok = ok(), why = why)),
    };
    applog::line(&format!("online warning: {game} (process {pid}): {note}"));
    state.auto_done.lock().insert(pid, Some(note));
}

fn started_without_note(game: &str) -> Msg {
    msg!("online.started_without", game = game)
}

/// Keeps for process `pid` of `game`, which Play started without head tracking, that nothing asks
/// about it again in this run.
pub fn started_without(app: &AppHandle, pid: u32, game: &str) -> Result<(), String> {
    let started = process::started(pid).map_err(|e| e.to_string())?;
    if app.state::<App>().online.lock().settle(pid, started, Err(started_without_note(game))) {
        applog::line(&format!("online warning: {game} (process {pid}) was started with Play without head tracking, so nothing loads into this run"));
    }
    Ok(())
}

/// The warning about `game` before Play starts it, a paragraph each, naming Play's buttons as
/// they read in `lang`.
pub fn before_play(game: &str, warning: &OnlineWarning, lang: &Language) -> Vec<Msg> {
    let (with, without) = (msg!("anticheat.warning.start_with").said(lang), msg!("anticheat.warning.start_without").said(lang));
    online_warning(game, warning, &with, &without).into()
}

/// What the warning's OK and Cancel buttons say in `lang`.
fn button_words(lang: &Language) -> (String, String) {
    (msg!("online.button.ok").said(lang), msg!("online.button.cancel").said(lang))
}

/// The warning about `game`, a paragraph each, naming the buttons as they read in `lang`.
fn paragraphs_of(game: &str, warning: &OnlineWarning, lang: &Language) -> Vec<Msg> {
    let (ok, cancel) = button_words(lang);
    online_warning(game, warning, &ok, &cancel).into()
}

/// Shows the warning for `game` in front of it and waits for the player: true for OK.
fn show(app: &AppHandle, game: &str, warning: &OnlineWarning, game_pid: u32) -> Result<bool, String> {
    alert::ask(app, game, Said::Online { paragraphs: paragraphs_of(game, warning, language::shown()) }, game_pid)
}

#[cfg(test)]
mod tests {
    use super::*;
    use headstart_core::locale;

    fn warning(advice: Option<&str>) -> OnlineWarning {
        OnlineWarning::MayBan { why: String::new(), advice: advice.map(str::to_string) }
    }

    #[test]
    fn the_warning_names_its_own_buttons_in_every_language() {
        for lang in locale::languages() {
            let (ok, cancel) = button_words(lang);
            for word in [&ok, &cancel] {
                assert!((1..=14).contains(&word.chars().count()), "{}: {word:?} does not fit a button", lang.code);
            }
            let text: Vec<String> = paragraphs_of("Sonic", &warning(Some("Never play Ranked, not even in a private match.")), lang).iter().map(|p| p.said(lang)).collect();
            let text = text.join("\n\n");
            assert!(text.contains(&ok) && text.contains(&cancel), "{}: {text}", lang.code);
        }
    }

    #[test]
    fn the_english_warning_reads_as_it_always_has() {
        let text: Vec<String> = paragraphs_of("Sonic", &warning(None), locale::english()).iter().map(Msg::to_string).collect();
        assert_eq!(
            text,
            [
                "Sonic may ban players who use outside tools online. Only play offline or on private servers with head tracking.",
                "If you are going to play online, click Cancel, and HeadStart leaves this run of the game alone.",
                "Click OK to turn head tracking on.",
            ]
        );
    }

    #[test]
    fn an_answer_given_before_play_stands_unless_one_was_given_already() {
        let mut a = Answers::default();
        assert!(a.settle(7, 100, Ok(())));
        assert_eq!(a.step(7, 100, None), Step::Go);
        let why = started_without_note("Sonic");
        assert!(!a.settle(7, 100, Err(why.clone())));
        assert_eq!(a.step(7, 100, None), Step::Go, "the first answer stands");
        assert!(a.settle(7, 200, Err(why.clone())));
        assert_eq!(a.step(7, 200, Some((false, false))), Step::Refused(why), "a later process with the id keeps its own");
        assert_eq!(a.step(8, 100, None), Step::Ask);
        assert!(!a.settle(8, 100, Ok(())));
        assert_eq!(a.step(8, 100, None), Step::Waiting, "the warning already up stays up");
    }

    #[test]
    fn the_play_warning_names_plays_buttons() {
        let text: Vec<String> = before_play("Sonic", &warning(None), locale::english()).iter().map(Msg::to_string).collect();
        assert_eq!(text[1], "If you are going to play online, click Start without head tracking, and HeadStart leaves this run of the game alone.");
        assert_eq!(text[2], "Click Start with head tracking to turn head tracking on.");
    }

    #[test]
    fn the_first_load_asks_and_a_second_one_meanwhile_waits() {
        let mut a = Answers::default();
        assert_eq!(a.step(7, 100, None), Step::Ask);
        assert!(a.asking(7));
        assert_eq!(a.step(7, 100, None), Step::Waiting);
        assert_eq!(a.step(8, 100, None), Step::Ask, "another process is asked for itself");
    }

    #[test]
    fn ok_lets_every_later_load_into_that_process_go() {
        let mut a = Answers::default();
        a.step(7, 100, Some((false, false)));
        assert_eq!(a.answer(7, 100, Ok(())), Some(Some((false, false))));
        assert!(!a.asking(7));
        assert_eq!(a.step(7, 100, None), Step::Go);
        assert_eq!(a.step(7, 100, Some((false, true))), Step::Go);
    }

    #[test]
    fn a_load_by_hand_while_auto_inject_asks_is_what_ok_turns_on() {
        let mut a = Answers::default();
        a.step(7, 100, None);
        assert_eq!(a.step(7, 100, Some((false, true))), Step::Waiting);
        assert_eq!(a.step(7, 100, None), Step::Waiting, "Auto head tracking looking again keeps the load by hand");
        assert_eq!(a.answer(7, 100, Ok(())), Some(Some((false, true))));
        let mut auto = Answers::default();
        auto.step(7, 100, None);
        assert_eq!(auto.answer(7, 100, Ok(())), Some(None), "Auto head tracking alone looks again itself");
    }

    #[test]
    fn cancel_is_remembered_for_the_process_until_it_closes() {
        let mut a = Answers::default();
        a.step(7, 100, None);
        a.answer(7, 100, Err(online_declined("Sonic")));
        assert_eq!(a.step(7, 100, Some((false, false))), Step::Refused(online_declined("Sonic")));
        assert_eq!(a.step(7, 100, None), Step::Refused(online_declined("Sonic")), "every later load too: by hand, Play, Auto head tracking");
        assert_eq!(a.answer(7, 100, Ok(())), None, "an answer is given once");
        assert_eq!(a.step(7, 100, None), Step::Refused(online_declined("Sonic")));
        a.forget_closed(|_, _| false);
        assert_eq!(a.step(7, 100, None), Step::Ask, "a closed process's answer is gone");
    }

    #[test]
    fn a_later_process_given_the_same_id_is_asked_again() {
        let mut a = Answers::default();
        a.step(7, 100, None);
        a.answer(7, 100, Err("no".into()));
        assert_eq!(a.step(7, 200, None), Step::Ask);
        assert_eq!(a.answer(7, 100, Ok(())), None, "the old process's answer, arriving late, is not the new one's");
        assert_eq!(a.step(7, 200, None), Step::Waiting);
    }

    #[test]
    fn closed_processes_are_let_go_and_running_ones_kept() {
        let mut a = Answers::default();
        a.step(7, 100, None);
        a.step(8, 100, None);
        a.answer(8, 100, Ok(()));
        a.forget_closed(|pid, _| pid == 8);
        assert_eq!(a.step(8, 100, None), Step::Go);
        assert_eq!(a.step(7, 100, None), Step::Ask);
    }
}
