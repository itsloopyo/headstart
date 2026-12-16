// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Loads a package's Java agent into a Java game's own Linux build, through the attach mechanism
//! the JVM itself has (as jcmd uses it): no Wine, and nothing of Headstart's but the package in the
//! game. What the Java backend does with an order on Windows (native/java/src/agent.cpp) is done
//! here from outside, and logged where that backend would log it.

use std::io::{Read, Write};
use std::os::unix::net::UnixStream;
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use crate::game_files::{Known, Place};
use crate::package::order::{write_new, JavaAgentOrder, Order};
use crate::process;
use crate::{sandbox, Error};

/// How long the JVM may take to open its attach socket.
const SOCKET_TIMEOUT: Duration = Duration::from_secs(10);
/// How long an agent may take to start: Project Zomboid's takes 7 s.
const LOAD_TIMEOUT_SECS: u32 = 60;

fn io(what: impl Into<String>) -> impl FnOnce(std::io::Error) -> Error {
    let what = what.into();
    move |source| Error::Io { what, source }
}

/// The jar that sets an agent's properties, beside the Java backend.
fn properties_jar(dll: &Path) -> Result<PathBuf, Error> {
    let jar = dll.with_file_name("host").join("UniversalHeadTracking.Java.Agent.jar");
    if !jar.is_file() {
        return Err(Error::Invalid(format!("{} is missing", jar.display())));
    }
    Ok(jar)
}

/// Refuses what `inject` would refuse before it touches the game.
pub fn check(pid: u32, dll: &Path) -> Result<(), Error> {
    if super::inject::is_loaded(pid, dll)? {
        return Err(Error::AlreadyLoaded { pid, dll: dll.display().to_string() });
    }
    if dll.file_name().is_none_or(|n| n != process::JAVA_BACKEND) {
        return Err(Error::Invalid(format!("process {pid} is a Linux Java game, which takes a package's Java agent and no {}", dll.display())));
    }
    if let Some(sandbox) = sandbox::of(pid)? {
        sandbox::check(pid, &sandbox)?;
    }
    properties_jar(dll).map(|_| ())
}

/// Loads the package the order left for `pid` names.
pub fn inject(pid: u32, dll: &Path) -> Result<(), Error> {
    check(pid, dll)?;
    let visible = match sandbox::of(pid)? {
        Some(sandbox) => {
            sandbox::link(pid, &sandbox)?;
            sandbox::backend(pid, dll)?
        }
        None => dll.to_path_buf(),
    };
    let place = Place::for_dll(dll, Known::for_game(pid)?)?;
    let path = place.order(process::file_pid(pid)?);
    let text = std::fs::read_to_string(&path).map_err(|e| match e.kind() {
        std::io::ErrorKind::NotFound => Error::Invalid("this is the game's Linux version, and HeadStart has no package for it".into()),
        _ => io(format!("reading {}", path.display()))(e),
    })?;
    let order: Order = toml::from_str(&text).map_err(|e| Error::Invalid(format!("{}: {e}", path.display())))?;
    if order.process_started != process::started(pid)? {
        return Err(Error::Invalid(format!("process {pid} is no longer the game HeadStart was turning on")));
    }
    let Some(agent) = &order.java_agent else { return Err(Error::Invalid(format!("the package {} has no Java agent", order.id))) };

    let exe = process::exe_path(pid)?;
    let log = place.log(&exe, None)?;
    let mut log = write_new(&log).map_err(io(format!("writing {}", log.display())))?;
    let mut say = |line: String| writeln!(log, "[{}] {line}", clock()).map_err(io("writing the game's log"));
    say(format!("backend: Java, {} on Linux", exe.display()))?;
    say(format!("agent: {} {} from {}", order.id, order.version, order.package.display()))?;
    let properties = path.with_extension("properties");
    let began = Instant::now();
    let result = load(pid, &visible, agent, &properties);
    let _ = std::fs::remove_file(&properties);
    match result {
        Ok(()) => {
            say(format!("agent: {} started in {} ms", agent.jar.display(), began.elapsed().as_millis()))?;
            say(format!("backend: running, {} {} drives the game and logs to its own folder", order.id, order.version))?;
            // The backend's part on Windows: an order is used once.
            std::fs::remove_file(&path).map_err(io(format!("deleting {}", path.display())))
        }
        Err(e) => {
            say(format!("FATAL: {e}"))?;
            Err(e)
        }
    }
}

fn load(pid: u32, dll: &Path, agent: &JavaAgentOrder, properties: &Path) -> Result<(), Error> {
    let seen = |p: &Path| process::path_inside(pid, p).ok_or_else(|| Error::Invalid(format!("the game cannot see {}", p.display())));
    let setter = seen(&properties_jar(dll)?)?;
    let jar = seen(&agent.jar)?;
    let text: String = agent.properties.iter().map(|(k, v)| format!("{}={}\n", escaped(k), escaped(v))).collect();
    write_new(properties).and_then(|mut f| f.write_all(text.as_bytes())).map_err(io(format!("writing {}", properties.display())))?;
    let socket = socket(pid)?;
    load_agent(pid, &socket, &format!("{}={}", setter.display(), seen(properties)?.display()))?;
    load_agent(pid, &socket, &jar.display().to_string())
}

/// `s` as a .properties file holds it, in ASCII whatever it is.
fn escaped(s: &str) -> String {
    s.encode_utf16()
        .map(|u| match u8::try_from(u) {
            Ok(b) if b.is_ascii_alphanumeric() || b"/._-".contains(&b) => char::from(b).to_string(),
            _ => format!("\\u{u:04x}"),
        })
        .collect()
}

