use serde::{Deserialize, Serialize};
use crate::core::{Board, DiceRoll, Player};

/// Standard 5-element cumulative probability output contract:
/// p0 = P(win any)
/// p1 = P(win gammon or backgammon)
/// p2 = P(win backgammon)
/// p3 = P(lose gammon or backgammon)
/// p4 = P(lose backgammon)
#[derive(Debug, Clone, Copy, PartialEq, Serialize, Deserialize)]
pub struct ProbabilityVector {
    pub p0_win: f64,
    pub p1_win_gammon: f64,
    pub p2_win_bg: f64,
    pub p3_lose_gammon: f64,
    pub p4_lose_bg: f64,
}

impl ProbabilityVector {
    pub fn validate(&self) -> Result<(), String> {
        let vals = [
            self.p0_win,
            self.p1_win_gammon,
            self.p2_win_bg,
            self.p3_lose_gammon,
            self.p4_lose_bg,
        ];
        if vals.iter().any(|v| !v.is_finite() || *v < 0.0 || *v > 1.0) {
            return Err("Probability values must be finite and in [0, 1].".into());
        }
        if self.p2_win_bg > self.p1_win_gammon + 1e-9 || self.p1_win_gammon > self.p0_win + 1e-9 {
            return Err("Invalid win probability ordering: p2 <= p1 <= p0 violated.".into());
        }
        if self.p4_lose_bg > self.p3_lose_gammon + 1e-9
            || self.p3_lose_gammon > (1.0 - self.p0_win) + 1e-9
        {
            return Err("Invalid loss probability ordering: p4 <= p3 <= 1 - p0 violated.".into());
        }
        Ok(())
    }

    /// Exact Cubeless Money Equity:
    /// E = (2*p0 - 1) + (p1 - p3) + (p2 - p4)
    pub fn cubeless_money_equity(&self) -> f64 {
        (2.0 * self.p0_win - 1.0)
            + (self.p1_win_gammon - self.p3_lose_gammon)
            + (self.p2_win_bg - self.p4_lose_bg)
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct EngineCapabilities {
    pub engine_id: String,
    pub display_name: String,
    pub integration_kind: String, // "native" | "external_process"
    pub max_lookahead_rolls: u8,
    pub supports_rollout: bool,
    pub supports_bearoff_db: bool,
    pub is_ready: bool,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct EngineInfo {
    pub capabilities: EngineCapabilities,
    pub notes: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct EvaluationResult {
    pub probabilities: ProbabilityVector,
    pub cubeless_equity: f64,
    pub lookahead_rolls: u8,
    pub engine_id: String,
}

/// Abstract Engine Adapter trait.
/// Phase 0/1 defines the strict contract; no fake or mock numbers are ever returned.
pub trait EngineAdapter: Send + Sync {
    fn info(&self) -> EngineInfo;

    fn evaluate_position(
        &self,
        board: &Board,
        turn: Player,
        lookahead_rolls: u8,
    ) -> Result<EvaluationResult, String>;

    fn rank_moves(
        &self,
        board: &Board,
        turn: Player,
        dice: DiceRoll,
        lookahead_rolls: u8,
    ) -> Result<Vec<(Vec<crate::core::CheckerStep>, EvaluationResult)>, String>;
}
