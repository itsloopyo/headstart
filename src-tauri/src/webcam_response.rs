// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

//! The Webcam response card's side of the settings: what it draws for an axis, and its edits.
//! Every rule is headshot-runtime's ([`headshot::response`]); here an edit from the page is
//! checked, handed to the rule, and what the rule gives is stored.

use headshot::response::{measured_enough, Curve, Kind, Point, Side};
use headstart_webcam::response::Axis;
use serde::{Deserialize, Serialize};
use tauri::{AppHandle, Manager, State};

use crate::app_settings::{changed, SettingsFailure};
use crate::settings::{self, AxisResponseValues, Edit, Setting};
use crate::App;

/// The inputs the curve is sampled at for the graph: odd, so the centre is one of them.
const SAMPLES: usize = 97;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum SideName {
    Neg,
    Pos,
}

impl From<SideName> for Side {
    fn from(side: SideName) -> Side {
        match side {
            SideName::Neg => Side::Neg,
            SideName::Pos => Side::Pos,
        }
    }
}

/// One edit the card makes to an axis's curve. Amounts of what is sent (`shown_y`, `shown`,
/// `look`) are as the player sees them, at the axis's sensitivity.
#[derive(Debug, Clone, PartialEq, Deserialize)]
#[serde(tag = "kind", rename_all = "snake_case")]
pub enum ResponseEdit {
    /// A handle dragged on the graph.
    MovePoint { side: SideName, index: usize, x: f64, shown_y: f64 },
    /// "How far you turn your head".
    SetReach { side: SideName, x: f64 },
    /// "How far you look in game".
    SetLook { side: SideName, shown: f64 },
    /// "Same both ways".
    SetLinked { linked: bool },
    Even { side: SideName },
    LookPreset { side: SideName, look: f64 },
    AddPoint { side: SideName },
    RemovePoint { side: SideName, index: usize },
    /// How far the head went each way, used as one reach for both.
    MeasureBoth { neg: f64, pos: f64 },
    MeasureEach { neg: f64, pos: f64 },
}

fn number(what: &str, v: f64) -> Result<f64, String> {
    if v.is_finite() {
        Ok(v)
    } else {
        Err(format!("{what} is {v}, which is not a number HeadStart can use"))
    }
}

fn handle(curve: &Curve, kind: Kind, side: Side, index: usize) -> Result<usize, String> {
    let handles = curve.handles(kind, side).len();
    if index < handles {
        Ok(index)
    } else {
        Err(format!("the side has {handles} points, so none is point {}", index + 1))
    }
}

fn reaches(kind: Kind, neg: f64, pos: f64) -> Result<(), String> {
    if measured_enough(kind, neg, pos) {
        Ok(())
    } else {
        Err(format!("the head went {neg} one way and {pos} the other; a measurement needs at least {} each way", kind.limits().measure_min))
    }
}

/// `curve` after `edit`, by headshot-runtime's rules, with the point to select where the rule
/// names one. `gain` is the axis's sensitivity. An edit the page should not have offered is
/// refused.
pub fn edited(kind: Kind, curve: &Curve, gain: f64, edit: &ResponseEdit) -> Result<(Curve, Option<usize>), String> {
    let (after, select) = ruled(kind, curve, gain, edit)?;
    // A rule can leave a number too large to keep (a point sent far past the graph, then stretched by a measurement).
    Curve::from_stored(after.linked, &after.pos, &after.neg).map_err(|e| format!("the edit would leave {e}"))?;
    Ok((after, select))
}

