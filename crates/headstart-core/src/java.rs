// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! What a running Java launcher runs. Every Java game is java.exe or javaw.exe, so the
//! executable says nothing about which game it is; the launcher's command line does.

/// The launcher options (java.c, IsWhiteSpaceOption) whose value is the next argument.
const TAKES_VALUE: &[&str] = &[
    "-cp",
    "-classpath",
    "--class-path",
    "-p",
    "--module-path",
    "--upgrade-module-path",
    "--add-modules",
    "--enable-native-access",
    "--limit-modules",
    "--add-exports",
    "--add-opens",
    "--add-reads",
    "--patch-module",
];

/// What the launcher runs, named as the JVM's `sun.java.command` starts (the Java
/// backend picks its profile by the same text): the main class, the jar after `-jar`,
/// or the module argument of `-m`. `None` when the arguments run no program (`-version`,
/// `--describe-module`, a source file). An `@argfile` before the program is an error,
/// since what it holds is not on the command line.
pub fn program(args: &[String]) -> Result<Option<String>, String> {
    let mut it = args.iter().skip(1);
    while let Some(arg) = it.next() {
        let a = arg.as_str();
        if a.starts_with('@') {
            return Err(format!("the Java command line reads its options from {a}, which Headstart does not expand"));
        }
        if !a.starts_with('-') {
            return Ok(Some(arg.clone()));
        }
        if a == "-jar" || a == "-m" || a == "--module" {
            return Ok(it.next().cloned());
        }
        if let Some(module) = a.strip_prefix("--module=") {
            return Ok(Some(module.to_string()));
        }
        if a == "-d" || a == "--describe-module" || a == "--source" {
            return Ok(None);
        }
        if TAKES_VALUE.contains(&a) {
            it.next();
        }
    }
    Ok(None)
}

/// [`program`] of a running process.
#[cfg(windows)]
pub fn program_of(pid: u32) -> Result<Option<String>, crate::Error> {
    let args = os::arguments(pid)?;
    program(&args).map_err(|e| crate::Error::Invalid(format!("process {pid}: {e}")))
}

/// A process's command line, split the way the Windows launchers split it.
#[cfg(windows)]
pub fn arguments_of(pid: u32) -> Result<Vec<String>, crate::Error> {
    os::arguments(pid)
}

/// A Wine program's command line, as Wine split it when it started the program.
#[cfg(target_os = "linux")]
pub fn arguments_of(pid: u32) -> Result<Vec<String>, crate::Error> {
    crate::process::arguments(pid)
}

/// [`program`] of a running Wine program.
#[cfg(target_os = "linux")]
pub fn program_of(pid: u32) -> Result<Option<String>, crate::Error> {
    let args = arguments_of(pid)?;
    program(&args).map_err(|e| crate::Error::Invalid(format!("process {pid}: {e}")))
}

#[cfg(windows)]
mod os {
    use windows_sys::Wdk::System::Threading::{NtQueryInformationProcess, ProcessCommandLineInformation};
    use windows_sys::Win32::Foundation::{LocalFree, UNICODE_STRING};
    use windows_sys::Win32::UI::Shell::CommandLineToArgvW;

    use crate::Error;

    const STATUS_INFO_LENGTH_MISMATCH: i32 = 0xC000_0004_u32 as i32;

    fn nt_error(what: String, status: i32) -> Error {
        Error::Invalid(format!("{what} failed with NTSTATUS {:#010x}", status as u32))
    }

    /// The process's command line, split the way the Java launcher on Windows splits it.
    pub fn arguments(pid: u32) -> Result<Vec<String>, Error> {
        let process = crate::process::open_limited(pid)?;
        split(&command_line(process.0, pid)?)
    }

