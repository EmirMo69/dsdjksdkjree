use serde::{Deserialize, Serialize};
use crate::core::Player;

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

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct TurnAnalysis {
    pub turn_index: u32,
    pub player: Player,
    pub is_cube_decision: bool,
    pub is_forced: bool,
    pub best_move: String,
    pub played_move: String,
    pub best_equity: f64,
    pub played_equity: f64,
    pub equity_loss_emg: f64,
    pub error_class: ErrorClass,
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
    /// Per-decision evidence used to build the report; forced moves are excluded.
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
        note: "Cubeless checker-move-only provisional PR; cube decisions are not included. Backed by the active Engine Adapter and pending XG2 reference calibration."
            .into(),
    }
}


#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn summary_retains_non_forced_decision_evidence() {
        let decision = TurnAnalysis {
            turn_index: 7,
            player: Player::White,
            is_cube_decision: false,
            is_forced: false,
            best_move: "13/8 6/5".into(),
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
