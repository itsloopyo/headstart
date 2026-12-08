// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! Who holds a UDP port, from Windows' IPv4 and IPv6 owner tables, so a port Headstart can't
//! open names the program in the way.

use std::io;

use serde::Serialize;

use crate::{process, Error};

/// Why a UDP port could not be opened.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum PortErrorKind {
    /// WSAEADDRINUSE (10048).
    InUse,
    /// WSAEACCES (10013): access refused, or another socket holds the port for itself.
    Refused,
    Other,
}

/// A process holding a port.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct Owner {
    pub pid: u32,
    /// The exe's file name, None when Windows won't say (a protected process).
    pub exe: Option<String>,
}

/// Who a port Headstart can't open is held by, as far as it can tell.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Who {
    /// The program `PortError::owner` names.
    Program,
    /// A program Windows won't name, whose process id `PortError::owner` has.
    Unnamed,
    /// Headstart itself, with another of its sockets.
    Headstart,
    Unknown,
}

/// What the player can do about a port, said by the page where it shows the error, since
/// where the port is changed depends on the page.
#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize)]
#[serde(rename_all = "snake_case")]
pub enum Advice {
    /// A program holds it: close it and try again, or change the port.
    CloseOrChange,
    /// Windows refused it with no program holding it: pick another port.
    PickAnother,
    None,
}

/// A UDP port that could not be opened, with the OS text underneath.
#[derive(Debug, Clone, PartialEq, Eq, Serialize)]
pub struct PortError {
    pub port: u16,
    pub kind: PortErrorKind,
    pub owner: Option<Owner>,
    pub who: Who,
    /// Who holds the port, or what Windows said, in English for the log.
    pub message: String,
    pub advice: Advice,
    /// The OS text, kept as the diagnostic.
    pub detail: String,
}

const WSAEACCES: i32 = 10013;
const WSAEADDRINUSE: i32 = 10048;

/// Explains `e`, the error opening UDP `port`, naming the program holding it where Windows says.
pub fn explain(port: u16, e: &io::Error) -> PortError {
    let kind = match e.raw_os_error() {
        Some(WSAEADDRINUSE) => PortErrorKind::InUse,
        Some(WSAEACCES) => PortErrorKind::Refused,
        _ => PortErrorKind::Other,
    };
    let detail = e.to_string();
    if kind == PortErrorKind::Other {
        let message = format!("UDP port {port} could not be opened: {detail}");
        return PortError { port, kind, owner: None, who: Who::Unknown, message, advice: Advice::None, detail };
    }
    let unowned_advice = if kind == PortErrorKind::Refused { Advice::PickAnother } else { Advice::CloseOrChange };
    let (owner, who, message, advice) = match udp_owners(port) {
        Ok(pids) if !pids.is_empty() && pids.iter().all(|&pid| pid == std::process::id()) => (
            None,
            Who::Headstart,
            format!("Headstart already has UDP port {port} open for another of its own sockets."),
            Advice::PickAnother,
        ),
        Ok(pids) => match pids.into_iter().find(|&pid| pid != std::process::id()) {
            Some(pid) => {
                let exe = process::exe_path(pid)
                    .ok()
                    .and_then(|p| p.file_name().map(|n| n.to_string_lossy().into_owned()));
                let (who, name) = match &exe {
                    Some(exe) => (Who::Program, format!("{exe} (PID {pid})")),
                    None => (Who::Unnamed, format!("A program Windows won't name (PID {pid})")),
                };
                (Some(Owner { pid, exe }), who, format!("{name} is using UDP port {port}."), Advice::CloseOrChange)
            }
            None => (None, Who::Unknown, unowned(kind, port), unowned_advice),
        },
        Err(e) => (None, Who::Unknown, unknown_owner(kind, port, &e), unowned_advice),
    };
    PortError { port, kind, owner, who, message, advice, detail }
}

fn unowned(kind: PortErrorKind, port: u16) -> String {
    match kind {
        PortErrorKind::Refused => format!("Windows refused UDP port {port} (error 10013)."),
        _ => format!("Another program is using UDP port {port}, and Windows did not say which."),
    }
}

