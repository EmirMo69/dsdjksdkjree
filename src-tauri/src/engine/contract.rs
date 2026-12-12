use serde::{Deserialize, Serialize};
use crate::core::{Board, CheckerStep, DiceRoll, MatchState, Player};

/// Standard 5-element cumulative probability output contract (from Player-on-Roll perspective):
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
        // Allow small rounding tolerance (0.002) for 3-decimal text outputs from external CLI engines
        if self.p2_win_bg > self.p1_win_gammon + 0.002 || self.p1_win_gammon > self.p0_win + 0.002 {
            return Err(format!(
                "Invalid win probability ordering: p2={} <= p1={} <= p0={} violated.",
                self.p2_win_bg, self.p1_win_gammon, self.p0_win
            ));
        }
        if self.p4_lose_bg > self.p3_lose_gammon + 0.002
            || self.p3_lose_gammon > (1.0 - self.p0_win) + 0.002
        {
            return Err(format!(
                "Invalid loss probability ordering: p4={} <= p3={} <= 1-p0={} violated.",
                self.p4_lose_bg,
                self.p3_lose_gammon,
                1.0 - self.p0_win
            ));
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
    pub version: Option<String>,
    pub integration_kind: String, // "native" | "external_process"
    pub max_lookahead_rolls: u8,
    pub supports_rollout: bool,
    pub supports_bearoff_db: bool,
    pub is_ready: bool,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct EngineInfo {
    pub capabilities: EngineCapabilities,
    pub executable_path: Option<String>,
    pub notes: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct EvaluationResult {
    pub probabilities: ProbabilityVector,
    pub engine_equity: Option<f64>,
    pub cubeless_equity: f64,
    pub lookahead_rolls: u8,
    pub native_ply_label: String,
    pub engine_id: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct RankedMoveEval {
    pub rank: usize,
    pub move_notation: String,
    #[serde(default)]
    pub steps: Option<Vec<CheckerStep>>,
    pub probabilities: ProbabilityVector,
    pub equity_kind: String, // "Cubeful" | "Cubeless"
    pub engine_equity: f64,
    pub equity_diff: Option<f64>,
    pub cubeless_equity: f64,
    pub depth_label: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct CubeHintAnalysis {
    pub no_double_equity: f64,
    pub double_pass_equity: f64,
    pub double_take_equity: f64,
    pub proper_cube_action: Option<String>,
    pub lookahead_rolls: u8,
    pub elapsed_ms: u64,
    pub engine_version: Option<String>,
    pub raw_output: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct HintAnalysisResult {
    pub engine_id: String,
    pub engine_version: Option<String>,
    pub lookahead_rolls: u8,
    pub native_ply_label: String,
    pub elapsed_ms: u64,
    pub moves: Vec<RankedMoveEval>,
    pub raw_output: String,
}

/// Abstract Engine Adapter trait.
/// No fake or mock numbers are ever returned.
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

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum EngineKind {
    Auto,
    Gnubg,
    Heuristic,
}

impl EngineKind {
    pub fn from_setting_str(s: &str) -> Self {
        match s.trim().to_ascii_lowercase().as_str() {
            "gnubg" => Self::Gnubg,
            "heuristic" => Self::Heuristic,
            _ => Self::Auto,
        }
    }

    pub fn as_setting_str(self) -> &'static str {
        match self {
            Self::Auto => "auto",
            Self::Gnubg => "gnubg",
            Self::Heuristic => "heuristic",
        }
    }
}

/// Unified interchangeable Backgammon engine interface for AI move selection & hint evaluation.
pub trait BackgammonEngine: Send + Sync {
    fn id(&self) -> &'static str;
    fn info(&self) -> EngineInfo;
    fn analyze_hint(
        &self,
        state: &MatchState,
        lookahead_rolls: u8,
        max_moves: usize,
    ) -> Result<HintAnalysisResult, String>;
    fn pick_best_move(&self, state: &MatchState) -> Option<Vec<CheckerStep>>;
}
