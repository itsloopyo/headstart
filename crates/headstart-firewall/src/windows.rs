// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Windows Firewall through its COM interface. Reading takes no rights; a rule takes an
//! administrator.

use std::path::Path;

use windows::Win32::Foundation::VARIANT_TRUE;
use windows::Win32::NetworkManagement::WindowsFirewall::{
    INetFwPolicy2, INetFwRule, INetFwRule3, INetFwRules, NetFwPolicy2, NetFwRule, NET_FW_ACTION_ALLOW, NET_FW_ACTION_BLOCK, NET_FW_MODIFY_STATE_GP_OVERRIDE, NET_FW_PROFILE2_ALL,
    NET_FW_PROFILE2_DOMAIN, NET_FW_PROFILE2_PRIVATE, NET_FW_PROFILE2_PUBLIC, NET_FW_RULE_DIR_IN,
};
use windows::Win32::System::Com::{CoCreateInstance, CoInitializeEx, CoUninitialize, IDispatch, CLSCTX_INPROC_SERVER, COINIT_MULTITHREADED};
use windows::Win32::System::Environment::ExpandEnvironmentStringsW;
use windows::Win32::System::Ole::IEnumVARIANT;
use windows::Win32::System::Variant::VARIANT;
use windows_core::{Interface, Result, BSTR, HSTRING};

use crate::verdict::{verdict, For, Profile, Rule, Verdict};

pub use windows_core::Error;

const RULE: &str = "HeadStart head tracking";
const UDP: i32 = 17;
const ANY_PROTOCOL: i32 = 256;

/// Runs `f` on a thread of its own with COM started.
fn with_com<T: Send>(f: impl FnOnce() -> Result<T> + Send) -> Result<T> {
    std::thread::scope(|s| {
        s.spawn(|| {
            // SAFETY: COM is let go on the thread that took it, once everything `f` made is dropped.
            unsafe { CoInitializeEx(None, COINIT_MULTITHREADED) }.ok()?;
            let result = f();
            unsafe { CoUninitialize() };
            result
        })
        .join()
        .expect("the firewall thread does not panic")
    })
}

fn policy() -> Result<INetFwPolicy2> {
    // SAFETY: COM is started (`with_com`).
    unsafe { CoCreateInstance(&NetFwPolicy2, None, CLSCTX_INPROC_SERVER) }
}

/// Every rule in the local firewall, in and out.
fn every_rule(rules: &INetFwRules) -> Result<Vec<INetFwRule>> {
    let mut all = Vec::new();
    // SAFETY: `Next` writes at most as many variants as the slice holds and says how many; each is
    // dropped as one.
    unsafe {
        let each: IEnumVARIANT = rules._NewEnum()?.cast()?;
        loop {
            let mut batch: [VARIANT; 64] = std::array::from_fn(|_| VARIANT::default());
            let mut got = 0;
            each.Next(&mut batch, &mut got).ok()?;
            for one in &batch[..got as usize] {
                all.push(IDispatch::try_from(one)?.cast()?);
            }
            if (got as usize) < batch.len() {
                return Ok(all);
            }
        }
    }
}

/// `path` as the firewall compares it: a rule may hold %ProgramFiles% and any letter case.
fn same_program(rule: &BSTR, exe: &str) -> bool {
    let text = HSTRING::from(rule.to_string());
    let mut full = [0u16; 1024];
    // SAFETY: writes at most `full`.
    let len = unsafe { ExpandEnvironmentStringsW(&text, Some(&mut full)) } as usize;
    let rule = if (1..=full.len()).contains(&len) { String::from_utf16_lossy(&full[..len - 1]) } else { text.to_string_lossy() };
    rule.to_lowercase() == exe.to_lowercase()
}

