// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! HeadStart's lines in a game profile's `controls.sii`, or `controls_linux.sii`. The file lists the game's input lines in
//! order: a `mix` names an input of the game and the expression it reads. The game's own head
//! tracking reads fourteen of them, seven in the cab and seven on foot, and each gets HeadStart's
//! input added at its end; one `device` line names the plugin's device. All of it comes out again
//! by the same text, wherever the game has since put the line.

/// The name the lines call the plugin's device by.
const ALIAS: &str = "hstrack";
/// The plugin's device as the game names it: native/prism3d/src/device.h's kDeviceName, in the
/// SDK's own group of devices.
const DEVICE: &str = "sdk.headstart";

/// The game's head tracking inputs, and the plugin's input each reads
/// (native/prism3d/src/device.h's kInputNames). The game cuts a name to twelve letters.
const MIXES: &[(&str, &str)] = &[
    ("headtron", "on"),
    ("headtryaw", "yaw"),
    ("headtrpitch", "pitch"),
    ("headtrroll", "roll"),
    ("headtrx", "x"),
    ("headtry", "y"),
    ("headtrz", "z"),
    ("headtrwmon", "on"),
    ("headtrwmyaw", "yaw"),
    ("headtrwmpitc", "pitch"),
    ("headtrwmroll", "roll"),
    ("headtrwmx", "x"),
    ("headtrwmy", "y"),
    ("headtrwmz", "z"),
];

/// The game's own trackers. While a headset or a Tobii is on, HeadStart's pose adds nothing, or a
/// tracker that feeds both would turn the head twice as far.
const OWN_TRACKERS: &[&str] = &[TRACKIR, "hmdon", "eyeposon"];
/// Whether a TrackIR is on, which the game's word cannot settle: opentrack's stand-in for one,
/// once installed, says yes with nothing tracking. So it counts as off while HeadStart tracks.
const TRACKIR: &str = "trackiron";

/// Every line HeadStart adds to, and what it adds after the line's expression. `?0` is the value
/// while the device is not there, so the lines are harmless in a game without the plugin.
fn additions() -> impl Iterator<Item = (&'static str, String)> {
    let axis = |input: &str| format!(" + sel({}, 0, {ALIAS}.{input}?0)", OWN_TRACKERS.join(" | "));
    let mixes = MIXES.iter().map(move |(name, input)| (*name, if *input == "on" { format!(" | {ALIAS}.on?0") } else { axis(input) }));
    std::iter::once((TRACKIR, format!(" & (! {ALIAS}.on?0)"))).chain(mixes)
}

/// Whether a controls file names the plugin's device anywhere.
pub fn names_headstart(bytes: &[u8]) -> bool {
    bytes.windows(ALIAS.len()).any(|w| w == ALIAS.as_bytes())
}

/// `text` with HeadStart's lines in it, whether or not it had them.
pub fn with_headstart(text: &str) -> Result<String, String> {
    let mut file = File::parse(text)?;
    file.take_out()?;
    for name in OWN_TRACKERS {
        file.mix(name)?;
    }
    for (name, added) in additions() {
        let at = file.mix(name)?;
        let expression = expression(&file.entries[at]).expect("mix() finds only lines with an expression");
        if expression.trim().is_empty() {
            return Err(format!("the game's {name} line is empty"));
        }
        file.entries[at] = format!("mix {name} `{expression}{added}`");
    }
    file.entries.push(device_line());
    Ok(file.text())
}

/// `text` without HeadStart's lines.
pub fn without_headstart(text: &str) -> Result<String, String> {
    let mut file = File::parse(text)?;
    file.take_out()?;
    Ok(file.text())
}

fn device_line() -> String {
    format!("device {ALIAS} `{DEVICE}`")
}

/// What is between the backquotes of a line.
fn expression(line: &str) -> Option<&str> {
    line.split_once('`')?.1.strip_suffix('`')
}

/// The list of input lines, and the text either side of it.
struct File<'a> {
    before: &'a str,
    entries: Vec<String>,
    after: &'a str,
    /// The list's own line end.
    end: &'static str,
}

const COUNT: &str = " config_lines: ";

impl<'a> File<'a> {
    fn parse(text: &'a str) -> Result<File<'a>, String> {
        if !text.trim_start_matches('\u{feff}').starts_with("SiiNunit") {
            return Err("it is not a plain text SiiNunit file".into());
        }
        let mut at = 0;
        let mut lines = text.split_inclusive('\n');
        let mut count = None;
        let mut end = "\n";
        let mut before = "";
        for line in lines.by_ref() {
            if let Some(n) = line.strip_prefix(COUNT) {
                count = Some(n.trim().parse::<usize>().map_err(|e| format!("its config_lines count {:?}: {e}", n.trim()))?);
                end = if line.ends_with("\r\n") { "\r\n" } else { "\n" };
                before = &text[..at];
                at += line.len();
                break;
            }
            at += line.len();
        }
        let count = count.ok_or("it has no config_lines")?;
        let mut entries = Vec::new();
        for i in 0..count {
            let line = lines.next().ok_or_else(|| format!("it ends at config_lines[{i}] of {count}"))?;
            let entry = line
                .trim_end()
                .strip_prefix(&format!(" config_lines[{i}]: \""))
                .and_then(|rest| rest.strip_suffix('"'))
                .ok_or_else(|| format!("line {:?} is where config_lines[{i}] belongs", line.trim_end()))?;
            entries.push(entry.to_string());
            at += line.len();
        }
        Ok(File { before, entries, after: &text[at..], end })
    }

    fn mix(&self, name: &str) -> Result<usize, String> {
        let start = format!("mix {name} `");
        self.entries
            .iter()
            .position(|e| e.starts_with(&start) && expression(e).is_some())
            .ok_or_else(|| format!("it has no line for the game's {name}"))
    }

    /// Err when a line still names the device afterwards: something else changed HeadStart's own
    /// text, and adding it again would turn the head twice as far.
    fn take_out(&mut self) -> Result<(), String> {
        let device = format!("device {ALIAS} ");
        self.entries.retain(|e| !e.starts_with(&device));
        for (name, added) in additions() {
            let (start, added) = (format!("mix {name} `"), format!("{added}`"));
            for e in self.entries.iter_mut().filter(|e| e.starts_with(&start)) {
                if let Some(own) = e.strip_suffix(&added) {
                    *e = format!("{own}`");
                }
            }
        }
        match self.entries.iter().find(|e| names_headstart(e.as_bytes())) {
            Some(e) => Err(format!("this line is not as HeadStart wrote it: {e}")),
            None => Ok(()),
        }
    }

    fn text(&self) -> String {
        let mut out = String::with_capacity(self.before.len() + self.after.len() + self.entries.len() * 64);
        out += self.before;
        out += &format!("{COUNT}{}{}", self.entries.len(), self.end);
        for (i, e) in self.entries.iter().enumerate() {
            out += &format!(" config_lines[{i}]: \"{e}\"{}", self.end);
        }
        out + self.after
    }
}
