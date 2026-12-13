// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The command line: the arguments a command reads, and the two ways a command fails.

use headstart_core::Error;

#[derive(Debug)]
pub struct Usage(pub String);

pub enum Failure {
    Usage(String),
    Core(Error),
    /// HeadStart Camera could not be set up or taken out.
    Camera(String),
    /// Windows Firewall could not be read or changed.
    #[cfg(windows)]
    Firewall(headstart_firewall::Error),
}

impl From<Error> for Failure {
    fn from(e: Error) -> Self {
        Failure::Core(e)
    }
}

impl From<Usage> for Failure {
    fn from(u: Usage) -> Self {
        Failure::Usage(u.0)
    }
}

pub struct Args {
    pub json: bool,
    pub command: String,
    pub rest: Vec<String>,
}

pub fn parse_args(raw: Vec<String>) -> Result<Args, Usage> {
    let mut json = false;
    let mut rest = Vec::new();
    for a in raw {
        if a == "--json" {
            json = true;
        } else {
            rest.push(a);
        }
    }
    if rest.is_empty() {
        return Err(Usage("no command given; run 'headstart-cli help'".into()));
    }
    let command = rest.remove(0);
    Ok(Args { json, command, rest })
}

pub fn pid(rest: &[String], command: &str) -> Result<u32, Usage> {
    rest.first()
        .filter(|a| !a.starts_with("--"))
        .ok_or_else(|| Usage(format!("'{command}' needs a process id; 'headstart-cli list' shows them")))?
        .parse()
        .map_err(|_| Usage(format!("'{}' is not a process id", rest[0])))
}

pub fn option<'a>(rest: &'a [String], name: &str) -> Result<Option<&'a str>, Usage> {
    match rest.iter().position(|a| a == name) {
        None => Ok(None),
        Some(i) => rest.get(i + 1).map(|s| Some(s.as_str())).ok_or_else(|| Usage(format!("{name} needs a value"))),
    }
}

pub fn port(rest: &[String]) -> Result<Option<u16>, Usage> {
    option(rest, "--port")?
        .map(|v| v.parse::<u16>().ok().filter(|p| *p != 0).ok_or_else(|| Usage(format!("--port {v} is not a port (1 to 65535)"))))
        .transpose()
}

pub fn reject_unknown(rest: &[String], positional: usize, valued: &[&str]) -> Result<(), Usage> {
    let mut i = positional;
    while i < rest.len() {
        if valued.contains(&rest[i].as_str()) {
            i += 2;
        } else {
            return Err(Usage(format!("unexpected argument '{}'", rest[i])));
        }
    }
    Ok(())
}

/// Whether `flag` was given, and the arguments without it.
pub fn take_flag(rest: &[String], flag: &str) -> (bool, Vec<String>) {
    (rest.iter().any(|a| a == flag), rest.iter().filter(|a| *a != flag).cloned().collect())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn args(s: &str) -> Vec<String> {
        s.split_whitespace().map(String::from).collect()
    }

    #[test]
    fn json_flag_is_taken_from_anywhere() {
        let a = parse_args(args("inject 12 --json --port 5000")).unwrap();
        assert!(a.json);
        assert_eq!(a.command, "inject");
        assert_eq!(a.rest, args("12 --port 5000"));
    }

    #[test]
    fn options_and_ports() {
        let rest = args("12 --port 5000 --dll C:\\x.dll");
        assert_eq!(pid(&rest, "inject").unwrap(), 12);
        assert_eq!(port(&rest).unwrap(), Some(5000));
        assert_eq!(option(&rest, "--dll").unwrap(), Some("C:\\x.dll"));
        assert!(reject_unknown(&rest, 1, &["--dll", "--port"]).is_ok());
    }

    #[test]
    fn bad_arguments_are_usage_errors() {
        assert!(port(&args("--port 0")).is_err());
        assert!(port(&args("--port 70000")).is_err());
        assert!(option(&args("--dll"), "--dll").is_err());
        assert!(pid(&args("--port 1"), "scan").is_err());
        assert!(pid(&args("abc"), "scan").is_err());
        assert!(reject_unknown(&args("12 --force"), 1, &[]).is_err());
        assert!(parse_args(args("--json")).is_err());
    }
}
