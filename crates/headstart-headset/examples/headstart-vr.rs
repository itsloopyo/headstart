// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#[cfg(not(windows))]
fn main() -> Result<(), &'static str> {
    Err("The Proton VR helper must be cross-compiled for Windows.")
}

#[cfg(windows)]
fn main() -> Result<(), Box<dyn std::error::Error>> {
    if let Err(error) = helper::run() {
        println!("HeadStartError {error}");
        return Err(error);
    }
    Ok(())
}

#[cfg(windows)]
mod helper {
    use std::io::{self, BufRead, Write};
    use std::time::Duration;

    use headstart_core::wine_load::{find, Game};
    use headstart_headset::proton::{Options, ResumeRequest};
    use headstart_headset::vr::{self, Resolution, Vr};

    pub fn run() -> Result<(), Box<dyn std::error::Error>> {
        let mut args = std::env::args().skip(1);
        let exe = args.next().ok_or("missing game path")?;
        let started = args.next().ok_or("missing game start")?.parse()?;
        let pid = find(&Game { exe: &exe, started })?;
        let initialize = proton_initializer()?;
        let runtime = move || {
            // A headset can connect after the game starts. Ask when the renderer needs a session.
            if unsafe { initialize() } == 0 {
                return Err(openxr::sys::Result::ERROR_RUNTIME_UNAVAILABLE);
            }
            vr::installed()
        };
        let mut vr = Vr::start(runtime, vec![pid], Box::new(|line| eprintln!("{line}")))?;
        for line in io::stdin().lock().lines() {
            let options: Options = serde_json::from_str(&line?)?;
            let games = |yes: bool| if yes { vec![pid] } else { vec![] };
            vr.draw_at(options.percent.map_or(Resolution::Automatic, Resolution::Percent), games(options.full_size));
            vr.turn_at(options.turn_at);
            vr.raise(options.height, games(options.seated));
            match vr.take_resume_request() {
                Some(ResumeRequest::Dashboard) => println!("HeadStartResume"),
                Some(ResumeRequest::Theater) => println!("HeadStartTheater"),
                Some(ResumeRequest::GameOverlay) => println!("HeadStartGameOverlay"),
                None => {}
            }
            println!("HeadStartVR {}", serde_json::to_string(&vr.state())?);
            io::stdout().flush()?;
        }
        vr.stop();
        if !vr.wait(Duration::from_secs(3)) {
            return Err("OpenXR did not stop within three seconds".into());
        }
        Ok(())
    }

    // Proton normally asks the runtime for its Vulkan extensions at prefix startup.
    // A game started before SteamVR was available can still be running in that prefix.
    fn proton_initializer() -> io::Result<unsafe extern "C" fn() -> i32> {
        use windows_sys::Win32::System::LibraryLoader::{GetProcAddress, LoadLibraryExW, LOAD_LIBRARY_SEARCH_SYSTEM32};
        let name: Vec<u16> = "wineopenxr.dll\0".encode_utf16().collect();
        // The DLL stays loaded until this helper exits. Proton exports BOOL CDECL wineopenxr_init_registry(void).
        unsafe {
            let module = LoadLibraryExW(name.as_ptr(), std::ptr::null_mut(), LOAD_LIBRARY_SEARCH_SYSTEM32);
            if module.is_null() {
                return Err(io::Error::last_os_error());
            }
            let address = GetProcAddress(module, c"wineopenxr_init_registry".as_ptr().cast()).ok_or_else(io::Error::last_os_error)?;
            Ok(std::mem::transmute::<unsafe extern "system" fn() -> isize, unsafe extern "C" fn() -> i32>(address))
        }
    }
}