fn ruled(kind: Kind, curve: &Curve, gain: f64, edit: &ResponseEdit) -> Result<(Curve, Option<usize>), String> {
    Ok(match *edit {
        ResponseEdit::MovePoint { side, index, x, shown_y } => {
            let index = handle(curve, kind, side.into(), index)?;
            (curve.move_point(kind, side.into(), index, Some(number("a point's place", x)?), Some(number("what a point gives", shown_y)?), gain), None)
        }
        ResponseEdit::SetReach { side, x } => (curve.set_reach(kind, side.into(), number("how far the head goes", x)?), None),
        ResponseEdit::SetLook { side, shown } => (curve.set_look(kind, side.into(), number("how far the game goes", shown)?, gain), None),
        ResponseEdit::SetLinked { linked } => (curve.set_linked(linked), None),
        ResponseEdit::Even { side } => (curve.make_even(side.into()), None),
        ResponseEdit::LookPreset { side, look } => {
            if !(look.is_finite() && look > 0.0) {
                return Err(format!("a look of {look}; it is above 0"));
            }
            (curve.look_preset(kind, side.into(), look, gain), None)
        }
        ResponseEdit::AddPoint { side } => {
            let (curve, added) = curve.add_point(kind, side.into()).ok_or("the side has no room for another point")?;
            (curve, Some(added))
        }
        ResponseEdit::RemovePoint { side, index } => {
            if !curve.can_remove_point(side.into()) {
                return Err("a side's last point is not removed; Even clears it".into());
            }
            let index = handle(curve, kind, side.into(), index)?;
            let (curve, outermost) = curve.remove_point(side.into(), index).expect("a side with two points or more gives one up");
            (curve, Some(outermost))
        }
        ResponseEdit::MeasureBoth { neg, pos } => {
            reaches(kind, neg, pos)?;
            (curve.measure_both(kind, neg, pos), None)
        }
        ResponseEdit::MeasureEach { neg, pos } => {
            reaches(kind, neg, pos)?;
            (curve.measure_each(kind, neg, pos), None)
        }
    })
}

/// What the card draws for one axis. Amounts of what is sent are at the axis's sensitivity.
#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct ResponseView {
    pub sensitivity: f64,
    pub sensitivity_set: bool,
    /// Both directions use one side.
    pub linked: bool,
    pub limits: LimitsView,
    pub neg: SideView,
    pub pos: SideView,
    /// The curve from `-limits.input` to `limits.input` of head: `x` the head, `y` the size of
    /// what is sent for it, held to `limits.output`.
    pub samples: Vec<Point>,
}

#[derive(Debug, Clone, Copy, PartialEq, Serialize)]
pub struct LimitsView {
    /// How far the graph goes each way, of head, and how high, of what is sent.
    pub input: f64,
    pub output: f64,
    /// The least "How far you turn your head" goes to for a side with one point.
    pub single_point_min: f64,
    /// How far the head goes each way before a measurement can be used.
    pub measure_min: f64,
}

/// One direction of an axis, as the card shows it.
#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct SideView {
    /// The side has no points: what goes out is what came in, and `handles` is the one handle
    /// drawn on the straight line.
    pub even: bool,
    /// `x` of head, `y` what is sent for it.
    pub handles: Vec<Point>,
    pub points: usize,
    pub can_add: bool,
    pub can_remove: bool,
}

pub fn view(axis: Axis, values: &AxisResponseValues) -> ResponseView {
    let kind = axis.kind();
    let limits = kind.limits();
    let AxisResponseValues { sensitivity, sensitivity_set, curve } = *values;
    let side = |side: Side| SideView {
        even: curve.side(side).is_empty(),
        handles: curve.handles(kind, side).iter().map(|p| Point { x: p.x, y: p.y * sensitivity }).collect(),
        points: curve.side(side).len(),
        can_add: curve.can_add_point(kind, side),
        can_remove: curve.can_remove_point(side),
    };
    let mut samples = vec![Point::default(); SAMPLES];
    curve.sample(kind, sensitivity, &mut samples);
    ResponseView {
        sensitivity,
        sensitivity_set,
        linked: curve.linked,
        limits: LimitsView { input: limits.input, output: limits.output, single_point_min: limits.single_point_min, measure_min: limits.measure_min },
        neg: side(Side::Neg),
        pos: side(Side::Pos),
        samples,
    }
}

fn stored(file: &settings::File, axis: Axis) -> AxisResponseValues {
    *file.webcam().response.get(axis)
}

#[tauri::command]
pub fn webcam_response(state: State<'_, App>, axis: Axis) -> Result<ResponseView, String> {
    state.settings_with(|f| view(axis, &stored(f, axis)))
}

/// An edit as it was made: the settings, what the card now draws for the axis, and the point
/// to select where the edit names one.
#[derive(Debug, Serialize)]
pub struct ResponseEdited {
    settings: settings::View,
    response: ResponseView,
    select: Option<usize>,
}