/// When Windows' UDP table could not be read.
fn unknown_owner(kind: PortErrorKind, port: u16, e: &Error) -> String {
    match kind {
        PortErrorKind::Refused => {
            format!("Windows refused UDP port {port} (error 10013), and Headstart could not tell whether a program holds it: {e}.")
        }
        _ => format!("Another program is using UDP port {port}, and Headstart could not tell which: {e}."),
    }
}

/// The processes with a UDP socket bound to `port` that can stop Headstart binding it on IPv4:
/// IPv4 sockets first, then IPv6 sockets on `::`, which may be dual stack. An IPv6 socket on
/// a set address cannot hold an IPv4 port, so it is left out.
#[cfg(windows)]
fn udp_owners(port: u16) -> Result<Vec<u32>, Error> {
    use windows_sys::Win32::NetworkManagement::IpHelper::{
        GetExtendedUdpTable, MIB_UDP6ROW_OWNER_PID, MIB_UDPROW_OWNER_PID, UDP_TABLE_OWNER_PID,
    };
    const AF_INET: u32 = 2;
    const AF_INET6: u32 = 23;
    const ERROR_INSUFFICIENT_BUFFER: u32 = 122;

    /// The table for `family`: a row count, then the rows.
    fn table(family: u32) -> Result<Vec<u8>, Error> {
        let mut size = 0u32;
        let mut buf: Vec<u8> = Vec::new();
        loop {
            let ptr = if buf.is_empty() { std::ptr::null_mut() } else { buf.as_mut_ptr().cast() };
            let r = unsafe { GetExtendedUdpTable(ptr, &mut size, 0, family, UDP_TABLE_OWNER_PID, 0) };
            match r {
                0 if !buf.is_empty() => return Ok(buf),
                0 | ERROR_INSUFFICIENT_BUFFER => buf = vec![0u8; size as usize],
                code => {
                    return Err(Error::Io {
                        what: "reading Windows' UDP table".into(),
                        source: io::Error::from_raw_os_error(code as i32),
                    })
                }
            }
        }
    }

    fn rows<R>(buf: &[u8]) -> Vec<R> {
        let count = u32::from_ne_bytes(buf[..4].try_into().expect("a table starts with its count")) as usize;
        let align = std::mem::align_of::<R>().max(4);
        let start = 4usize.next_multiple_of(align);
        assert!(start + count * std::mem::size_of::<R>() <= buf.len(), "the UDP table holds its rows");
        (0..count)
            .map(|i| unsafe { std::ptr::read_unaligned(buf.as_ptr().add(start + i * std::mem::size_of::<R>()).cast::<R>()) })
            .collect()
    }

    let local = |p: u32| u16::from_be(p as u16);
    let mut pids: Vec<u32> = rows::<MIB_UDPROW_OWNER_PID>(&table(AF_INET)?)
        .into_iter()
        .filter(|r| local(r.dwLocalPort) == port)
        .map(|r| r.dwOwningPid)
        .collect();
    for r in rows::<MIB_UDP6ROW_OWNER_PID>(&table(AF_INET6)?) {
        if local(r.dwLocalPort) == port && r.ucLocalAddr == [0u8; 16] && !pids.contains(&r.dwOwningPid) {
            pids.push(r.dwOwningPid);
        }
    }
    Ok(pids)
}

#[cfg(not(windows))]
fn udp_owners(_port: u16) -> Result<Vec<u32>, Error> {
    Err(Error::Invalid("UDP owners are read from Windows' tables".into()))
}

#[cfg(all(test, windows))]
mod tests {
    use super::*;
    use std::net::UdpSocket;

    #[test]
    fn a_port_bound_on_ipv4_is_owned_by_this_process() {
        let socket = UdpSocket::bind(("127.0.0.1", 0)).unwrap();
        let port = socket.local_addr().unwrap().port();
        assert!(udp_owners(port).unwrap().contains(&std::process::id()));
    }

