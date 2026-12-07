use serde::{Deserialize, Serialize};
use crate::core::{CheckerStep, Player};

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub enum ErrorClass {
    None,
    Inaccuracy,
    Mistake,
    Blunder,
}

#[derive(Debug, Clone, Copy, Serialize, Deserialize)]
pub struct ErrorThresholds {
    pub inaccuracy: f64,
    pub mistake: f64,
    pub blunder: f64,
}

impl Default for ErrorThresholds {
    fn default() -> Self {
        Self {
            inaccuracy: 0.020,
            mistake: 0.040,
            blunder: 0.080,
        }
    }
}

pub fn classify_error(loss: f64, t: ErrorThresholds) -> ErrorClass {
    if loss >= t.blunder {
        ErrorClass::Blunder
    } else if loss >= t.mistake {
        ErrorClass::Mistake
    } else if loss >= t.inaccuracy {
        ErrorClass::Inaccuracy
    } else {
        ErrorClass::None
    }
}

/// XG2 excludes a "No double" choice from the PR denominator when it is
/// an obvious non-double: the no-double equity is not positive, or it is
/// at least 0.200 EMG better than the best double response.
pub const XG2_OBVIOUS_NO_DOUBLE_MARGIN: f64 = 0.200;

/// XG2 does not count a checker choice when the best and worst legal moves
/// differ by less than 0.001 equity.
pub const XG2_EQUIVALENT_MOVE_MARGIN: f64 = 0.001;

pub fn is_xg2_counted_no_double(no_double_equity: f64, best_double_response: f64) -> Option<bool> {
    if !no_double_equity.is_finite() || !best_double_response.is_finite() {
        return None;
    }
    let no_double_margin = no_double_equity - best_double_response;
    Some(
        no_double_equity > 0.0
            && no_double_margin < XG2_OBVIOUS_NO_DOUBLE_MARGIN - 1e-12,
    )
}