/// Makes one edit to an axis's curve and stores what it gives, which a running webcam takes at once.
#[tauri::command]
pub async fn edit_webcam_response(app: AppHandle, axis: Axis, edit: ResponseEdit) -> Result<ResponseEdited, SettingsFailure> {
    tauri::async_runtime::spawn_blocking(move || {
        let state = app.state::<App>();
        let before = state.settings_with(|f| stored(f, axis))?;
        let (curve, select) = edited(axis.kind(), &before.curve, before.sensitivity, &edit)?;
        let settings = changed(&app, &Edit::Set { setting: Setting::WebcamResponseCurve { axis, curve } })?;
        let response = view(axis, settings.webcam.response.get(axis));
        Ok(ResponseEdited { settings, response, select })
    })
    .await
    .map_err(|e| SettingsFailure::from(e.to_string()))?
}

#[cfg(test)]
mod tests {
    use super::*;

    const ROTATION: Kind = Kind::Rotation;

    fn curve(linked: bool, pos: &[(f64, f64)], neg: &[(f64, f64)]) -> Curve {
        let points = |side: &[(f64, f64)]| side.iter().map(|&(x, y)| Point { x, y }).collect::<Vec<_>>();
        Curve::from_stored(linked, &points(pos), &points(neg)).unwrap()
    }

    fn after(from: &Curve, gain: f64, edit: ResponseEdit) -> (Curve, Option<usize>) {
        edited(ROTATION, from, gain, &edit).unwrap()
    }

    #[test]
    fn each_edit_is_the_runtimes_rule_with_the_sensitivity_as_its_gain() {
        let even = Curve::default();
        let side = SideName::Pos;
        assert_eq!(after(&even, 1.5, ResponseEdit::SetReach { side, x: 20.0 }), (curve(true, &[(20.0, 30.0)], &[]), None));
        assert_eq!(after(&even, 1.5, ResponseEdit::SetLook { side, shown: 90.0 }), (curve(true, &[(30.0, 60.0)], &[]), None));
        assert_eq!(after(&even, 2.0, ResponseEdit::LookPreset { side, look: 150.0 }), (curve(true, &[(30.0, 75.0)], &[]), None));
        assert_eq!(after(&even, 2.0, ResponseEdit::MovePoint { side, index: 0, x: 40.0, shown_y: 100.0 }), (curve(true, &[(40.0, 50.0)], &[]), None));
        assert_eq!(after(&even, 2.0, ResponseEdit::MovePoint { side, index: 0, x: 400.0, shown_y: 1000.0 }), (curve(true, &[(45.0, 90.0)], &[]), None), "held to the graph");

        let one = curve(true, &[(30.0, 90.0)], &[]);
        assert_eq!(after(&one, 1.0, ResponseEdit::SetLinked { linked: false }), (curve(false, &[(30.0, 90.0)], &[(30.0, 90.0)]), None));
        assert_eq!(after(&one, 1.0, ResponseEdit::Even { side }), (even, None));
        assert_eq!(after(&one, 1.0, ResponseEdit::MeasureBoth { neg: 24.0, pos: 15.0 }), (curve(true, &[(15.0, 45.0)], &[]), None));
        assert_eq!(after(&one, 1.0, ResponseEdit::MeasureEach { neg: 24.0, pos: 15.0 }), (curve(false, &[(15.0, 45.0)], &[(24.0, 72.0)]), None));

        let (two, added) = after(&one, 1.0, ResponseEdit::AddPoint { side });
        assert_eq!((two.pos.len(), added), (2, Some(0)));
        assert_eq!(two.pos[0].x, 15.0);
        assert_eq!(after(&two, 1.0, ResponseEdit::RemovePoint { side, index: 0 }), (one, Some(0)));

        let apart = curve(false, &[(30.0, 90.0)], &[(20.0, 20.0)]);
        assert_eq!(after(&apart, 1.0, ResponseEdit::Even { side: SideName::Neg }), (curve(false, &[(30.0, 90.0)], &[]), None));
    }

