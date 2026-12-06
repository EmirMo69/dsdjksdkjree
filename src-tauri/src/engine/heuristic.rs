use crate::analysis::{pick_best_heuristic_move, HEURISTIC_POLICY_VERSION};
use crate::core::{generate_legal_moves, CheckerStep, MatchState};
use super::contract::{
    BackgammonEngine, EngineCapabilities, EngineInfo, HintAnalysisResult, ProbabilityVector,
    RankedMoveEval,
};

#[derive(Debug, Default)]
pub struct HeuristicEngine;

impl HeuristicEngine {
    pub fn new() -> Self {
        Self
    }
}

impl BackgammonEngine for HeuristicEngine {
    fn id(&self) -> &'static str {
        "heuristic-internal"
    }

    fn info(&self) -> EngineInfo {
        EngineInfo {
            capabilities: EngineCapabilities {
                engine_id: self.id().to_string(),
                display_name: "Built-in Heuristic Engine".to_string(),
                version: Some(HEURISTIC_POLICY_VERSION.to_string()),
                integration_kind: "native".to_string(),
                max_lookahead_rolls: 0,
                supports_rollout: true,
                supports_bearoff_db: false,
                is_ready: true,
            },
            executable_path: None,
            notes: "Internal zero-dependency heuristic evaluator (fallback when external NN engine is unavailable).".to_string(),
        }
    }

    fn analyze_hint(
        &self,
        state: &MatchState,
        _lookahead_rolls: u8,
        max_moves: usize,
    ) -> Result<HintAnalysisResult, String> {
        let dice = state
            .dice
            .ok_or_else(|| "Cannot analyze move without active dice.".to_string())?;
        let legal = generate_legal_moves(&state.board, state.turn, dice);
        if legal.is_empty() {
            return Err("No legal moves available.".into());
        }

        let best = pick_best_heuristic_move(&state.board, state.turn, dice);
        let mut moves = Vec::new();
        if let Some(best_seq) = best {
            let notation = best_seq
                .steps
                .iter()
                .map(|s| format!("{}/{}", s.from, s.to))
                .collect::<Vec<_>>()
                .join(" ");
            moves.push(RankedMoveEval {
                rank: 1,
                move_notation: notation,
                steps: Some(best_seq.steps),
                probabilities: ProbabilityVector {
                    p0_win: 0.5,
                    p1_win_gammon: 0.0,
                    p2_win_bg: 0.0,
                    p3_lose_gammon: 0.0,
                    p4_lose_bg: 0.0,
                },
                equity_kind: "Heuristic".to_string(),
                engine_equity: 0.0,
                equity_diff: Some(0.0),
                cubeless_equity: 0.0,
                depth_label: "Heuristic 0-ply".to_string(),
            });
        }

        moves.truncate(max_moves.max(1));
        Ok(HintAnalysisResult {
            engine_id: self.id().to_string(),
            engine_version: Some(HEURISTIC_POLICY_VERSION.to_string()),
            lookahead_rolls: 0,
            native_ply_label: "Heuristic 0-ply".to_string(),
            elapsed_ms: 0,
            moves,
            raw_output: String::new(),
        })
    }

    fn pick_best_move(&self, state: &MatchState) -> Option<Vec<CheckerStep>> {
        let dice = state.dice?;
        pick_best_heuristic_move(&state.board, state.turn, dice).map(|m| m.steps)
    }
}