pub fn is_xg2_obvious_checker_move(best_equity: f64, worst_equity: f64) -> Option<bool> {
    if !best_equity.is_finite() || !worst_equity.is_finite() {
        return None;
    }
    Some((best_equity - worst_equity).abs() < XG2_EQUIVALENT_MOVE_MARGIN)
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct TurnAnalysis {
    pub turn_index: u32,
    pub player: Player,
    pub is_cube_decision: bool,
    /// True for forced or XG2-obvious choices excluded from the PR denominator.
    pub is_forced: bool,
    pub best_move: String,
    pub best_steps: Option<Vec<CheckerStep>>,
    pub explanation_fa: String,
    pub played_move: String,
    pub best_equity: f64,
    pub played_equity: f64,
    pub equity_loss_emg: f64,
    pub error_class: ErrorClass,
}

#[derive(Debug, Clone, PartialEq)]
pub struct CubeDecisionComparison {
    pub best_action: String,
    pub played_action: String,
    /// Equities are expressed from the perspective of the player who made the recorded decision.
    pub best_equity: f64,
    pub played_equity: f64,
    pub equity_loss_emg: f64,
}

/// Compares a recorded cube action against GNUbg's cubeful equities.
/// GNUbg reports all three values from the doubler's perspective; take/pass
/// comparisons are inverted for the responding player.
pub fn compare_cube_decision(
    action: &str,
    no_double: f64,
    double_pass: f64,
    double_take: f64,
) -> Option<CubeDecisionComparison> {
    if [no_double, double_pass, double_take].iter().any(|value| !value.is_finite()) {
        return None;
    }

    let best_response_for_doubler = double_take.min(double_pass);
    let best_doubler_equity = no_double.max(best_response_for_doubler);
    let best_doubler_action = if no_double >= best_response_for_doubler {
        "No double"
    } else {
        "Double"
    };

    let (best_action, played_action, best_equity, played_equity) = match action {
        "no_double" => (
            best_doubler_action,
            "No double",
            best_doubler_equity,
            no_double,
        ),
        "double_offer" => (
            best_doubler_action,
            "Double",
            best_doubler_equity,
            best_response_for_doubler,
        ),
        "double_take" => {
            // HedgeHog cube_opponent_takes from src/cube/cube_types.h (MIT License): ties drop.
            let best_is_take = double_take < double_pass;
            (
                if best_is_take { "Take" } else { "Pass" },
                "Take",
                -best_response_for_doubler,
                -double_take,
            )
        }
        "double_pass" => {
            // HedgeHog cube_opponent_takes (src/cube/cube_types.h) is strict: ties drop.
            let best_is_take = double_take < double_pass;
            (
                if best_is_take { "Take" } else { "Pass" },
                "Pass",
                -best_response_for_doubler,
                -double_pass,
            )
        }
        _ => return None,
    };

    let equity_loss_emg = (best_equity - played_equity).max(0.0);
    Some(CubeDecisionComparison {
        best_action: best_action.into(),
        played_action: played_action.into(),
        best_equity,
        played_equity,
        equity_loss_emg,
    })
}

/// Grades the original doubler's response to a pending Beaver. Both
/// equities are from the original doubler's perspective; dropping loses
/// half of the displayed four-times cube.
pub fn compare_beaver_response(
    action: &str,
    take_equity: f64,
    drop_equity: f64,
) -> Option<CubeDecisionComparison> {
    if !take_equity.is_finite() || !drop_equity.is_finite() {
        return None;
    }
    let take_is_best = take_equity >= drop_equity;
    let best_equity = take_equity.max(drop_equity);
    let (best_action, played_action, played_equity) = match action {
        "beaver_take" => (
            if take_is_best { "Take Beaver" } else { "Drop Beaver" },
            "Take Beaver",
            take_equity,
        ),
        "beaver_pass" => (
            if take_is_best { "Take Beaver" } else { "Drop Beaver" },
            "Drop Beaver",
            drop_equity,
        ),
        _ => return None,
    };
    Some(CubeDecisionComparison {
        best_action: best_action.into(),
        played_action: played_action.into(),
        best_equity,
        played_equity,
        equity_loss_emg: (best_equity - played_equity).max(0.0),
    })
}

/// Grades an ordinary cube decision when the responder also has the
/// Beaver option. GNUbg's standard take/pass equities are supplemented by
/// the best response to the four-times cube, all from the original
/// doubler's perspective.
pub fn compare_beaver_enabled_cube_decision(
    action: &str,
    no_double_equity: f64,
    double_pass_equity: f64,
    double_take_equity: f64,
    beaver_take_equity: f64,
    beaver_drop_equity: f64,
) -> Option<CubeDecisionComparison> {
    if [
        no_double_equity,
        double_pass_equity,
        double_take_equity,
        beaver_take_equity,
        beaver_drop_equity,
    ]
    .iter()
    .any(|value| !value.is_finite())
    {
        return None;
    }

    let beaver_doubler_equity = beaver_take_equity.max(beaver_drop_equity);
    let best_double_response = double_pass_equity
        .min(double_take_equity)
        .min(beaver_doubler_equity);
    let best_doubler_equity = no_double_equity.max(best_double_response);
    let best_doubler_action = if no_double_equity >= best_double_response {
        "No double"
    } else {
        "Double"
    };

    let (best_action, played_action, best_equity, played_equity) = match action {
        "no_double" => (
            best_doubler_action,
            "No double",
            best_doubler_equity,
            no_double_equity,
        ),
        "double_offer" => (
            best_doubler_action,
            "Double",
            best_doubler_equity,
            best_double_response,
        ),
        "double_take" | "double_pass" => {
            let response_options = [
                ("Take", -double_take_equity),
                ("Pass", -double_pass_equity),
                ("Beaver", -beaver_doubler_equity),
            ];
            let (best_response, best_response_equity) = response_options
                .iter()
                .max_by(|a, b| a.1.partial_cmp(&b.1).unwrap_or(std::cmp::Ordering::Equal))?;
            let played_equity = if action == "double_take" {
                -double_take_equity
            } else {
                -double_pass_equity
            };
            (*best_response, if action == "double_take" { "Take" } else { "Pass" }, *best_response_equity, played_equity)
        }
        _ => return None,
    };

    Some(CubeDecisionComparison {
        best_action: best_action.into(),
        played_action: played_action.into(),
        best_equity,
        played_equity,
        equity_loss_emg: (best_equity - played_equity).max(0.0),
    })
}

/// Grades the responder's choice to beaver rather than take or pass the
/// original double. The three resulting equities are normalized to the
/// original doubler's perspective, so the responder chooses the smallest.
pub fn compare_beaver_offer_decision(
    action: &str,
    double_pass_equity: f64,
    double_take_equity: f64,
    beaver_take_equity: f64,
    beaver_drop_equity: f64,
) -> Option<CubeDecisionComparison> {
    if [
        double_pass_equity,
        double_take_equity,
        beaver_take_equity,
        beaver_drop_equity,
    ]
    .iter()
    .any(|value| !value.is_finite())
    {
        return None;
    }
    if action != "beaver_offer" && action != "beaver" {
        return None;
    }

    let beaver_equity_for_doubler = beaver_take_equity.max(beaver_drop_equity);
    let alternatives = [
        ("Pass", double_pass_equity),
        ("Take", double_take_equity),
        ("Beaver", beaver_equity_for_doubler),
    ];
    let (best_action, best_doubler_equity) = alternatives
        .iter()
        .min_by(|a, b| a.1.partial_cmp(&b.1).unwrap_or(std::cmp::Ordering::Equal))?;
    let responder_best_equity = -*best_doubler_equity;
    let responder_played_equity = -beaver_equity_for_doubler;

    Some(CubeDecisionComparison {
        best_action: (*best_action).into(),
        played_action: "Beaver".into(),
        best_equity: responder_best_equity,
        played_equity: responder_played_equity,
        equity_loss_emg: (responder_best_equity - responder_played_equity).max(0.0),
    })
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct GameSummary {
    pub total_decisions: usize,
    pub checker_decisions: usize,
    pub cube_decisions: usize,
    pub total_error_emg: f64,
    pub checker_error_emg: f64,
    pub cube_error_emg: f64,
    /// Provisional PR = 500 * (total_error_emg / total_decisions)
    pub provisional_pr: Option<f64>,
    pub checker_pr: Option<f64>,
    pub cube_pr: Option<f64>,
    pub inaccuracies: usize,
    pub mistakes: usize,
    pub blunders: usize,
    /// Per-decision evidence used to build the report; forced and XG2-obvious choices are excluded.
    pub decisions: Vec<TurnAnalysis>,
    pub note: String,
}

pub fn compute_game_summary(analyses: &[TurnAnalysis]) -> GameSummary {
    let mut checker_decisions = 0usize;
    let mut cube_decisions = 0usize;
    let mut checker_error_emg = 0.0;
    let mut cube_error_emg = 0.0;
    let mut inaccuracies = 0usize;
    let mut mistakes = 0usize;
    let mut blunders = 0usize;

    for a in analyses {
        if a.is_forced {
            continue;
        }
        let loss = a.equity_loss_emg.max(0.0);
        if a.is_cube_decision {
            cube_decisions += 1;
            cube_error_emg += loss;
        } else {
            checker_decisions += 1;
            checker_error_emg += loss;
        }
        match a.error_class {
            ErrorClass::Inaccuracy => inaccuracies += 1,
            ErrorClass::Mistake => mistakes += 1,
            ErrorClass::Blunder => blunders += 1,
            ErrorClass::None => {}
        }
    }

    let total_decisions = checker_decisions + cube_decisions;
    let total_error_emg = checker_error_emg + cube_error_emg;

    let provisional_pr = if total_decisions > 0 {
        Some(500.0 * (total_error_emg / total_decisions as f64))
    } else {
        None
    };
    let checker_pr = if checker_decisions > 0 {
        Some(500.0 * (checker_error_emg / checker_decisions as f64))
    } else {
        None
    };
    let cube_pr = if cube_decisions > 0 {
        Some(500.0 * (cube_error_emg / cube_decisions as f64))
    } else {
        None
    };

    GameSummary {
        total_decisions,
        checker_decisions,
        cube_decisions,
        total_error_emg,
        checker_error_emg,
        cube_error_emg,
        provisional_pr,
        checker_pr,
        cube_pr,
        inaccuracies,
        mistakes,
        blunders,
        decisions: analyses.iter().filter(|a| !a.is_forced).cloned().collect(),
        note: "Provisional engine-backed decision report; XG2 reference calibration is pending."
            .into(),
    }
}


#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn xg2_pr_denominator_excludes_only_obvious_no_double_choices() {
        assert_eq!(is_xg2_counted_no_double(0.10, -0.05), Some(true));
        assert_eq!(is_xg2_counted_no_double(0.30, 0.10), Some(false));
        assert_eq!(is_xg2_counted_no_double(-0.02, -0.10), Some(false));
        assert_eq!(is_xg2_counted_no_double(0.20, 0.0), Some(false));
        assert_eq!(is_xg2_counted_no_double(f64::NAN, 0.0), None);
    }

    #[test]
    fn xg2_checker_decision_is_obvious_when_all_moves_are_equivalent() {
        assert_eq!(is_xg2_obvious_checker_move(0.123, 0.1225), Some(true));
        assert_eq!(is_xg2_obvious_checker_move(0.123, 0.121), Some(false));
        assert_eq!(is_xg2_obvious_checker_move(f64::INFINITY, 0.0), None);
    }

    #[test]
    fn cube_decision_comparison_scores_doubler_and_responder_perspectives() {
        let no_double = compare_cube_decision("no_double", 0.20, 1.0, 0.10).unwrap();
        assert_eq!(no_double.best_action, "No double");
        assert!((no_double.equity_loss_emg - 0.0).abs() < 0.0001);

        let missed_double = compare_cube_decision("no_double", 0.05, 1.0, 0.20).unwrap();
        assert_eq!(missed_double.best_action, "Double");
        assert!((missed_double.equity_loss_emg - 0.15).abs() < 0.0001);

        let correct_double = compare_cube_decision("double_offer", 0.05, 1.0, 0.20).unwrap();
        assert_eq!(correct_double.best_action, "Double");
        assert_eq!(correct_double.played_action, "Double");
        assert!((correct_double.equity_loss_emg - 0.0).abs() < 0.0001);

        let wrong_double = compare_cube_decision("double_offer", 0.20, 1.0, 0.10).unwrap();
        assert_eq!(wrong_double.best_action, "No double");
        assert!((wrong_double.equity_loss_emg - 0.10).abs() < 0.0001);

        let wrong_take = compare_cube_decision("double_take", 0.0, 1.0, 1.10).unwrap();
        assert_eq!(wrong_take.best_action, "Pass");
        assert_eq!(wrong_take.played_action, "Take");
        assert!((wrong_take.equity_loss_emg - 0.10).abs() < 0.0001);

        let wrong_pass = compare_cube_decision("double_pass", 0.0, 1.0, 0.70).unwrap();
        assert_eq!(wrong_pass.best_action, "Take");
        assert_eq!(wrong_pass.played_action, "Pass");
        assert!((wrong_pass.equity_loss_emg - 0.30).abs() < 0.0001);
    }

    #[test]
    fn cube_decision_comparison_rejects_non_finite_equities_and_unknown_actions() {
        assert!(compare_cube_decision("double_take", f64::NAN, 1.0, 0.0).is_none());
        assert!(compare_cube_decision("beaver", 0.0, 1.0, 0.0).is_none());
    }

    #[test]
    fn cube_take_pass_ties_follow_hedgehog_strict_drop_rule() {
        let played_take = compare_cube_decision("double_take", 0.0, 1.0, 1.0).unwrap();
        assert_eq!(played_take.best_action, "Pass");
        assert_eq!(played_take.equity_loss_emg, 0.0);

        let played_pass = compare_cube_decision("double_pass", 0.0, 1.0, 1.0).unwrap();
        assert_eq!(played_pass.best_action, "Pass");
        assert_eq!(played_pass.equity_loss_emg, 0.0);
    }

    #[test]
    fn beaver_response_compares_take_and_drop_at_the_four_cube_value() {
        let good_take = compare_beaver_response("beaver_take", -0.4, -0.5).unwrap();
        assert_eq!(good_take.best_action, "Take Beaver");
        assert_eq!(good_take.played_action, "Take Beaver");
        assert_eq!(good_take.equity_loss_emg, 0.0);

        let bad_take = compare_beaver_response("beaver_take", -0.6, -0.5).unwrap();
        assert_eq!(bad_take.best_action, "Drop Beaver");
        assert!((bad_take.equity_loss_emg - 0.1).abs() < 1e-9);

        let bad_drop = compare_beaver_response("beaver_pass", -0.4, -0.5).unwrap();
        assert_eq!(bad_drop.best_action, "Take Beaver");
        assert!((bad_drop.equity_loss_emg - 0.1).abs() < 1e-9);
        assert!(compare_beaver_response("beaver_take", f64::NAN, -0.5).is_none());
    }

    #[test]
    fn ordinary_cube_decisions_include_the_beaver_response_as_a_real_option() {
        let missed_beaver = compare_beaver_enabled_cube_decision(
            "double_take", 0.0, 1.0, 0.2, -1.5, -2.0
        ).unwrap();
        assert_eq!(missed_beaver.best_action, "Beaver");
        assert_eq!(missed_beaver.played_action, "Take");
        // Equities are converted to the responder's perspective: Beaver is
        // +1.5 while taking the original double is -0.2, a 1.7 EMG gap.
        assert!((missed_beaver.equity_loss_emg - 1.7).abs() < 1e-9);

        let best_no_double = compare_beaver_enabled_cube_decision(
            "double_offer", 0.2, 1.0, 0.1, 0.3, -2.0
        ).unwrap();
        assert_eq!(best_no_double.best_action, "No double");
        assert!(best_no_double.equity_loss_emg > 0.0);

        assert!(compare_beaver_enabled_cube_decision(
            "double_take", f64::NAN, 1.0, 0.0, 0.0, -2.0
        ).is_none());
    }

    #[test]
    fn beaver_offer_is_compared_against_take_and_pass_from_responder_view() {
        // Original doubler's outcomes: pass +1, take +0.2, and after a
        // Beaver the doubler optimally chooses between -1.5 and -2.0.
        let result = compare_beaver_offer_decision(
            "beaver_offer", 1.0, 0.2, -1.5, -2.0
        ).unwrap();
        assert_eq!(result.best_action, "Beaver");
        assert_eq!(result.played_action, "Beaver");
        assert_eq!(result.equity_loss_emg, 0.0);

        let suboptimal_beaver = compare_beaver_offer_decision(
            "beaver_offer", -0.5, -0.2, 0.1, -2.0
        ).unwrap();
        assert_eq!(suboptimal_beaver.best_action, "Pass");
        assert!(suboptimal_beaver.equity_loss_emg > 0.0);
        assert!(compare_beaver_offer_decision(
            "beaver_offer", f64::NAN, 0.0, 0.0, -2.0
        ).is_none());
    }

    #[test]
    fn summary_retains_non_forced_decision_evidence() {
        let decision = TurnAnalysis {
            turn_index: 7,
            player: Player::White,
            is_cube_decision: false,
            is_forced: false,
            best_move: "13/8 6/5".into(),
            best_steps: None,
            explanation_fa: "توضیح آزمایشی".into(),
            played_move: "13/9 6/5".into(),
            best_equity: 0.12,
            played_equity: 0.01,
            equity_loss_emg: 0.11,
            error_class: ErrorClass::Blunder,
        };
        let forced = TurnAnalysis {
            turn_index: 8,
            player: Player::Black,
            is_cube_decision: false,
            is_forced: true,
            best_move: "bar/22".into(),
            best_steps: None,
            explanation_fa: String::new(),
            played_move: "bar/22".into(),
            best_equity: 0.0,
            played_equity: 0.0,
            equity_loss_emg: 0.0,
            error_class: ErrorClass::None,
        };
        let summary = compute_game_summary(&[decision, forced]);
        assert_eq!(summary.decisions.len(), 1);
        assert_eq!(summary.decisions[0].turn_index, 7);
        assert_eq!(summary.decisions[0].error_class, ErrorClass::Blunder);
    }
}