    #[test]
    fn an_edit_the_card_should_not_have_offered_is_refused() {
        let one = curve(true, &[(30.0, 90.0)], &[]);
        let side = SideName::Pos;
        let full = curve(true, &[(5.0, 5.0), (12.0, 12.0), (20.0, 20.0), (30.0, 30.0), (45.0, 45.0)], &[]);
        for (from, edit) in [
            (&one, ResponseEdit::MovePoint { side, index: 1, x: 10.0, shown_y: 10.0 }),
            (&one, ResponseEdit::MovePoint { side, index: 0, x: f64::NAN, shown_y: 10.0 }),
            (&one, ResponseEdit::MovePoint { side, index: 0, x: 10.0, shown_y: f64::INFINITY }),
            (&one, ResponseEdit::SetReach { side, x: f64::NAN }),
            (&one, ResponseEdit::SetLook { side, shown: f64::NAN }),
            (&one, ResponseEdit::LookPreset { side, look: 0.0 }),
            (&one, ResponseEdit::LookPreset { side, look: f64::INFINITY }),
            (&one, ResponseEdit::RemovePoint { side, index: 0 }),
            (&full, ResponseEdit::RemovePoint { side, index: 5 }),
            (&full, ResponseEdit::AddPoint { side }),
            (&one, ResponseEdit::MeasureBoth { neg: 4.9, pos: 20.0 }),
            (&one, ResponseEdit::MeasureEach { neg: 20.0, pos: f64::NAN }),
            (&curve(true, &[(1e-300, 1e300)], &[]), ResponseEdit::MeasureBoth { neg: 45.0, pos: 45.0 }),
        ] {
            assert!(edited(ROTATION, from, 1.0, &edit).is_err(), "{edit:?} was taken");
        }
    }

    #[test]
    fn the_page_names_an_edit_by_its_kind() {
        let edit: ResponseEdit = serde_json::from_str(r#"{"kind":"move_point","side":"neg","index":2,"x":12.5,"shown_y":40}"#).unwrap();
        assert_eq!(edit, ResponseEdit::MovePoint { side: SideName::Neg, index: 2, x: 12.5, shown_y: 40.0 });
        let edit: ResponseEdit = serde_json::from_str(r#"{"kind":"measure_each","neg":12,"pos":20}"#).unwrap();
        assert_eq!(edit, ResponseEdit::MeasureEach { neg: 12.0, pos: 20.0 });
    }

    #[test]
    fn the_card_draws_an_even_axis_as_a_straight_line_with_one_handle_each_way() {
        let values = AxisResponseValues { sensitivity: 2.0, sensitivity_set: true, curve: Curve::default() };
        let v = view(Axis::Yaw, &values);
        assert!(v.linked && v.sensitivity_set);
        assert_eq!(v.limits, LimitsView { input: 45.0, output: 180.0, single_point_min: 10.0, measure_min: 5.0 });
        for side in [&v.neg, &v.pos] {
            assert_eq!(*side, SideView { even: true, handles: vec![Point { x: 30.0, y: 60.0 }], points: 0, can_add: true, can_remove: false });
        }
        assert_eq!(v.samples.len(), SAMPLES);
        assert_eq!((v.samples[0], v.samples[SAMPLES / 2], v.samples[SAMPLES - 1]), (Point { x: -45.0, y: 90.0 }, Point { x: 0.0, y: 0.0 }, Point { x: 45.0, y: 90.0 }));
        assert_eq!(view(Axis::Z, &values).limits, LimitsView { input: 20.0, output: 60.0, single_point_min: 5.0, measure_min: 2.0 });
    }

    #[test]
    fn the_card_draws_each_side_of_a_curve_at_the_sensitivity_and_holds_it_to_the_top_of_the_graph() {
        let values = AxisResponseValues { sensitivity: 2.0, sensitivity_set: false, curve: curve(false, &[(10.0, 5.0), (30.0, 120.0)], &[]) };
        let v = view(Axis::Pitch, &values);
        assert!(!v.linked);
        assert_eq!(v.pos, SideView { even: false, handles: vec![Point { x: 10.0, y: 10.0 }, Point { x: 30.0, y: 240.0 }], points: 2, can_add: true, can_remove: true });
        assert!(v.neg.even);
        assert_eq!(v.samples[0], Point { x: -45.0, y: 90.0 }, "the even side takes only the sensitivity");
        assert_eq!(v.samples[SAMPLES - 1], Point { x: 45.0, y: 180.0 }, "held to the top of the graph");
    }
}
