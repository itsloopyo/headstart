// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

use headstart_webcam::restore::{Control, Error, Journal, Saved};

const CAM: &str = r"\\?\usb#vid_045e&pid_0772&mi_00#7&1a2b3c&0&0000#{e5323777-f976-4f5b-9b55-b94699c46e44}\global";

fn exposure(value: i32, flags: i32) -> Saved {
    Saved { control: Control::Camera, prop: 4, value, flags }
}

#[test]
fn nothing_left_behind_without_a_record() {
    let dir = tempfile::tempdir().unwrap();
    assert!(Journal::new(dir.path(), CAM).left_behind().unwrap().is_none());
}

#[test]
fn a_record_comes_back_until_cleared() {
    let dir = tempfile::tempdir().unwrap();
    let j = Journal::new(&dir.path().join("Headstart"), CAM);
    let saved = vec![exposure(-6, 1), Saved { control: Control::Amp, prop: 9, value: 40, flags: 2 }];
    j.write(&saved[..1]).unwrap();
    j.write(&saved).unwrap();
    // A later open makes its own Journal for the camera.
    let again = Journal::new(&dir.path().join("Headstart"), CAM);
    assert_eq!(again.path(), j.path());
    assert_eq!(again.left_behind().unwrap(), Some(saved));
    again.clear().unwrap();
    assert!(j.left_behind().unwrap().is_none());
    again.clear().unwrap();
    assert!(!j.path().with_extension("json.tmp").exists(), "the write leaves no file beside the record");
}

#[test]
fn each_camera_has_its_own_record() {
    let dir = tempfile::tempdir().unwrap();
    let a = Journal::new(dir.path(), CAM);
    let b = Journal::new(dir.path(), &CAM.replace("pid_0772", "pid_0779"));
    assert_ne!(a.path(), b.path());
    a.write(&[exposure(-5, 1)]).unwrap();
    assert!(b.left_behind().unwrap().is_none());
}

#[test]
fn a_record_naming_another_camera_is_refused() {
    let dir = tempfile::tempdir().unwrap();
    let a = Journal::new(dir.path(), CAM);
    a.write(&[exposure(-5, 1)]).unwrap();
    let text = std::fs::read_to_string(a.path()).unwrap().replace("pid_0772", "pid_0779");
    std::fs::write(a.path(), text).unwrap();
    match a.left_behind() {
        Err(Error::OtherCamera { found, expected, .. }) => {
            assert!(found.contains("pid_0779"));
            assert_eq!(expected, CAM);
        }
        other => panic!("expected OtherCamera, got {other:?}"),
    }
}

#[test]
fn a_broken_record_is_an_error() {
    let dir = tempfile::tempdir().unwrap();
    let a = Journal::new(dir.path(), CAM);
    std::fs::write(a.path(), "{\"camera\": ").unwrap();
    assert!(matches!(a.left_behind(), Err(Error::Parse { .. })));
    std::fs::write(a.path(), "").unwrap();
    match a.left_behind() {
        Err(e @ Error::Parse { .. }) => assert!(e.to_string().contains(&a.path().display().to_string()), "the error names the file: {e}"),
        other => panic!("expected Parse for an empty file, got {other:?}"),
    }
}