fn status_field(pid: u32, name: &str) -> Result<String, Error> {
    let status = std::fs::read_to_string(format!("/proc/{pid}/status")).map_err(|_| Error::Invalid(format!("process {pid} is not running")))?;
    status
        .lines()
        .find_map(|l| l.strip_prefix(name)?.strip_prefix(':'))
        .map(|v| v.trim().to_string())
        .ok_or_else(|| Error::Invalid(format!("/proc/{pid}/status has no {name}")))
}

/// The JVM's attach socket, which it opens when asked: a file named for it in its /tmp, and then
/// SIGQUIT. That signal ends a program that does not handle it, so it goes only to one that does.
fn socket(pid: u32) -> Result<PathBuf, Error> {
    // Its id in its own namespace comes last.
    let own = status_field(pid, "NSpid")?.split_whitespace().last().unwrap_or_default().to_string();
    let tmp = PathBuf::from(format!("/proc/{pid}/root/tmp"));
    let socket = tmp.join(format!(".java_pid{own}"));
    if socket.exists() {
        return Ok(socket);
    }
    let caught = u64::from_str_radix(&status_field(pid, "SigCgt")?, 16).unwrap_or(0);
    if caught & (1 << (libc::SIGQUIT - 1)) == 0 {
        return Err(Error::Invalid("the game's Java has not finished starting".into()));
    }
    let ask = tmp.join(format!(".attach_pid{own}"));
    std::fs::write(&ask, "").map_err(io(format!("writing {}", ask.display())))?;
    // SAFETY: a signal to a process of this user's, which handles it.
    let sent = unsafe { libc::kill(pid as libc::pid_t, libc::SIGQUIT) };
    let error = std::io::Error::last_os_error();
    let until = Instant::now() + SOCKET_TIMEOUT;
    while sent == 0 && !socket.exists() && Instant::now() < until {
        std::thread::sleep(Duration::from_millis(50));
    }
    let _ = std::fs::remove_file(&ask);
    if sent != 0 {
        return Err(Error::Os { what: format!("signalling process {pid}"), source: error });
    }
    if !socket.exists() {
        return Err(Error::Invalid(format!("the game's Java did not answer within {} s", SOCKET_TIMEOUT.as_secs())));
    }
    Ok(socket)
}

/// Has the JVM load `jar`, with `=` and its argument after it where it takes one, and waits for it
/// to start.
fn load_agent(pid: u32, socket: &Path, jar: &str) -> Result<(), Error> {
    let mut stream = UnixStream::connect(socket).map_err(io("connecting to the game's Java"))?;
    let until = Instant::now() + Duration::from_secs(LOAD_TIMEOUT_SECS.into());
    // The protocol's version, the command, and its three arguments.
    let request = ["1", "load", "instrument", "false", jar].join("\0") + "\0";
    stream.write_all(request.as_bytes()).map_err(io("asking the game's Java to load the agent"))?;
    let mut reply = Vec::new();
    let mut chunk = [0; 1024];
    loop {
        let left = until.saturating_duration_since(Instant::now());
        if left.is_zero() {
            return Err(Error::LoadTimedOut { pid, secs: LOAD_TIMEOUT_SECS });
        }
        stream.set_read_timeout(Some(left)).map_err(io("waiting for the game's Java"))?;
        match stream.read(&mut chunk) {
            Ok(0) => break,
            Ok(n) => reply.extend_from_slice(&chunk[..n]),
            Err(e) if matches!(e.kind(), std::io::ErrorKind::WouldBlock | std::io::ErrorKind::TimedOut) => {
                return Err(Error::LoadTimedOut { pid, secs: LOAD_TIMEOUT_SECS });
            }
            Err(e) if e.kind() == std::io::ErrorKind::Interrupted => {}
            Err(e) => return Err(io("reading the game's Java's answer")(e)),
        }
    }
    let reply = String::from_utf8_lossy(&reply);
    if loaded(&reply) {
        return Ok(());
    }
    Err(Error::Invalid(format!("the game's Java did not load {jar}: {}", reply.trim().replace('\n', ", "))))
}

/// Whether the JVM's answer says the agent started: 0 for the command, then 0 for the agent, which
/// JDK 9 and later put after "return code: ".
fn loaded(reply: &str) -> bool {
    let mut lines = reply.lines();
    lines.next() == Some("0") && lines.next().is_some_and(|l| l.strip_prefix("return code: ").unwrap_or(l).trim() == "0")
}

/// The local time as a backend's log has it.
fn clock() -> String {
    let now = std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap_or_default();
    // SAFETY: both point at values of this function's own.
    let tm = unsafe {
        let mut tm: libc::tm = std::mem::zeroed();
        libc::localtime_r(&(now.as_secs() as libc::time_t), &mut tm);
        tm
    };
    format!("{:02}:{:02}:{:02}.{:03}", tm.tm_hour, tm.tm_min, tm.tm_sec, now.subsec_millis())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_property_is_written_so_java_reads_it_back() {
        assert_eq!(escaped("/home/a/.config"), "/home/a/.config");
        assert_eq!(escaped("a b=é"), "a\\u0020b\\u003d\\u00e9");
    }

    #[test]
    fn the_jvm_s_answer_says_whether_the_agent_started() {
        assert!(loaded("0\nreturn code: 0\n"));
        assert!(loaded("0\n0\n"));
        assert!(!loaded("0\nreturn code: 102\n"));
        assert!(!loaded("100\nno\n"));
        assert!(!loaded(""));
    }
}
