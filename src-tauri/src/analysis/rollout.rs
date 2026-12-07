use rand::{rngs::StdRng, Rng, SeedableRng};
use serde::{Deserialize, Serialize};
use std::sync::atomic::{AtomicBool, Ordering};

use crate::core::{generate_legal_moves, Board, DiceRoll, GameOutcomeType, MoveSequence, Player};

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
pub enum RolloutProfile {
    NativeFast,     // 42 trials
    NativeStandard, // 180..360 trials, adaptive CI_half <= 0.010
    NativeDeep,     // 216..576 trials, adaptive CI_half <= 0.008
    Custom,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct RolloutConfig {
    pub profile: RolloutProfile,
    pub min_trials: usize,
    pub max_trials: usize,
    pub target_ci_half_width: Option<f64>,
    pub stratified_first_roll: bool,
    pub max_steps_per_game: usize,
    pub seed: u64,
}

pub fn build_rollout_config(
    profile: RolloutProfile,
    min_trials: Option<usize>,
    max_trials: Option<usize>,
) -> Result<RolloutConfig, String> {
    let mut config = RolloutConfig::from_profile(profile);
    if profile == RolloutProfile::Custom {
        let min = min_trials.unwrap_or(100);
        let max = max_trials.unwrap_or(1000);
        if min < 2 || max < min || max > 10_000 {
            return Err("Custom rollout trials must satisfy 2 <= minimum <= maximum <= 10000.".into());
        }
        config.min_trials = min;
        config.max_trials = max;
    } else if min_trials.is_some() || max_trials.is_some() {
        return Err("Custom trial bounds are only valid for the Custom rollout profile.".into());
    }
    Ok(config)
}

impl RolloutConfig {
    pub fn from_profile(profile: RolloutProfile) -> Self {
        match profile {
            RolloutProfile::NativeFast => Self {
                profile,
                min_trials: 42,
                max_trials: 42,
                target_ci_half_width: None,
                stratified_first_roll: true,
                max_steps_per_game: 2000,
                seed: 20261128,
            },
            RolloutProfile::NativeStandard => Self {
                profile,
                min_trials: 180,
                max_trials: 360,
                target_ci_half_width: Some(0.010),
                stratified_first_roll: true,
                max_steps_per_game: 2000,
                seed: 20261128,
            },
            RolloutProfile::NativeDeep => Self {
                profile,
                min_trials: 216,
                max_trials: 576,
                target_ci_half_width: Some(0.008),
                stratified_first_roll: true,
                max_steps_per_game: 2000,
                seed: 20261128,
            },
            RolloutProfile::Custom => Self {
                profile,
                min_trials: 100,
                max_trials: 1000,
                target_ci_half_width: Some(0.010),
                stratified_first_roll: true,
                max_steps_per_game: 2000,
                seed: 20261128,
            },
        }
    }
}

pub const HEURISTIC_POLICY_VERSION: &str = "heuristic-playout-v1";

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct RolloutCheckpoint {
    pub job_id: String,
    pub xgid: String,
    pub policy_version: String,
    pub config: RolloutConfig,
    pub completed_trials: usize,
    pub unfinished_games: usize,
    pub total_attempts: usize,
    pub sum_x: f64,
    pub sum_x2: f64,
    pub wins: usize,
    pub gammons: usize,
    pub backgammons: usize,
}

impl RolloutCheckpoint {
    pub fn validate_match(
        &self,
        expected_xgid: &str,
        expected_config: &RolloutConfig,
        expected_policy_version: &str,
    ) -> Result<(), String> {
        if self.xgid != expected_xgid {
            return Err(format!(
                "Checkpoint XGID mismatch: saved '{}' != current '{}'. Refusing to resume.",
                self.xgid, expected_xgid
            ));
        }
        if self.policy_version != expected_policy_version {
            return Err(format!(
                "Checkpoint policy version mismatch: saved '{}' != current '{}'.",
                self.policy_version, expected_policy_version
            ));
        }
        let ci_matches = match (
            self.config.target_ci_half_width,
            expected_config.target_ci_half_width,
        ) {
            (None, None) => true,
            (Some(a), Some(b)) => (a - b).abs() <= 1e-12,
            _ => false,
        };
        if self.config.profile != expected_config.profile
            || self.config.min_trials != expected_config.min_trials
            || self.config.max_trials != expected_config.max_trials
            || !ci_matches
            || self.config.seed != expected_config.seed
            || self.config.stratified_first_roll != expected_config.stratified_first_roll
            || self.config.max_steps_per_game != expected_config.max_steps_per_game
        {
            return Err("Checkpoint configuration/seed/trial-bounds mismatch. Refusing to resume.".into());
        }
        Ok(())
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct RolloutResult {
    pub policy_name: String,
    pub cubeful_supported: bool,
    pub completed_trials: usize,
    pub unfinished_games: usize,
    pub mean_equity: f64,
    pub std_dev: f64,
    pub ci_95_half_width: f64,
    pub ci_95_full_width: f64,
    pub ci_status: String,
    pub win_rate: f64,
    pub gammon_rate: f64,
    pub backgammon_rate: f64,
    pub variance_reduction_applied: bool,
    pub stratified_sampling_applied: bool,
    pub stopped_reason: String,
    pub checkpoint: RolloutCheckpoint,
}

/// Scores one candidate in a single point pass. Keeping both pip totals and the
/// home-board features in the same pass avoids three repeated 24-point scans per move.
fn score_heuristic_board(board: &Board, player: Player) -> i32 {
    let opponent = player.opponent();
    let mut own_pips = (board.bar[player.index()] as u32) * 25;
    let mut opponent_pips = (board.bar[opponent.index()] as u32) * 25;
    let mut positional = (board.bar[opponent.index()] as i32) * 18
        - (board.bar[player.index()] as i32) * 20;

    for point in 1..=24u8 {
        // Both players' relative points map to the same physical array slot
        // after mirroring. Read it once and derive both sides from its sign.
        let physical_index = match player {
            Player::White => (point - 1) as usize,
            Player::Black => (24 - point) as usize,
        };
        let raw = board.points[physical_index];
        let own = if player == Player::White { raw } else { -raw };
        let theirs = if own < 0 { -own } else { 0 };
        if own > 0 {
            own_pips += (own as u32) * (point as u32);
            if own == 1 {
                positional -= 6;
            } else if point <= 6 {
                positional += 8;
            }
        }
        if theirs > 0 {
            let opponent_point = 25 - point;
            opponent_pips += (theirs as u32) * (opponent_point as u32);
        }
    }

    opponent_pips as i32 - own_pips as i32 + positional
}

/// Selects the best legal `MoveSequence` using the native heuristic evaluation (No Neural Network).
pub fn pick_best_heuristic_move(board: &Board, player: Player, dice: DiceRoll) -> Option<MoveSequence> {
    let moves = generate_legal_moves(board, player, dice);
    if moves.len() <= 1 {
        return moves.into_iter().next();
    }
    moves.into_iter().max_by_key(|m| score_heuristic_board(&m.resulting_board, player))
}

/// Heuristic Playout Policy (No Neural Network).
fn pick_playout_move(board: &Board, player: Player, dice: DiceRoll) -> Board {
    pick_best_heuristic_move(board, player, dice)
        .map(|m| m.resulting_board)
        .unwrap_or_else(|| board.clone())
}

fn all_36_rolls() -> Vec<DiceRoll> {
    let mut v = Vec::with_capacity(36);
    for d1 in 1..=6u8 {
        for d2 in 1..=6u8 {
            v.push(DiceRoll { d1, d2 });
        }
    }
    v
}

/// Runs a deterministic, resumable rollout where each attempt uses `seed + total_attempts`
/// so pausing and resuming produces bit-for-bit identical results to a continuous run.
/// Unfinished games exceeding `max_steps_per_game` are excluded (never recorded as 0.0).
pub fn run_rollout_sync(
    checkpoint: RolloutCheckpoint,
    initial_board: &Board,
    perspective: Player,
    cancel_flag: &AtomicBool,
) -> RolloutResult {
    run_rollout_with_hook(checkpoint, initial_board, perspective, cancel_flag, |_| {})
}

/// Deterministic hook variant allowing tests to trigger mid-run cancellation at an exact trial count.
pub fn run_rollout_with_hook<F: FnMut(usize)>(
    mut checkpoint: RolloutCheckpoint,
    initial_board: &Board,
    perspective: Player,
    cancel_flag: &AtomicBool,
    mut on_trial_complete: F,
) -> RolloutResult {
    let rolls_36 = all_36_rolls();
    let mut stopped_reason = "Completed max_trials".to_string();
    let max_attempts_guard = checkpoint.config.max_trials.saturating_mul(3).max(100);

    while checkpoint.completed_trials < checkpoint.config.max_trials {
        if cancel_flag.load(Ordering::SeqCst) {
            stopped_reason = "Paused / Cancelled (checkpoint saved)".into();
            break;
        }
        if checkpoint.total_attempts >= max_attempts_guard {
            stopped_reason = "Stopped: too many unfinished games".into();
            break;
        }

        // Per-attempt deterministic RNG guarantees exact Pause/Resume reproducibility
        let mut rng = StdRng::seed_from_u64(
            checkpoint.config.seed.wrapping_add(checkpoint.total_attempts as u64),
        );
        let attempt_idx = checkpoint.total_attempts;
        checkpoint.total_attempts += 1;

        let mut board = initial_board.clone();
        let mut turn = perspective.opponent();
        let mut step = 0usize;

        while !board.is_game_over() && step < checkpoint.config.max_steps_per_game {
            let dice = if step == 0 && checkpoint.config.stratified_first_roll {
                rolls_36[attempt_idx % 36]
            } else {
                DiceRoll {
                    d1: rng.gen_range(1..=6),
                    d2: rng.gen_range(1..=6),
                }
            };
            board = pick_playout_move(&board, turn, dice);
            turn = turn.opponent();
            step += 1;
        }

        // Never record 0.0 for unfinished games!
        let outcome = match board.outcome() {
            Some(o) => o,
            None => {
                checkpoint.unfinished_games += 1;
                continue;
            }
        };

        let (winner, otype) = outcome;
        let mult = match otype {
            GameOutcomeType::Normal => 1.0,
            GameOutcomeType::Gammon => 2.0,
            GameOutcomeType::Backgammon => 3.0,
        };
        let outcome_val = if winner == perspective {
            checkpoint.wins += 1;
            if otype == GameOutcomeType::Gammon || otype == GameOutcomeType::Backgammon {
                checkpoint.gammons += 1;
            }
            if otype == GameOutcomeType::Backgammon {
                checkpoint.backgammons += 1;
            }
            mult
        } else {
            -mult
        };

        checkpoint.completed_trials += 1;
        checkpoint.sum_x += outcome_val;
        checkpoint.sum_x2 += outcome_val * outcome_val;
        on_trial_complete(checkpoint.completed_trials);

        if checkpoint.completed_trials >= checkpoint.config.min_trials {
            if let Some(target_ci) = checkpoint.config.target_ci_half_width {
                let n = checkpoint.completed_trials as f64;
                let mean = checkpoint.sum_x / n;
                let var = ((checkpoint.sum_x2 - n * mean * mean) / (n - 1.0)).max(0.0);
                let ci_half = 1.96 * (var / n).sqrt();
                if ci_half <= target_ci {
                    stopped_reason = format!(
                        "Reached target Approximate 95% CI half-width <= {:.3} at {} trials",
                        target_ci, checkpoint.completed_trials
                    );
                    break;
                }
            }
        }
    }

    let n = checkpoint.completed_trials.max(1) as f64;
    let mean_equity = if checkpoint.completed_trials > 0 {
        checkpoint.sum_x / n
    } else {
        0.0
    };
    let std_dev = if checkpoint.completed_trials > 1 {
        ((checkpoint.sum_x2 - n * mean_equity * mean_equity) / (n - 1.0))
            .max(0.0)
            .sqrt()
    } else {
        0.0
    };
    let ci_95_half_width = if checkpoint.completed_trials > 1 {
        1.96 * std_dev / n.sqrt()
    } else {
        0.0
    };

    let is_approx_ci = checkpoint.config.stratified_first_roll
        || checkpoint.config.target_ci_half_width.is_some();
    let ci_status = if is_approx_ci {
        "Approximate 95% CI (Stratified / Adaptive Stopping)".into()
    } else {
        "Standard i.i.d. 95% CI".into()
    };

    RolloutResult {
        policy_name: "Heuristic Playout Policy (No NN, Cubeless Only)".into(),
        cubeful_supported: false,
        completed_trials: checkpoint.completed_trials,
        unfinished_games: checkpoint.unfinished_games,
        mean_equity,
        std_dev,
        ci_95_half_width,
        ci_95_full_width: 2.0 * ci_95_half_width,
        ci_status,
        win_rate: if checkpoint.completed_trials > 0 {
            checkpoint.wins as f64 / n
        } else {
            0.0
        },
        gammon_rate: if checkpoint.completed_trials > 0 {
            checkpoint.gammons as f64 / n
        } else {
            0.0
        },
        backgammon_rate: if checkpoint.completed_trials > 0 {
            checkpoint.backgammons as f64 / n
        } else {
            0.0
        },
        variance_reduction_applied: false,
        stratified_sampling_applied: checkpoint.config.stratified_first_roll,
        stopped_reason,
        checkpoint,
    }
}


#[cfg(test)]
mod rollout_scoring_regressions {
    use super::*;

    fn reference_score(board: &Board, player: Player) -> i32 {
        let mut score = board.pip_count(player.opponent()) as i32
            - board.pip_count(player) as i32;
        score += board.bar[player.opponent().index()] as i32 * 18;
        score -= board.bar[player.index()] as i32 * 20;
        for point in 1..=24u8 {
            let count = board.relative_at(player, point);
            if count == 1 {
                score -= 6;
            } else if count >= 2 && point <= 6 {
                score += 8;
            }
        }
        score
    }

    #[test]
    fn single_pass_candidate_score_matches_previous_heuristic_exactly() {
        let mut boards = vec![Board::standard(), Board::empty()];
        boards[1].bar[Player::White.index()] = 2;
        boards[1].bar[Player::Black.index()] = 1;
        boards[1].off[Player::White.index()] = 10;
        boards[1].off[Player::Black.index()] = 12;
        boards[1].set_relative_at(Player::White, 1, 2);
        boards[1].set_relative_at(Player::White, 6, 1);
        boards[1].set_relative_at(Player::White, 8, 3);
        boards[1].set_relative_at(Player::Black, 3, 2);
        boards[1].set_relative_at(Player::Black, 19, 2);

        for board in &boards {
            for player in [Player::White, Player::Black] {
                assert_eq!(
                    score_heuristic_board(board, player),
                    reference_score(board, player),
                    "optimized scoring must preserve the existing heuristic exactly"
                );
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn custom_profile_respects_bounds_and_rejects_invalid_limits() {
        let config = build_rollout_config(RolloutProfile::Custom, Some(250), Some(2500)).unwrap();
        assert_eq!(config.min_trials, 250);
        assert_eq!(config.max_trials, 2500);
        assert!(build_rollout_config(RolloutProfile::Custom, Some(2500), Some(250)).is_err());
        assert!(build_rollout_config(RolloutProfile::Custom, Some(100), Some(10_001)).is_err());
        assert!(build_rollout_config(RolloutProfile::NativeFast, Some(100), None).is_err());
    }
}
