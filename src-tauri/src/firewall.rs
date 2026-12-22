// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! What Windows Firewall does to a tracker on another device, for the Tracker page, and
//! headstart-cli run as administrator to let it through.

use headstart_core::locale::Msg;
use headstart_firewall::Verdict;
use serde::Serialize;
use tauri::{AppHandle, Manager};

#[cfg(windows)]
use crate::applog;
use crate::App;

#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
#[serde(tag = "state", rename_all = "snake_case")]
pub enum FirewallView {
    Open,
    Closed,
    Rule { name: String },
    AllBlocked,
    Managed,
}

impl From<Verdict> for FirewallView {
    fn from(v: Verdict) -> Self {
        match v {
            Verdict::Open => FirewallView::Open,
            Verdict::Closed => FirewallView::Closed,
            Verdict::Rule { name } => FirewallView::Rule { name },
            Verdict::AllBlocked => FirewallView::AllBlocked,
            Verdict::Managed => FirewallView::Managed,
        }
    }
}

#[cfg(windows)]
fn look(app: &AppHandle) -> Result<FirewallView, Msg> {
    let port = app.state::<App>().tracker.lock().port;
    let exe = std::env::current_exe().map_err(|e| e.to_string())?;
    let view = match headstart_firewall::look(&exe, port) {
        Ok(verdict) => verdict.into(),
        // With Windows Firewall's service stopped there are no rules to read. Nothing here says
        // it is in a tracker's way, so the page has nothing to show.
        Err(e) => {
            applog::line_when_changed("firewall", &format!("Windows Firewall could not be read: {e}"));
            return Ok(FirewallView::Open);
        }
    };
    applog::line_when_changed("firewall", &format!("Windows Firewall, for a tracker on another device on UDP port {port}: {view:?}"));
    Ok(view)
}

#[cfg(not(windows))]
fn look(_app: &AppHandle) -> Result<FirewallView, Msg> {
    Ok(Verdict::Open.into())
}

/// Asked by the Tracker page while nothing arrives.
#[tauri::command]
pub async fn firewall_state(app: AppHandle) -> Result<FirewallView, Msg> {
    tauri::async_runtime::spawn_blocking(move || {
        app.state::<App>().ready()?;
        look(&app)
    })
    .await
    .map_err(|e| e.to_string())?
}

/// Lets HeadStart receive through Windows Firewall, which asks for an administrator's permission,
/// and says how the firewall stands then.
#[cfg(windows)]
#[tauri::command]
pub async fn allow_through_firewall(app: AppHandle) -> Result<FirewallView, Msg> {
    tauri::async_runtime::spawn_blocking(move || {
        app.state::<App>().ready()?;
        let cli = app.path().resolve("headstart-cli.exe", tauri::path::BaseDirectory::Resource).map_err(|e| e.to_string())?;
        match allowed(crate::elevate::run(&cli, "firewall-allow")) {
            Ok(()) => applog::line("HeadStart was let through Windows Firewall"),
            Err(e) => {
                applog::line(&format!("HeadStart was not let through Windows Firewall: {e}"));
                return Err(e);
            }
        }
        look(&app)
    })
    .await
    .map_err(|e| e.to_string())?
}

#[cfg(not(windows))]
#[tauri::command]
pub async fn allow_through_firewall(app: AppHandle) -> Result<FirewallView, Msg> {
    look(&app)
}

/// What came of `headstart-cli firewall-allow`, whose exit code is why Windows refused.
#[cfg(windows)]
fn allowed(ended: std::io::Result<u32>) -> Result<(), Msg> {
    use headstart_core::msg;
    use windows_sys::Win32::Foundation::ERROR_CANCELLED;
    match ended {
        Ok(0) => Ok(()),
        Ok(code) => Err(windows_core::Error::from(windows_core::HRESULT(code as i32)).to_string().into()),
        Err(e) if e.raw_os_error() == Some(ERROR_CANCELLED as i32) => Err(msg!("tracker.firewall.prompt_closed")),
        Err(e) => Err(e.to_string().into()),
    }
}

#[cfg(all(test, windows))]
mod tests {
    use super::*;

    #[test]
    fn a_refused_prompt_and_windows_own_refusal_read_differently() {
        assert_eq!(allowed(Ok(0)), Ok(()));
        assert_eq!(allowed(Err(std::io::Error::from_raw_os_error(1223))).unwrap_err().key, "tracker.firewall.prompt_closed");
        let denied = allowed(Ok(0x8007_0005)).unwrap_err().to_string();
        assert!(denied.contains("0x80070005"), "{denied}");
    }

    #[test]
    fn the_page_is_told_which_rule() {
        let view: FirewallView = Verdict::Rule { name: "Mine".into() }.into();
        assert_eq!(serde_json::to_string(&view).unwrap(), r#"{"state":"rule","name":"Mine"}"#);
        assert_eq!(serde_json::to_string(&FirewallView::AllBlocked).unwrap(), r#"{"state":"all_blocked"}"#);
    }
}