/// The program's own path with links followed, as Windows tells the firewall.
fn real_path(exe: &Path) -> Result<String> {
    let real = std::fs::canonicalize(exe)?;
    let text = real.to_string_lossy();
    Ok(match text.strip_prefix(r"\\?\") {
        Some(rest) => rest.strip_prefix(r"UNC\").map_or_else(|| rest.to_string(), |share| format!(r"\\{share}")),
        None => text.into_owned(),
    })
}

/// `rule` as far as it decides what reaches `exe` over UDP.
fn read(rule: &INetFwRule, exe: &str) -> Result<Option<Rule>> {
    // SAFETY: plain getters.
    unsafe {
        if rule.Direction()? != NET_FW_RULE_DIR_IN || rule.Enabled()? != VARIANT_TRUE || !matches!(rule.Protocol()?, UDP | ANY_PROTOCOL) {
            return Ok(None);
        }
        let app = rule.ApplicationName()?;
        let program = match app.is_empty() {
            true => For::EveryProgram,
            false if same_program(&app, exe) => For::HeadStart,
            false => return Ok(None),
        };
        // A rule for a service or a Store app has no say over a plain program. Windows 11 gives a
        // Store app's rule an owner and no package id, so it looks like one for every program.
        let more: INetFwRule3 = rule.cast()?;
        if !rule.ServiceName()?.is_empty() || !more.LocalAppPackageId()?.is_empty() || !more.LocalUserOwner()?.is_empty() {
            return Ok(None);
        }
        let blocks = rule.Action()? == NET_FW_ACTION_BLOCK;
        // "Allow the connection if it is secure" wants IPsec, which a tracker does not speak.
        if !blocks && more.SecureFlags()? != 0 {
            return Ok(None);
        }
        let name = rule.Name()?.to_string();
        let wide = |addresses: BSTR| matches!(addresses.to_string().as_str(), "" | "*" | "LocalSubnet");
        Ok(Some(Rule {
            blocks,
            from_prompt: from_prompt(rule, program, &name)?,
            program,
            profiles: rule.Profiles()?,
            ports: rule.LocalPorts()?.to_string(),
            narrow: !wide(rule.RemoteAddresses()?)
                || !wide(rule.LocalAddresses()?)
                || !matches!(rule.RemotePorts()?.to_string().as_str(), "" | "*")
                || rule.InterfaceTypes()? != "All"
                || !rule.Interfaces()?.is_empty(),
            name,
        }))
    }
}

/// Windows' prompt describes the rules it makes with their own name and gives them every port. In
/// the registry their keys say "Query User" as well, which this interface does not show: of 112
/// blocks on a PC, the 101 with that key were exactly those described with their name.
fn from_prompt(rule: &INetFwRule, program: For, name: &str) -> Result<bool> {
    // SAFETY: plain getters.
    unsafe { Ok(program == For::HeadStart && rule.Protocol()? == UDP && !name.is_empty() && rule.Description()? == name && rule.LocalPorts()? == "*") }
}

/// What stands between a tracker on another device and `exe` on UDP `port`.
pub fn look(exe: &Path, port: u16) -> Result<Verdict> {
    let exe = real_path(exe)?;
    with_com(move || {
        let policy = policy()?;
        // SAFETY: plain getters.
        unsafe {
            let in_use = policy.CurrentProfileTypes()?;
            let mut profiles = Vec::new();
            for kind in [NET_FW_PROFILE2_DOMAIN, NET_FW_PROFILE2_PRIVATE, NET_FW_PROFILE2_PUBLIC] {
                if in_use & kind.0 != 0 && policy.get_FirewallEnabled(kind)? == VARIANT_TRUE {
                    profiles.push(Profile {
                        bit: kind.0,
                        blocks_all: policy.get_BlockAllInboundTraffic(kind)? == VARIANT_TRUE,
                        allows_by_default: policy.get_DefaultInboundAction(kind)? == NET_FW_ACTION_ALLOW,
                    });
                }
            }
            let mut rules = Vec::new();
            for rule in every_rule(&policy.Rules()?)? {
                rules.extend(read(&rule, &exe)?);
            }
            let managed = policy.LocalPolicyModifyState()? == NET_FW_MODIFY_STATE_GP_OVERRIDE;
            Ok(verdict(&profiles, &rules, managed, port))
        }
    })
}

/// Also true of a rule [`delete`] renamed and could not delete.
fn is_ours(rule: &INetFwRule, exe: &str) -> Result<bool> {
    // SAFETY: plain getters.
    unsafe { Ok(rule.Name()?.to_string().starts_with(RULE) && same_program(&rule.ApplicationName()?, exe)) }
}

/// Deletes `rule` and no other: the interface deletes by name alone, and names repeat.
fn delete(rules: &INetFwRules, rule: &INetFwRule, n: usize) -> Result<()> {
    let name = BSTR::from(format!("{RULE} (being removed {}-{n})", std::process::id()));
    // SAFETY: the name lives through both calls.
    unsafe {
        rule.SetName(&name)?;
        rules.Remove(&name)
    }
}

/// Lets `exe` receive UDP on any port and network, and takes out the blocks Windows' own prompt
/// made for it. A block someone made stays. Run as administrator.
pub fn allow(exe: &Path) -> Result<()> {
    let exe = real_path(exe)?;
    with_com(move || {
        // SAFETY: every string lives through its call.
        unsafe {
            let rules = policy()?.Rules()?;
            for (n, rule) in every_rule(&rules)?.iter().enumerate() {
                let blocked_by_prompt = || Ok::<_, Error>(read(rule, &exe)?.is_some_and(|r| r.blocks && r.from_prompt));
                if is_ours(rule, &exe)? || blocked_by_prompt()? {
                    delete(&rules, rule, n)?;
                }
            }
            let rule: INetFwRule = CoCreateInstance(&NetFwRule, None, CLSCTX_INPROC_SERVER)?;
            rule.SetName(&BSTR::from(RULE))?;
            rule.SetDescription(&BSTR::from("Lets a tracker on another device, such as a phone, send head tracking to HeadStart."))?;
            rule.SetApplicationName(&BSTR::from(exe.as_str()))?;
            rule.SetProtocol(UDP)?;
            rule.SetDirection(NET_FW_RULE_DIR_IN)?;
            rule.SetAction(NET_FW_ACTION_ALLOW)?;
            rule.SetProfiles(NET_FW_PROFILE2_ALL.0)?;
            rule.SetEnabled(VARIANT_TRUE)?;
            rules.Add(&rule)
        }
    })
}

/// Whether the rule [`allow`] makes for `exe` is there.
pub fn has_rule(exe: &Path) -> Result<bool> {
    let exe = real_path(exe)?;
    with_com(move || {
        // SAFETY: COM is started.
        for rule in every_rule(&unsafe { policy()?.Rules() }?)? {
            if is_ours(&rule, &exe)? {
                return Ok(true);
            }
        }
        Ok(false)
    })
}

/// Takes out the rule [`allow`] makes for `exe`. Run as administrator.
pub fn remove(exe: &Path) -> Result<()> {
    let exe = real_path(exe)?;
    with_com(move || {
        // SAFETY: COM is started.
        let rules = unsafe { policy()?.Rules() }?;
        for (n, rule) in every_rule(&rules)?.iter().enumerate() {
            if is_ours(rule, &exe)? {
                delete(&rules, rule, n)?;
            }
        }
        Ok(())
    })
}

#[cfg(test)]
mod tests {
    use windows::Win32::Foundation::VARIANT_FALSE;
    use windows::Win32::NetworkManagement::WindowsFirewall::{NET_FW_AUTHENTICATE_NO_ENCAPSULATION, NET_FW_RULE_DIR_OUT};

    use super::*;

    #[test]
    fn this_pcs_firewall_reads_without_an_administrator() {
        let exe = std::env::current_exe().unwrap();
        look(&exe, 4242).unwrap();
        assert!(!has_rule(&exe).unwrap());
    }

    #[test]
    fn a_rules_program_is_found_however_it_is_written() {
        let windows = std::env::var("SystemRoot").unwrap();
        assert!(same_program(&BSTR::from(r"%SystemRoot%\Explorer.EXE"), &format!(r"{windows}\explorer.exe")));
        assert!(!same_program(&BSTR::from(r"%SystemRoot%\explorer.exe"), r"D:\explorer.exe"));
    }

    /// What `read` makes of a rule for `app` on UDP, changed by `change` and never added to the firewall.
    fn read_rule(app: &str, change: impl FnOnce(&INetFwRule3) -> Result<()> + Send) -> Option<Rule> {
        with_com(|| unsafe {
            let rule: INetFwRule3 = CoCreateInstance(&NetFwRule, None, CLSCTX_INPROC_SERVER)?;
            rule.SetName(&BSTR::from("HeadStart"))?;
            if !app.is_empty() {
                rule.SetApplicationName(&BSTR::from(app))?;
            }
            rule.SetProtocol(UDP)?;
            rule.SetAction(NET_FW_ACTION_ALLOW)?;
            rule.SetEnabled(VARIANT_TRUE)?;
            change(&rule)?;
            read(&rule.cast()?, r"C:\HeadStart\headstart.exe")
        })
        .unwrap()
    }

    #[test]
    fn a_store_apps_rule_is_not_one_for_every_program() {
        assert_eq!(read_rule("", |_| Ok(())).unwrap().program, For::EveryProgram);
        assert!(read_rule("", |r| unsafe { r.SetLocalUserOwner(&BSTR::from("S-1-5-18")) }).is_none());
    }

    #[test]
    fn only_rules_that_decide_for_a_tracker_are_read() {
        const OURS: &str = r"c:\headstart\HeadStart.exe";
        let plain = read_rule(OURS, |_| Ok(())).unwrap();
        assert_eq!((plain.program, plain.blocks, plain.from_prompt, plain.narrow), (For::HeadStart, false, false, false));
        assert!(read_rule(r"C:\Other\other.exe", |_| Ok(())).is_none());
        assert!(read_rule(OURS, |r| unsafe { r.SetProtocol(6) }).is_none());
        assert!(read_rule(OURS, |r| unsafe { r.SetEnabled(VARIANT_FALSE) }).is_none());
        assert!(read_rule(OURS, |r| unsafe { r.SetDirection(NET_FW_RULE_DIR_OUT) }).is_none());
        assert!(read_rule(OURS, |r| unsafe { r.SetSecureFlags(NET_FW_AUTHENTICATE_NO_ENCAPSULATION.0) }).is_none());
        assert!(read_rule(OURS, |r| unsafe { r.SetRemoteAddresses(&BSTR::from("10.0.0.1")) }).unwrap().narrow);
        let prompt = read_rule(OURS, |r| unsafe {
            r.SetAction(NET_FW_ACTION_BLOCK)?;
            r.SetDescription(&BSTR::from("HeadStart"))
        });
        assert!(prompt.is_some_and(|r| r.blocks && r.from_prompt));
        let made = read_rule(OURS, |r| unsafe { r.SetAction(NET_FW_ACTION_BLOCK) });
        assert!(made.is_some_and(|r| r.blocks && !r.from_prompt));
    }

    #[test]
    fn a_programs_path_is_written_as_the_firewall_has_it() {
        let exe = std::env::current_exe().unwrap();
        let real = real_path(&exe).unwrap();
        assert!(!real.starts_with(r"\\?\"));
        assert!(Path::new(&real).is_file());
        assert!(real_path(Path::new(r"C:\no\such\headstart.exe")).is_err());
    }

    /// Changes this PC's firewall for the test's own exe, and puts it back. As administrator:
    /// cargo test -p headstart-firewall -- --ignored
    #[test]
    #[ignore = "needs an administrator"]
    fn allowing_takes_out_the_prompts_blocks_and_leaves_others() {
        let exe = std::env::current_exe().unwrap();
        let path = real_path(&exe).unwrap();
        let block = |name: &'static str, description: &'static str| {
            let path = path.clone();
            with_com(move || unsafe {
                let rule: INetFwRule = CoCreateInstance(&NetFwRule, None, CLSCTX_INPROC_SERVER)?;
                rule.SetName(&BSTR::from(name))?;
                rule.SetDescription(&BSTR::from(description))?;
                rule.SetApplicationName(&BSTR::from(path.as_str()))?;
                rule.SetProtocol(UDP)?;
                rule.SetAction(NET_FW_ACTION_BLOCK)?;
                rule.SetEnabled(VARIANT_TRUE)?;
                policy()?.Rules()?.Add(&rule)
            })
            .unwrap()
        };
        let there = || {
            let path = path.clone();
            with_com(move || {
                let mut names = Vec::new();
                for rule in every_rule(&unsafe { policy()?.Rules() }?)? {
                    if same_program(&unsafe { rule.ApplicationName() }?, &path) {
                        names.push(unsafe { rule.Name() }?.to_string());
                    }
                }
                names.sort();
                Ok(names)
            })
            .unwrap()
        };
        block("headstart-test", "headstart-test");
        block("headstart-test", "made by hand");
        allow(&exe).unwrap();
        allow(&exe).unwrap();
        let after = there();
        let had = has_rule(&exe).unwrap();
        remove(&exe).unwrap();
        let left = there();
        with_com(|| unsafe { policy()?.Rules()?.Remove(&BSTR::from("headstart-test")) }).unwrap();
        assert_eq!(after, [RULE, "headstart-test"], "one rule of ours, and the block someone made");
        assert!(had);
        assert_eq!(left, ["headstart-test"]);
        assert!(there().is_empty());
    }
}
