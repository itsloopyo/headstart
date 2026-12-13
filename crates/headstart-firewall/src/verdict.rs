// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! What the firewall's settings and rules add up to for one UDP port.

/// What stands between a tracker on another device and HeadStart.
#[derive(Debug, Clone, PartialEq, Eq)]
pub enum Verdict {
    Open,
    /// No rule lets HeadStart receive, or Windows' own prompt was answered with a no. Our rule
    /// puts it right.
    Closed,
    /// A rule someone made blocks HeadStart, which outranks any rule that allows it.
    Rule { name: String },
    /// The firewall blocks all incoming connections, whatever the rules say.
    AllBlocked,
    /// Group policy keeps this PC's own rules from working, and its rules are not among those read.
    Managed,
}

/// One of the firewall's profiles (domain, private, public) that a network is using now.
#[derive(Debug, Clone)]
#[cfg_attr(not(windows), allow(dead_code))]
pub struct Profile {
    /// Its bit in [`Rule::profiles`].
    pub bit: i32,
    pub blocks_all: bool,
    /// What no rule speaks for is let in.
    pub allows_by_default: bool,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
#[cfg_attr(not(windows), allow(dead_code))]
pub enum For {
    HeadStart,
    EveryProgram,
}

/// A turned-on inbound rule that speaks of UDP and of HeadStart.
#[derive(Debug, Clone)]
#[cfg_attr(not(windows), allow(dead_code))]
pub struct Rule {
    pub name: String,
    pub program: For,
    pub blocks: bool,
    /// Windows' own prompt made it.
    pub from_prompt: bool,
    pub profiles: i32,
    /// As the firewall writes them: "4242,5000-5010", "*" or nothing for every port.
    pub ports: String,
    /// It holds only for some addresses or network adapters.
    pub narrow: bool,
}

impl Rule {
    /// A narrow rule is no proof of a block, nor of a way in for every program. HeadStart's own
    /// allow may be as narrow as the player made it.
    fn speaks_for(&self, port: u16) -> bool {
        has_port(&self.ports, port) && (!self.narrow || (self.program == For::HeadStart && !self.blocks))
    }
}

fn has_port(ports: &str, port: u16) -> bool {
    ports.is_empty()
        || ports.split(',').map(str::trim).any(|one| match one.split_once('-') {
            _ if one == "*" => true,
            Some((low, high)) => matches!((low.trim().parse::<u16>(), high.trim().parse::<u16>()), (Ok(low), Ok(high)) if (low..=high).contains(&port)),
            // "RPC" and the firewall's other names are ports of services.
            None => one.parse() == Ok(port),
        })
}

/// `profiles` are those in use with their firewall on. One that keeps a tracker out is enough:
/// which of them the tracker's network is on is not known.
#[cfg_attr(not(windows), allow(dead_code))]
pub fn verdict(profiles: &[Profile], rules: &[Rule], managed: bool, port: u16) -> Verdict {
    if profiles.iter().any(|p| p.blocks_all) {
        return Verdict::AllBlocked;
    }
    if managed && !profiles.is_empty() {
        return Verdict::Managed;
    }
    let mut closed = false;
    for p in profiles {
        let rules = || rules.iter().filter(|r| r.profiles & p.bit != 0 && r.speaks_for(port));
        if let Some(r) = rules().find(|r| r.blocks && !r.from_prompt) {
            return Verdict::Rule { name: r.name.clone() };
        }
        closed |= rules().any(|r| r.blocks) || !(p.allows_by_default || rules().any(|r| !r.blocks));
    }
    if closed {
        Verdict::Closed
    } else {
        Verdict::Open
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const PRIVATE: i32 = 2;
    const PUBLIC: i32 = 4;
    const ALL: i32 = i32::MAX;

    fn profile(bit: i32) -> Profile {
        Profile { bit, blocks_all: false, allows_by_default: false }
    }

    fn allow() -> Rule {
        Rule { name: "HeadStart".into(), program: For::HeadStart, blocks: false, from_prompt: false, profiles: ALL, ports: "*".into(), narrow: false }
    }

    fn prompt_block() -> Rule {
        Rule { blocks: true, from_prompt: true, ..allow() }
    }

    fn on(bit: i32, rules: &[Rule]) -> Verdict {
        verdict(&[profile(bit)], rules, false, 4242)
    }

    #[test]
    fn a_rule_for_headstart_holds_for_every_port() {
        for port in [4242, 4249, 5555, 65535] {
            assert_eq!(verdict(&[profile(PRIVATE)], &[allow()], false, port), Verdict::Open);
        }
        assert_eq!(on(PRIVATE, &[]), Verdict::Closed, "the prompt was never answered");
    }

    #[test]
    fn a_rule_for_ports_holds_only_for_those() {
        let ports = |ports: &str| Rule { program: For::EveryProgram, ports: ports.into(), ..allow() };
        let at = |rule: &Rule, port| verdict(&[profile(PRIVATE)], std::slice::from_ref(rule), false, port);
        let lopari = ports("4242-4245");
        assert_eq!(at(&lopari, 4242), Verdict::Open);
        assert_eq!(at(&lopari, 4245), Verdict::Open);
        assert_eq!(at(&lopari, 5555), Verdict::Closed, "the player moved HeadStart to another port");
        assert_eq!(at(&ports("80, 5000-5010,4242"), 4242), Verdict::Open);
        assert_eq!(at(&ports("80,5000-5010"), 4242), Verdict::Closed);
        assert_eq!(at(&ports("RPC"), 4242), Verdict::Closed);
        assert_eq!(at(&ports(""), 4242), Verdict::Open, "a rule for every protocol names no ports");
    }

    #[test]
    fn a_block_outranks_an_allow_beside_it() {
        assert_eq!(on(PRIVATE, &[allow(), prompt_block()]), Verdict::Closed);
        let made = Rule { from_prompt: false, name: "No trackers".into(), ..prompt_block() };
        assert_eq!(on(PRIVATE, &[allow(), prompt_block(), made.clone()]), Verdict::Rule { name: "No trackers".into() });
        assert_eq!(on(PRIVATE, &[allow(), Rule { program: For::EveryProgram, ports: "4242".into(), ..made }]), Verdict::Rule { name: "No trackers".into() });
    }

    #[test]
    fn only_the_networks_in_use_count() {
        // What ticking only private networks in Windows' prompt leaves.
        let rules = [Rule { profiles: PRIVATE, ..allow() }, Rule { profiles: PUBLIC, ..prompt_block() }];
        assert_eq!(on(PRIVATE, &rules), Verdict::Open);
        assert_eq!(on(PUBLIC, &rules), Verdict::Closed);
        assert_eq!(verdict(&[profile(PRIVATE), profile(PUBLIC)], &rules, false, 4242), Verdict::Closed, "the tracker may be on either");
        assert_eq!(verdict(&[], &rules, false, 4242), Verdict::Open, "the firewall is off");
    }

    #[test]
    fn a_narrow_rule_is_proof_only_of_what_the_player_allowed() {
        assert_eq!(on(PRIVATE, &[Rule { narrow: true, ..allow() }]), Verdict::Open);
        assert_eq!(on(PRIVATE, &[Rule { narrow: true, program: For::EveryProgram, ..allow() }]), Verdict::Closed);
        assert_eq!(on(PRIVATE, &[allow(), Rule { narrow: true, from_prompt: false, ..prompt_block() }]), Verdict::Open);
    }

    #[test]
    fn the_firewalls_own_settings_come_before_its_rules() {
        assert_eq!(verdict(&[Profile { blocks_all: true, ..profile(PUBLIC) }], &[allow()], false, 4242), Verdict::AllBlocked);
        let open = Profile { allows_by_default: true, ..profile(PRIVATE) };
        assert_eq!(verdict(&[open.clone()], &[], false, 4242), Verdict::Open);
        assert_eq!(verdict(&[open], &[prompt_block()], false, 4242), Verdict::Closed);
    }

    #[test]
    fn under_group_policy_this_pcs_rules_prove_nothing() {
        assert_eq!(verdict(&[profile(1)], &[], true, 4242), Verdict::Managed);
        assert_eq!(verdict(&[profile(1)], &[allow()], true, 4242), Verdict::Managed);
        assert_eq!(verdict(&[], &[], true, 4242), Verdict::Open, "the firewall is off");
    }
}