    #[test]
    fn a_port_bound_on_any_ipv6_address_is_owned_by_this_process_and_one_on_a_set_address_is_not() {
        let any = UdpSocket::bind(("::", 0)).unwrap();
        let port = any.local_addr().unwrap().port();
        assert!(udp_owners(port).unwrap().contains(&std::process::id()));
        let loopback = UdpSocket::bind(("::1", 0)).unwrap();
        let port = loopback.local_addr().unwrap().port();
        assert!(!udp_owners(port).unwrap().contains(&std::process::id()));
    }

    #[test]
    fn an_error_names_the_owner_or_says_windows_did_not() {
        let socket = UdpSocket::bind(("127.0.0.1", 0)).unwrap();
        let port = socket.local_addr().unwrap().port();
        let taken = io::Error::from_raw_os_error(WSAEADDRINUSE);
        // This process holds it: Headstart says so, and never calls itself another program.
        let e = explain(port, &taken);
        assert_eq!(e.kind, PortErrorKind::InUse);
        assert_eq!((e.owner, e.who), (None, Who::Headstart));
        assert_eq!(e.message, format!("Headstart already has UDP port {port} open for another of its own sockets."));
        assert_eq!(e.advice, Advice::PickAnother);
        assert_eq!(e.detail, taken.to_string());
        drop(socket);
        // Nobody holds it now, so Windows names no one.
        let e = explain(port, &taken);
        assert_eq!(e.message, format!("Another program is using UDP port {port}, and Windows did not say which."));
        assert_eq!(e.advice, Advice::CloseOrChange);
        let refused = explain(port, &io::Error::from_raw_os_error(WSAEACCES));
        assert_eq!(refused.message, format!("Windows refused UDP port {port} (error 10013)."));
        assert_eq!(refused.advice, Advice::PickAnother);
        let other = explain(port, &io::Error::from_raw_os_error(10049));
        assert_eq!(other.kind, PortErrorKind::Other);
        assert_eq!(other.advice, Advice::None);
        assert!(other.message.starts_with(&format!("UDP port {port} could not be opened: ")), "{}", other.message);
    }

    #[test]
    fn another_process_holding_the_port_is_named() {
        // A child that binds a port and waits on its stdin.
        let mut child = std::process::Command::new("powershell")
            .args([
                "-NoProfile",
                "-Command",
                "$u = New-Object System.Net.Sockets.UdpClient 0; [Console]::Out.WriteLine($u.Client.LocalEndPoint.Port); [Console]::Out.Flush(); [void][Console]::In.ReadLine()",
            ])
            .stdin(std::process::Stdio::piped())
            .stdout(std::process::Stdio::piped())
            .spawn()
            .unwrap();
        let mut line = String::new();
        std::io::BufRead::read_line(&mut std::io::BufReader::new(child.stdout.take().unwrap()), &mut line).unwrap();
        let port: u16 = line.trim().parse().unwrap();
        let e = explain(port, &io::Error::from_raw_os_error(WSAEADDRINUSE));
        // A program holding the port exclusively gets Windows' 10013; it is still named.
        let refused = explain(port, &io::Error::from_raw_os_error(WSAEACCES));
        drop(child.stdin.take());
        child.wait().unwrap();
        assert_eq!(e.who, Who::Program);
        let owner = e.owner.expect("the child is named");
        assert_eq!(owner.pid, child.id());
        assert_eq!(owner.exe.as_deref().map(str::to_ascii_lowercase).as_deref(), Some("powershell.exe"));
        assert_eq!(e.message, format!("{} (PID {}) is using UDP port {port}.", owner.exe.unwrap(), owner.pid));
        assert_eq!(e.advice, Advice::CloseOrChange);
        assert_eq!((refused.kind, refused.owner.map(|o| o.pid), refused.advice), (PortErrorKind::Refused, Some(child.id()), Advice::CloseOrChange));
    }

    #[test]
    fn an_unreadable_table_says_headstart_could_not_tell() {
        let e = Error::Invalid("no table".into());
        assert_eq!(
            unknown_owner(PortErrorKind::InUse, 4242, &e),
            format!("Another program is using UDP port 4242, and Headstart could not tell which: {e}.")
        );
        assert!(unknown_owner(PortErrorKind::Refused, 4242, &e).starts_with("Windows refused UDP port 4242 (error 10013), and Headstart could not tell whether"));
    }
}