    fn command_line(process: windows_sys::Win32::Foundation::HANDLE, pid: u32) -> Result<Vec<u16>, Error> {
        let what = || format!("NtQueryInformationProcess({pid}, ProcessCommandLineInformation)");
        let mut size = 0u32;
        let status = unsafe { NtQueryInformationProcess(process, ProcessCommandLineInformation, std::ptr::null_mut(), 0, &mut size) };
        if status != STATUS_INFO_LENGTH_MISMATCH {
            return Err(nt_error(what(), status));
        }
        // u64 storage keeps the UNICODE_STRING header at the start aligned.
        let mut buf = vec![0u64; (size as usize).div_ceil(8)];
        let status = unsafe {
            NtQueryInformationProcess(process, ProcessCommandLineInformation, buf.as_mut_ptr().cast(), (buf.len() * 8) as u32, &mut size)
        };
        if status < 0 {
            return Err(nt_error(what(), status));
        }
        let s = unsafe { &*(buf.as_ptr() as *const UNICODE_STRING) };
        // An empty line may come with a null Buffer, which from_raw_parts must never be given.
        if s.Length == 0 {
            return Ok(Vec::new());
        }
        let chars = unsafe { std::slice::from_raw_parts(s.Buffer, s.Length as usize / 2) };
        Ok(chars.to_vec())
    }

    pub(super) fn split(line: &[u16]) -> Result<Vec<String>, Error> {
        // CommandLineToArgvW reads an empty line as this process's own exe path.
        if line.is_empty() {
            return Ok(Vec::new());
        }
        let mut text = line.to_vec();
        text.push(0);
        let mut count = 0i32;
        let argv = unsafe { CommandLineToArgvW(text.as_ptr(), &mut count) };
        if argv.is_null() {
            return Err(Error::Os { what: "CommandLineToArgvW".into(), source: std::io::Error::last_os_error() });
        }
        let args = (0..count as usize)
            .map(|i| unsafe {
                let p = *argv.add(i);
                let len = (0..).take_while(|&n| *p.add(n) != 0).count();
                String::from_utf16_lossy(std::slice::from_raw_parts(p, len))
            })
            .collect();
        unsafe { LocalFree(argv.cast()) };
        Ok(args)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn args(line: &str) -> Vec<String> {
        line.split(' ').map(String::from).collect()
    }

    #[test]
    fn the_main_class_follows_the_options() {
        let line = "javaw.exe -Xmx2G --sun-misc-unsafe-memory-access=allow --enable-native-access=ALL-UNNAMED \
                    -Djava.library.path=C:/n -cp C:/a.jar;C:/b.jar net.minecraft.client.main.Main --username HyTest";
        assert_eq!(program(&args(line)).unwrap().as_deref(), Some("net.minecraft.client.main.Main"));
    }

    #[test]
    fn an_option_value_is_not_the_main_class() {
        let line = "java --add-opens java.base/java.lang=ALL-UNNAMED -p mods --enable-native-access ALL-UNNAMED app.Main";
        assert_eq!(program(&args(line)).unwrap().as_deref(), Some("app.Main"));
    }

    #[test]
    fn a_jar_or_a_module_names_the_program() {
        assert_eq!(program(&args("java -Xss4m -jar game.jar --x")).unwrap().as_deref(), Some("game.jar"));
        assert_eq!(program(&args("java -m app/app.Main")).unwrap().as_deref(), Some("app/app.Main"));
        assert_eq!(program(&args("java --module=app")).unwrap().as_deref(), Some("app"));
    }

    #[test]
    fn no_program_is_none() {
        assert_eq!(program(&args("java -version")).unwrap(), None);
        assert_eq!(program(&args("java --describe-module java.base")).unwrap(), None);
    }

    #[test]
    fn an_argfile_is_an_error() {
        assert!(program(&args("java @opts.txt app.Main")).unwrap_err().contains("@opts.txt"));
    }

    #[cfg(windows)]
    #[test]
    fn reads_a_process_command_line_as_it_was_started() {
        let read = os::arguments(std::process::id()).unwrap();
        assert_eq!(read[1..], std::env::args().skip(1).collect::<Vec<_>>()[..]);
    }

    #[cfg(windows)]
    #[test]
    fn an_empty_command_line_has_no_arguments() {
        assert!(os::split(&[]).unwrap().is_empty());
    }
}
