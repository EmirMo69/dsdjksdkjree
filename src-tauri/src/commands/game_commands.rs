use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use serde::{Deserialize, Serialize};
use tauri::State;

use crate::analysis::{
    classify_error, is_xg2_counted_no_double, is_xg2_obvious_checker_move, compare_beaver_enabled_cube_decision, compare_beaver_offer_decision, compare_beaver_response, compare_cube_decision, compute_game_summary, explain_move_difference_fa,
    build_rollout_config, run_rollout_sync, ErrorThresholds, GameSummary, MatchEquityTable, RolloutCheckpoint,
    RolloutProfile, RolloutResult, TurnAnalysis, HEURISTIC_POLICY_VERSION,
};
use crate::core::{
    decode_ogid, decode_ogxm, decode_xgid, encode_ogid, encode_ogxm, encode_xgid,
    generate_legal_moves, is_valid_partial_step_sequence, validate_and_apply_step_sequence, Board, CheckerStep, CubeDecisionContext, DiceRoll, GameMode,
    MatchState, MoveSequence, Player, ResignationLevel, ResignationOffer, TurnPhase, TurnRecord, ClockConfig, ClockState,
    should_accept_xg2_resignation,
};
use crate::engine::{
    resolve_gnubg_notation_steps, BackgammonEngine, CubeHintAnalysis, EngineInfo, EngineKind, GnuBgAdapter, HeuristicEngine, HintAnalysisResult, ProbabilityVector,
};
use crate::storage::{is_unfinished_resumable, Database, SavedMatchSummary};

pub struct AppState {
    pub current_match: Mutex<MatchState>,
    pub db: Mutex<Database>,
    pub gnubg: Arc<GnuBgAdapter>,
    pub active_engine: Mutex<EngineKind>,
    pub rollout_cancel: Arc<AtomicBool>,
    pub ai_turn_generation: Arc<AtomicU64>,
    pub pending_steps: Mutex<Vec<CheckerStep>>,
    pub dice_swapped: Mutex<bool>,
    pub vs_computer: Mutex<bool>,
    pub last_autosave_digest: Mutex<Option<String>>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ResumePromptInfo {
    pub mode: String,
    pub target_score: u32,
    pub score_white: u32,
    pub score_black: u32,
    pub game_number: u32,
    pub turn: Player,
    pub vs_computer: bool,
    pub updated_at: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ResumeGamePayload {
    pub snapshot: MatchSnapshot,
    pub pending_steps: Vec<CheckerStep>,
    pub dice_swapped: bool,
    pub vs_computer: bool,
}

fn persist_autosave_snapshot(
    app: &AppState,
    state: MatchState,
    pending: Vec<CheckerStep>,
    dice_swapped: bool,
    vs_computer: bool,
) -> Result<(), String> {
    let digest = format!(
        "{}|{:?}|{}|{}",
        serde_json::to_string(&state).unwrap_or_default(),
        pending,
        dice_swapped,
        vs_computer
    );
    {
        let last = app
            .last_autosave_digest
            .lock()
            .map_err(|_| "Digest lock poisoned")?;
        if last.as_deref() == Some(digest.as_str()) {
            return Ok(());
        }
    }

    {
        let mut db = app.db.lock().map_err(|_| "DB lock poisoned")?;
        db.save_autosave(&state, &pending, dice_swapped, vs_computer)?;
    }

    if let Ok(mut last) = app.last_autosave_digest.lock() {
        *last = Some(digest);
    }
    Ok(())
}

fn resume_clock_for_active_match(state: &mut MatchState, vs_computer: bool, now: u64) {
    // Autosaves are snapshots, not wall-clock leases. Never charge time spent
    // while the application was closed (including an unclean shutdown).
    state.clock.running = false;
    state.clock.paused = false;
    state.clock.last_tick_ms = now;
    state.clock.mark_persisted(now);
    if !matches!(state.phase, TurnPhase::OpeningRoll | TurnPhase::GameOver | TurnPhase::MatchOver) {
        let clock_owner = state.clock.active_player;
        state.clock.resume(now, clock_owner);
        state.clock.suspend_computer_turn(vs_computer, now);
    }
}

/// Apply a live-game transition to a private copy, persist the complete
/// resulting state, and only then publish it to the in-memory match/UI.
fn transition_match_and_persist<F>(
    app: &AppState,
    reset_pending: bool,
    transition: F,
) -> Result<MatchSnapshot, String>
where
    F: FnOnce(&mut MatchState) -> Result<(), String>,
{
    let snapshot = {
        // Keep the same global lock order as autosave and match lifecycle code.
        let mut current = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        let mut pending = app.pending_steps.lock().map_err(|_| "Pending lock poisoned")?;
        let mut dice_swapped = app.dice_swapped.lock().map_err(|_| "Swapped lock poisoned")?;
        let vs_computer = *app.vs_computer.lock().map_err(|_| "Mode lock poisoned")?;
        let mut db = app.db.lock().map_err(|_| "DB lock poisoned")?;

        let mut next = current.clone();
        let now = crate::core::clock::now_ms();
        let previous_player = next.turn;
        let previous_phase = next.phase;
        let timed_out = next.clock.settle(now);
        if timed_out {
            next.resolve_clock_timeout()?;
        } else {
            transition(&mut next)?;
            next.clock.transition(previous_player, previous_phase, next.turn, next.phase, now);
        }
        next.clock.suspend_computer_turn(vs_computer, now);
        // A flag ends the current staged turn; never resurrect its uncommitted
        // checker prefix or die orientation after the timeout is resolved.
        let clear_transient_turn = reset_pending || timed_out;
        // Never persist or publish a state that violates Play invariants.
        next.validate_for_play()?;
        let next_pending = if clear_transient_turn { Vec::new() } else { pending.clone() };
        let next_dice_swapped = if clear_transient_turn { false } else { *dice_swapped };
        next.clock.mark_persisted(now);

        // A failed SQLite write leaves the live state and transient UI data intact.
        db.save_autosave(&next, &next_pending, next_dice_swapped, vs_computer)?;

        *current = next;
        if clear_transient_turn {
            pending.clear();
            *dice_swapped = false;
        }
        build_snapshot(&current)
    };

    if let Ok(mut last) = app.last_autosave_digest.lock() {
        *last = None;
    }
    Ok(snapshot)
}


/// Apply an AI decision only if its analyzed position and generation are still
/// current. Persist the private successor before publishing it to live state.
fn transition_ai_match_and_persist<F>(
    app: &AppState,
    expected: &MatchState,
    expected_generation: u64,
    expected_phase: TurnPhase,
    reset_pending: bool,
    transition: F,
) -> Result<MatchSnapshot, String>
where
    F: FnOnce(&mut MatchState) -> Result<(), String>,
{
    let snapshot = {
        let mut current = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        if !ai_request_is_current(
            app.ai_turn_generation.load(Ordering::SeqCst),
            expected_generation,
            &current,
            expected,
            expected_phase,
        ) {
            return Ok(build_snapshot(&current));
        }
        let mut pending = app.pending_steps.lock().map_err(|_| "Pending lock poisoned")?;
        let mut dice_swapped = app.dice_swapped.lock().map_err(|_| "Swapped lock poisoned")?;
        let vs_computer = *app.vs_computer.lock().map_err(|_| "Mode lock poisoned")?;
        let mut db = app.db.lock().map_err(|_| "DB lock poisoned")?;

        // Engine selection can invalidate the generation without taking the
        // match lock. Recheck after the last potentially blocking lock so an
        // old AI result cannot commit after an engine switch.
        if !ai_request_is_current(
            app.ai_turn_generation.load(Ordering::SeqCst),
            expected_generation,
            &current,
            expected,
            expected_phase,
        ) {
            return Ok(build_snapshot(&current));
        }

        let mut next = current.clone();
        let now = crate::core::clock::now_ms();
        let previous_player = next.turn;
        let previous_phase = next.phase;
        if next.clock.settle(now) {
            next.resolve_clock_timeout()?;
        } else {
            transition(&mut next)?;
        }
        next.clock.transition(previous_player, previous_phase, next.turn, next.phase, now);
        next.clock.suspend_computer_turn(vs_computer, now);
        // Never persist or publish a state that violates Play invariants.
        next.validate_for_play()?;
        let next_pending = if reset_pending { Vec::new() } else { pending.clone() };
        let next_dice_swapped = if reset_pending { false } else { *dice_swapped };
        db.save_autosave(&next, &next_pending, next_dice_swapped, vs_computer)?;

        *current = next;
        if reset_pending {
            pending.clear();
            *dice_swapped = false;
        }
        build_snapshot(&current)
    };

    if let Ok(mut last) = app.last_autosave_digest.lock() {
        *last = None;
    }
    Ok(snapshot)
}

pub fn persist_autosave_state(app: &AppState, reset_pending: bool) -> Result<(), String> {
    // Capture one coherent snapshot. Match lifecycle commands use this same
    // current-match -> pending-steps -> dice-orientation -> computer-mode order.
    let current = app.current_match.lock().map_err(|_| "Lock poisoned")?;
    let mut pending = app
        .pending_steps
        .lock()
        .map_err(|_| "Pending lock poisoned")?;
    let mut swapped = app
        .dice_swapped
        .lock()
        .map_err(|_| "Swapped lock poisoned")?;
    let vs_computer_guard = app
        .vs_computer
        .lock()
        .map_err(|_| "Mode lock poisoned")?;

    let state = current.clone();
    // Prepare transient resets privately. If SQLite rejects the write, the
    // in-memory staged move and die orientation must remain untouched.
    let pending_snapshot = if reset_pending { Vec::new() } else { pending.clone() };
    let dice_swapped_snapshot = if reset_pending { false } else { *swapped };
    let vs_computer_snapshot = *vs_computer_guard;
    // Keep the state locks until SQLite commits. Otherwise a New Match or
    // Resume could publish a newer autosave before this older snapshot writes.
    persist_autosave_snapshot(
        app,
        state,
        pending_snapshot,
        dice_swapped_snapshot,
        vs_computer_snapshot,
    )?;
    if reset_pending {
        pending.clear();
        *swapped = false;
    }
    Ok(())
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct MatchSnapshot {
    pub state: MatchState,
    pub xgid: String,
    pub ogid: String,
    pub pip_white: u32,
    pub pip_black: u32,
    pub can_double: bool,
    pub legal_moves: Vec<MoveSequence>,
}

fn build_snapshot(state: &MatchState) -> MatchSnapshot {
    let legal_moves = match (state.phase, state.dice) {
        (crate::core::TurnPhase::NeedMove, Some(dice)) => {
            generate_legal_moves(&state.board, state.turn, dice)
        }
        _ => vec![],
    };

    MatchSnapshot {
        state: state.clone(),
        xgid: encode_xgid(state),
        ogid: encode_ogid(state),
        pip_white: state.board.pip_count(Player::White),
        pip_black: state.board.pip_count(Player::Black),
        can_double: state.can_double(),
        legal_moves,
    }
}



#[cfg(test)]
mod saved_match_switch_tests {
    use super::*;

    #[test]
    fn selecting_the_active_match_is_a_no_op_not_a_transient_state_reset() {
        assert!(is_reselecting_active_match("match-1", "match-1"));
        assert!(!is_reselecting_active_match("match-1", "match-2"));
    }

    #[test]
    fn invalid_new_match_settings_do_not_archive_or_replace_the_active_autosave() {
        let mut db = Database::open_in_memory().expect("in-memory database");
        let mut active = MatchState::new(GameMode::FreePlay, 0, false, false);
        active.turn_index = 1;
        active.phase = TurnPhase::NeedRollOrDouble;
        db.save_autosave(&active, &[], false, true)
            .expect("save active autosave");

        let invalid_settings = [
            (GameMode::MatchPlay, 0, false, false),
            (GameMode::FreePlay, 5, false, false),
            (GameMode::FreePlay, 0, true, false),
            (GameMode::MoneyGame, 1, false, false),
        ];
        for (mode, target_score, jacoby, beaver) in invalid_settings {
            let result = prepare_new_match_and_persist(
                &mut db, &active, &[], true, mode, target_score, jacoby, beaver, None,
            );
            assert!(result.is_err(), "invalid settings must be rejected: {mode:?}");
            let autosave = db.load_autosave().expect("load autosave")
                .expect("active autosave must remain");
            assert_eq!(serde_json::to_value(&autosave.state).unwrap(), serde_json::to_value(&active).unwrap(), "failed setup must preserve active match");
            assert!(db.list_matches().expect("list matches").is_empty(),
                "failed setup must not archive the active match");
        }
    }

    #[test]
    fn archiving_before_loading_another_match_preserves_the_active_match() {
        let mut db = Database::open_in_memory().expect("in-memory database");
        let mut active = MatchState::new(GameMode::MatchPlay, 5, false, false);
        active.turn_index = 1;
        active.phase = TurnPhase::NeedRollOrDouble;
        db.save_autosave(&active, &[], false, true)
            .expect("save active autosave");

        let saved_target = MatchState::new(GameMode::FreePlay, 0, false, false);
        db.save_match(&saved_target).expect("save target match");

        archive_before_new_match(&db, &active, &[])
            .expect("archive active match before switching");

        let archived = db
            .load_match(&active.id)
            .expect("active match must remain in saved matches");
        assert_eq!(serde_json::to_value(&archived).unwrap(), serde_json::to_value(&active).unwrap());
        assert!(db.list_matches().expect("list saved matches")
            .iter()
            .any(|item| item.id == active.id));
    }
}
#[tauri::command]
pub fn tick_match_clock(app: State<AppState>) -> Result<MatchSnapshot, String> {
    let mut current = app.current_match.lock().map_err(|_| "Lock poisoned")?;
    let mut next = current.clone();
    let now = crate::core::clock::now_ms();
    let vs_computer = *app.vs_computer.lock().map_err(|_| "Mode lock poisoned")?;
    next.clock.suspend_computer_turn(vs_computer, now);
    let timed_out = next.clock.settle(now);
    let checkpoint_due = next.clock.config.mode != crate::core::clock::ClockMode::Disabled
        && next.clock.checkpoint_due(now);
    if timed_out || checkpoint_due {
        if timed_out { next.resolve_clock_timeout()?; }
        let mut pending = app.pending_steps.lock().map_err(|_| "Pending lock poisoned")?;
        let mut swapped = app.dice_swapped.lock().map_err(|_| "Swapped lock poisoned")?;
        let mut db = app.db.lock().map_err(|_| "DB lock poisoned")?;
        next.clock.mark_persisted(now);
        let next_pending = if timed_out { Vec::new() } else { pending.clone() };
        let next_swapped = if timed_out { false } else { *swapped };
        db.save_autosave(&next, &next_pending, next_swapped, vs_computer)?;
        if timed_out { pending.clear(); *swapped = false; }
    }
    *current = next;
    Ok(build_snapshot(&current))
}

#[tauri::command]
pub fn set_match_clock_paused(app: State<AppState>, paused: bool) -> Result<MatchSnapshot, String> {
    let mut current = app.current_match.lock().map_err(|_| "Lock poisoned")?;
    let mut next = current.clone();
    let now = crate::core::clock::now_ms();
    let mut pending = app.pending_steps.lock().map_err(|_| "Pending lock poisoned")?;
    let mut swapped = app.dice_swapped.lock().map_err(|_| "Swapped lock poisoned")?;
    let vs_computer = *app.vs_computer.lock().map_err(|_| "Mode lock poisoned")?;
    let timed_out = if paused && next.clock.settle(now) {
        next.resolve_clock_timeout()?;
        true
    } else {
        if paused { next.clock.pause(now); }
        false
    };
    if !paused && vs_computer && next.clock.active_player == Player::Black {
        next.clock.suspend_computer_turn(true, now);
    } else if !paused {
        next.clock.resume(now, next.clock.active_player);
    }
    next.validate_for_play()?;
    let mut db = app.db.lock().map_err(|_| "DB lock poisoned")?;
    next.clock.mark_persisted(now);
    db.save_autosave(&next, if timed_out { &[] } else { &pending }, if timed_out { false } else { *swapped }, vs_computer)?;
    if timed_out {
        pending.clear();
        *swapped = false;
    }
    *current = next;
    Ok(build_snapshot(&current))
}

#[tauri::command]
pub fn get_match_snapshot(app: State<AppState>) -> Result<MatchSnapshot, String> {
    let mut guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
    let mut next = guard.clone();
    let now = crate::core::clock::now_ms();
    let vs_computer = *app.vs_computer.lock().map_err(|_| "Mode lock poisoned")?;
    next.clock.suspend_computer_turn(vs_computer, now);
    if next.clock.settle(now) {
        next.resolve_clock_timeout()?;
        let mut pending = app.pending_steps.lock().map_err(|_| "Pending lock poisoned")?;
        let mut swapped = app.dice_swapped.lock().map_err(|_| "Swapped lock poisoned")?;
        let vs_computer = *app.vs_computer.lock().map_err(|_| "Mode lock poisoned")?;
        let mut db = app.db.lock().map_err(|_| "DB lock poisoned")?;
        next.clock.mark_persisted(now);
        db.save_autosave(&next, &[], false, vs_computer)?;
        pending.clear();
        *swapped = false;
    }
    *guard = next;
    Ok(build_snapshot(&guard))
}

/// Builds a legal-move snapshot for an isolated Tutor exercise.
/// The supplied state is validated and never installed as the active match.
#[tauri::command]
pub fn get_practice_snapshot(position: MatchState) -> Result<MatchSnapshot, String> {
    if position.phase != TurnPhase::NeedMove {
        return Err("تمرین حرکت باید از موقعیت پیش از حرکت آغاز شود.".into());
    }
    let dice = position.dice.ok_or("تاس‌های موقعیت تمرین موجود نیستند.")?;
    if !(1..=6).contains(&dice.d1) || !(1..=6).contains(&dice.d2) {
        return Err("تاس‌های موقعیت تمرین معتبر نیستند.".into());
    }
    let snapshot = build_snapshot(&position);
    if snapshot.legal_moves.is_empty() {
        return Err("برای این موقعیت با تاس‌های ثبت‌شده حرکت قانونی‌ای پیدا نشد.".into());
    }
    Ok(snapshot)
}

/// Resolves a HedgeHog successor OGID to this application's canonical legal
/// checker-step sequence. Comparing resulting boards avoids coordinate-system
/// assumptions (bar entry, player-relative direction, and bearing off).
#[tauri::command]
pub fn preview_ogid_position(ogid: String) -> Result<MatchSnapshot, String> {
    let position = decode_ogid(&ogid)?;
    Ok(build_snapshot(&position))
}

/// Validates and previews an edited study position without touching the live match.
#[tauri::command]
pub fn preview_study_state(mut position: MatchState) -> Result<MatchSnapshot, String> {
    if !position.board.is_valid() {
        return Err("هر بازیکن باید دقیقاً ۱۵ مهره در تخته، بار و خانهٔ خارج داشته باشد.".into());
    }
    if !matches!(position.phase, TurnPhase::NeedRollOrDouble | TurnPhase::NeedMove) {
        return Err("فاز موقعیت مطالعه باید شروع نوبت یا حرکت با تاس باشد.".into());
    }
    if position.cube.value == 0 || position.cube.value > 64 || !position.cube.value.is_power_of_two() {
        return Err("مقدار Cube باید یکی از توان‌های دو بین ۱ تا ۶۴ باشد.".into());
    }
    match position.phase {
        TurnPhase::NeedMove => {
            let dice = position.dice.ok_or("برای موقعیت حرکت باید هر دو تاس تعیین شوند.")?;
            if !(1..=6).contains(&dice.d1) || !(1..=6).contains(&dice.d2) {
                return Err("مقدار هر تاس باید بین ۱ تا ۶ باشد.".into());
            }
            if generate_legal_moves(&position.board, position.turn, dice).is_empty() {
                return Err("برای این موقعیت و تاس‌ها حرکت قانونی وجود ندارد.".into());
            }
        }
        TurnPhase::NeedRollOrDouble => position.dice = None,
        _ => unreachable!(),
    }
    // Study positions are independent roots, not continuations of a live match.
    position.move_history.clear();
    position.turn_index = 0;
    position.game_number = 1;
    position.last_game_winner = None;
    position.resignation_offer = None;
    Ok(build_snapshot(&position))
}

#[tauri::command]
pub fn get_ogid_after_move(
    position_before: MatchState,
    played_steps: Vec<CheckerStep>,
) -> Result<String, String> {
    if position_before.phase != TurnPhase::NeedMove {
        return Err("Tutor requires a position immediately before a checker move.".into());
    }
    let dice = position_before.dice.ok_or("Tutor requires the original dice roll.")?;
    let board = validate_and_apply_step_sequence(
        &position_before.board,
        position_before.turn,
        dice,
        &played_steps,
    ).ok_or("The played move is not a complete legal move for this position.")?;
    let mut after = position_before;
    after.board = board;
    after.turn = after.turn.opponent();
    after.dice = None;
    after.phase = TurnPhase::NeedRollOrDouble;
    Ok(encode_ogid(&after))
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct HedgeHogTutorCandidate {
    pub resulting_ogid: String,
    pub move_notation: String,
    pub equity: f64,
    pub mwc: Option<f64>,
}

/// HedgeHog Tutor holds from errors at 0.050 normalized EMG or blunders at 0.080.
fn tutor_error_thresholds() -> ErrorThresholds {
    ErrorThresholds { inaccuracy: 0.020, mistake: 0.050, blunder: 0.080 }
}

fn evaluate_hedgehog_move_decision_sync(
    position_before: MatchState,
    played_steps: Vec<CheckerStep>,
    candidates: Vec<HedgeHogTutorCandidate>,
) -> Result<MoveDecisionEvaluation, String> {
    if position_before.phase != TurnPhase::NeedMove {
        return Err("Tutor evaluation requires the position immediately before a checker move.".into());
    }
    let dice = position_before.dice.ok_or("Tutor evaluation requires the original dice roll.")?;
    let played_board = validate_and_apply_step_sequence(
        &position_before.board,
        position_before.turn,
        dice,
        &played_steps,
    ).ok_or("The submitted move is not a complete legal move for the saved position.")?;

    // Never grade against an engine-supplied successor unless the app's own
    // move generator independently confirms that board is legal for these dice.
    // HedgeHog's WASM may leave color/state at its default IW metadata, so
    // only the parsed checker board and cleared dice are authoritative here.
    let legal_moves = generate_legal_moves(
        &position_before.board,
        position_before.turn,
        dice,
    );
    let legal_boards: Vec<Board> = legal_moves.iter().map(|candidate| candidate.resulting_board.clone()).collect();
    let is_match_play = position_before.mode == GameMode::MatchPlay;
    if candidates.is_empty() {
        return Err("HedgeHog returned no candidates for Tutor evaluation.".into());
    }

    // A partial candidate list can hide the actual best move. Reject the
    // entire evaluation if even one returned row has an unusable score or
    // successor board; never silently grade against an incomplete shortlist.
    let mut evaluated: Vec<(&HedgeHogTutorCandidate, Board)> = Vec::with_capacity(candidates.len());
    for (index, candidate) in candidates.iter().enumerate() {
        if !candidate.equity.is_finite() {
            return Err(format!("HedgeHog candidate {} has a non-finite normalized Equity value; no Tutor grade was generated.", index + 1));
        }
        if is_match_play && !candidate.mwc.is_some_and(|mwc| mwc.is_finite() && (0.0..=1.0).contains(&mwc)) {
            return Err(format!("HedgeHog candidate {} has no valid 0–1 MWC value; no Match Play grade was generated.", index + 1));
        }

        let state = decode_ogid(&candidate.resulting_ogid)
            .map_err(|error| format!("HedgeHog candidate {} returned an invalid successor OGID: {error}", index + 1))?;
        if state.dice.is_some() {
            return Err(format!("HedgeHog candidate {} retained the original dice roll.", index + 1));
        }
        if !state.board.is_valid() {
            return Err(format!("HedgeHog candidate {} returned an invalid checker board.", index + 1));
        }
        if !legal_boards.contains(&state.board) {
            return Err(format!("HedgeHog candidate {} is not a legal successor for the original roll; no Tutor grade was generated.", index + 1));
        }
        evaluated.push((candidate, state.board));
    }
    let (played, _) = evaluated.iter()
        .find(|(_, board)| *board == played_board)
        .ok_or("HedgeHog did not return a legal evaluation for the move that was played.")?;
    let (best, best_board) = evaluated.iter()
        .max_by(|(a, _), (b, _)| {
            let a_score = if is_match_play { a.mwc.unwrap_or(f64::NEG_INFINITY) } else { a.equity };
            let b_score = if is_match_play { b.mwc.unwrap_or(f64::NEG_INFINITY) } else { b.equity };
            a_score.partial_cmp(&b_score).unwrap_or(std::cmp::Ordering::Equal)
        })
        .ok_or("HedgeHog returned no app-legal ranked moves.")?;
    let (score_loss, score_label, error_loss_emg, error_class, explanation_fa) = if is_match_play {
        let played_mwc = played.mwc.ok_or("HedgeHog did not return MWC for the played match move.")?;
        let best_mwc = best.mwc.ok_or("HedgeHog did not return MWC for the best match move.")?;
        let mwc_loss = (best_mwc - played_mwc).max(0.0);
        // HedgeHog displays MWC in match play but grades errors in normalized EMG.
        let emg_loss = (best.equity - played.equity).max(0.0);
        let class = format!("{:?}", classify_error(emg_loss, tutor_error_thresholds()));
        let explanation = format!(
            "در این مسابقه، شانس برد نهایی (MWC) حرکت شما {:.1}٪ و حرکت برتر {:.1}٪ است؛ اختلاف {:.2} واحد درصد است. افت نرمال‌شدهٔ Equity برای درجه‌بندی خطا {:.3} EMG است.",
            played_mwc * 100.0,
            best_mwc * 100.0,
            mwc_loss * 100.0,
            emg_loss
        );
        (mwc_loss, "افت MWC".to_string(), emg_loss, class, explanation)
    } else {
        let loss = (best.equity - played.equity).max(0.0);
        let class = format!("{:?}", classify_error(loss, tutor_error_thresholds()));
        let explanation = explain_move_difference_fa(
            &played_board,
            best_board,
            position_before.turn,
            loss,
        );
        (loss, "افت Equity".to_string(), loss, class, explanation)
    };
    let best_steps = legal_moves.iter()
        .find(|candidate| &candidate.resulting_board == best_board)
        .map(|candidate| candidate.steps.clone())
        .ok_or("HedgeHog's best successor could not be mapped back to legal checker steps.")?;
    Ok(MoveDecisionEvaluation {
        match_id: position_before.id,
        game_number: position_before.game_number,
        turn_index: position_before.turn_index,
        player: position_before.turn,
        engine_id: "HedgeHog Fox v1.0".into(),
        depth_label: "2-ply".into(),
        played_move: played.move_notation.clone(),
        best_move: best.move_notation.clone(),
        played_equity: if is_match_play { played.mwc.unwrap_or_default() } else { played.equity },
        best_equity: if is_match_play { best.mwc.unwrap_or_default() } else { best.equity },
        equity_loss: score_loss,
        error_loss_emg,
        best_steps: Some(best_steps),
        score_label,
        error_class,
        explanation_fa,
    })
}

#[tauri::command]
pub async fn analyze_hedgehog_move_decision(
    position_before: MatchState,
    played_steps: Vec<CheckerStep>,
    candidates: Vec<HedgeHogTutorCandidate>,
    depth_label: String,
    engine_id: String,
) -> Result<MoveDecisionEvaluation, String> {
    if engine_id != "HedgeHog Fox v1.0" && engine_id != "HedgeHog Aureus v0.12" {
        return Err("Unsupported HedgeHog engine identity.".into());
    }
    if depth_label != "1-ply" && depth_label != "2-ply" {
        return Err("HedgeHog Tutor depth must be 1-ply or 2-ply.".into());
    }
    tauri::async_runtime::spawn_blocking(move || {
        let mut result = evaluate_hedgehog_move_decision_sync(position_before, played_steps, candidates)?;
        result.depth_label = depth_label;
        result.engine_id = engine_id;
        Ok(result)
    }).await.map_err(|e| format!("HedgeHog Tutor worker failed: {e}"))?
}

#[tauri::command]
pub fn resolve_hedgehog_move(
    position_before: MatchState,
    resulting_ogid: String,
) -> Result<Vec<CheckerStep>, String> {
    if position_before.phase != TurnPhase::NeedMove {
        return Err("HedgeHog move resolution requires a position in NeedMove phase.".into());
    }
    let dice = position_before
        .dice
        .ok_or("HedgeHog move resolution requires the original dice roll.")?;
    // Diagnose the common stale-successor case before OGID's strict phase
    // validator rejects the inconsistent pre-roll+dice combination.
    let raw_fields: Vec<&str> = resulting_ogid.trim().split(':').collect();
    if raw_fields.get(3).is_some_and(|field| !field.is_empty() && *field != "00") {
        return Err("HedgeHog successor OGID unexpectedly retained a dice roll.".into());
    }
    let resulting_state = decode_ogid(&resulting_ogid)
        .map_err(|e| format!("HedgeHog returned an invalid resulting OGID: {e}"))?;

    // The community WASM's move generator returns the changed checker
    // position but leaves the OGID metadata at its default (commonly
    // color=B, state=IW, move_id=0). Those fields are not a successor turn
    // description. Validate the returned board and cleared dice, then match
    // the board only against legal moves for the original player and roll.
    if resulting_state.dice.is_some() {
        return Err("HedgeHog successor OGID unexpectedly retained a dice roll.".into());
    }
    if !resulting_state.board.is_valid() {
        return Err("HedgeHog successor OGID contains an invalid checker position.".into());
    }
    let legal = generate_legal_moves(&position_before.board, position_before.turn, dice);
    if let Some(candidate) = legal
        .iter()
        .find(|candidate| candidate.resulting_board == resulting_state.board)
    {
        return Ok(candidate.steps.clone());
    }

    // Keep a useful, reproducible diagnostic: the engine's raw successor and
    // every successor generated independently by the application's rules.
    // This distinguishes a coordinate/encoding mismatch from a genuinely
    // different or illegal board without weakening move validation.
    let legal_successors: Vec<String> = legal
        .iter()
        .map(|candidate| {
            let mut successor = position_before.clone();
            successor.board = candidate.resulting_board.clone();
            successor.turn = successor.turn.opponent();
            successor.dice = None;
            successor.phase = TurnPhase::NeedRollOrDouble;
            encode_ogid(&successor)
        })
        .collect();
    let input_ogid = encode_ogid(&position_before);
    Err(format!(
        "HedgeHog successor position does not match any legal move in this application. player={:?}, dice={:?}, input_ogid={}, input_board={:?}, returned_board={:?}, returned_ogid={}, legal_successor_ogids={:?}",
        position_before.turn,
        dice,
        input_ogid,
        position_before.board,
        resulting_state.board,
        resulting_ogid,
        legal_successors
    ))
}

pub fn archive_before_new_match(
    db: &Database,
    current: &MatchState,
    pending: &[CheckerStep],
) -> Result<(), String> {
    // The autosave is the authoritative snapshot: it may include partially
    // completed checker steps or dice-swap state that the caller's MatchState
    // alone cannot represent. Do not also archive a second, potentially stale
    // copy of the same unfinished match.
    let archived_autosave_id = db.archive_autosave_to_matches()?;
    if is_unfinished_resumable(current, pending)
        && archived_autosave_id.as_deref() != Some(current.id.as_str())
    {
        db.save_match(current)?;
    }
    Ok(())
}

/// Archives any unfinished match, persists the new match autosave record first, and only
/// returns the new `MatchState` if all database operations succeed.
pub fn prepare_new_match_and_persist(
    db: &mut Database,
    current: &MatchState,
    pending: &[CheckerStep],
    vs_computer: bool,
    mode: GameMode,
    target_score: u32,
    jacoby: bool,
    beaver: bool,
    clock_config: Option<ClockConfig>,
) -> Result<MatchState, String> {
    // Validate the raw command arguments before MatchState::new applies its
    // compatibility defaults (e.g. clamping a zero match target to one and
    // discarding Money-Game-only flags in other modes).
    if (mode == GameMode::MatchPlay && target_score == 0) {
        return Err("Match Play requires a positive target score.".into());
    }
    if mode != GameMode::MatchPlay && target_score != 0 {
        return Err("Money Game and Free Play must not have a match target.".into());
    }
    if mode != GameMode::MoneyGame && (jacoby || beaver) {
        return Err("Jacoby and Beaver rules are available only in Money Game.".into());
    }
    let mut next_state = MatchState::new(mode, target_score, jacoby, beaver);
    if let Some(config) = clock_config {
        next_state.clock = ClockState::new(config, next_state.target_score, next_state.turn, crate::core::clock::now_ms())?;
        // The opening roll is simultaneous; the active player's clock begins only after it resolves.
        next_state.clock.running = false;
    }
    // Settle the outgoing match clock before archiving; starting a new match must
    // not lose elapsed time or hide a timeout that occurred just before the click.
    let mut outgoing = current.clone();
    let now = crate::core::clock::now_ms();
    outgoing.clock.suspend_computer_turn(vs_computer, now);
    let outgoing_timed_out = outgoing.clock.settle(now);
    if outgoing_timed_out {
        outgoing.resolve_clock_timeout()?;
    }
    // Archived matches are frozen; they can be resumed explicitly when loaded.
    outgoing.clock.running = false;
    outgoing.clock.paused = false;
    outgoing.clock.last_tick_ms = now;
    // Reject invalid state before archiving the current game or replacing its
    // autosave. Validation must precede every persistent side effect.
    next_state.validate_for_play()?;
    let archived_pending = if outgoing_timed_out { &[][..] } else { pending };
    db.archive_and_save_new_match(&outgoing, archived_pending, &next_state, vs_computer)?;
    Ok(next_state)
}

#[tauri::command]
pub fn new_match(
    app: State<AppState>,
    mode: GameMode,
    target_score: u32,
    jacoby: bool,
    beaver: bool,
    clock_config: Option<ClockConfig>,
) -> Result<MatchSnapshot, String> {
    let snap = {
        // Keep the same lock order as load_saved_match and archive the exact
        // live state before replacing it. A failed DB operation must leave the
        // active match and its analysis untouched.
        let mut current = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        let mut pending = app
            .pending_steps
            .lock()
            .map_err(|_| "Pending lock poisoned")?;
        let mut swapped = app
            .dice_swapped
            .lock()
            .map_err(|_| "Swapped lock poisoned")?;
        let vs_computer = *app
            .vs_computer
            .lock()
            .map_err(|_| "Mode lock poisoned")?;
        let mut db = app.db.lock().map_err(|_| "DB lock poisoned")?;

        let next_state = prepare_new_match_and_persist(
            &mut db,
            &current,
            &pending,
            vs_computer,
            mode,
            target_score,
            jacoby,
            beaver,
            clock_config,
        )?;

        // The replacement is now durable; only now invalidate work tied to
        // the previous match and publish the new state.
        app.rollout_cancel.store(true, Ordering::SeqCst);
        app.ai_turn_generation.fetch_add(1, Ordering::SeqCst);
        app.gnubg.cancel_active();
        *current = next_state;
        pending.clear();
        *swapped = false;
        build_snapshot(&current)
    };

    if let Ok(mut last) = app.last_autosave_digest.lock() {
        *last = None;
    }
    Ok(snap)
}

#[tauri::command]
pub fn roll_dice(app: State<AppState>) -> Result<MatchSnapshot, String> {
    // Live play always uses the game RNG. Manual dice are confined to
    // isolated Transcribe snapshots and never mutate the active match.
    transition_match_and_persist(&app, true, |next| next.roll_dice(None).map(|_| ()))
}

/// Rolls for Auto-play only if the exact position checked by the cube
/// evaluator is still current. This closes the race between the async GNUbg
/// check and the subsequent dice roll.
/// A worker may commit only while both its generation token and the
/// complete decision position still match. Call while holding current_match,
/// using the same lock order as cancel_ai_turn and lifecycle transitions.
fn ai_request_is_current(
    current_generation: u64,
    expected_generation: u64,
    current: &MatchState,
    expected: &MatchState,
    phase: TurnPhase,
) -> bool {
    current_generation == expected_generation
        && same_match_decision_position(current, expected, phase)
}

fn same_match_decision_position(
    current: &MatchState,
    expected: &MatchState,
    phase: TurnPhase,
) -> bool {
    current.id == expected.id
        && current.mode == expected.mode
        && current.target_score == expected.target_score
        && current.score == expected.score
        && current.last_game_winner == expected.last_game_winner
        && current.resignation_offer == expected.resignation_offer
        && current.is_crawford == expected.is_crawford
        && current.crawford_used == expected.crawford_used
        && current.jacoby == expected.jacoby
        && current.beaver == expected.beaver
        && current.turn == expected.turn
        && current.phase == phase
        && expected.phase == phase
        && current.dice == expected.dice
        && current.board == expected.board
        && current.cube == expected.cube
        && current.game_number == expected.game_number
        && current.turn_index == expected.turn_index
        && current.move_history == expected.move_history
}


fn cube_decision_action_is_current(current: &MatchState, expected: &MatchState) -> bool {
    if current.id != expected.id
        || current.mode != expected.mode
        || current.target_score != expected.target_score
        || current.score != expected.score
        || current.is_crawford != expected.is_crawford
        || current.crawford_used != expected.crawford_used
        || current.jacoby != expected.jacoby
        || current.beaver != expected.beaver
        || expected.phase != TurnPhase::NeedRollOrDouble
        || current.dice.is_some() && current.phase != TurnPhase::NeedMove
        || current.board != expected.board
        || current.cube.value != expected.cube.value
        || current.cube.owner != expected.cube.owner
        || current.game_number != expected.game_number
        || current.turn_index != expected.turn_index.saturating_add(1)
        || current.move_history.len() != expected.move_history.len().saturating_add(1)
        || current.move_history.get(..expected.move_history.len()) != Some(expected.move_history.as_slice())
    {
        return false;
    }

    let Some(action) = current.move_history.last().filter(|record| {
        record.game_number == expected.game_number
            && record.turn_index == expected.turn_index.saturating_add(1)
            && record.player == expected.turn
            && record.board_before.as_ref() == Some(&expected.board)
            && (record.action_type == "double_offer" || record.action_type == "no_double")
    }) else {
        return false;
    };

    match action.action_type.as_str() {
        "double_offer" => {
            // offer_double transfers the turn to the responder while the
            // original offer remains pending. The recorded decision is still
            // current only in that exact responder state.
            current.phase == TurnPhase::CubeOffered
                && current.turn == expected.turn.opponent()
                && current.cube.offered_by == Some(expected.turn)
                && current.dice.is_none()
        }
        "no_double" => {
            current.phase == TurnPhase::NeedMove
                && current.turn == expected.turn
                && current.cube.offered_by.is_none()
                && current.dice.is_some()
        }
        _ => false,
    }
}


#[cfg(test)]
mod ai_move_freshness_tests {
    use super::*;

    fn expected_ai_position() -> MatchState {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.phase = TurnPhase::NeedMove;
        state.dice = Some(crate::core::DiceRoll::new(2, 5).unwrap());
        state
    }

    #[test]
    fn ai_move_result_is_rejected_after_switching_to_another_saved_match() {
        let expected = expected_ai_position();
        let mut loaded = expected.clone();
        loaded.id = format!("{}-other", expected.id);

        assert!(!same_match_decision_position(
            &loaded,
            &expected,
            TurnPhase::NeedMove,
        ));
    }

    #[test]
    fn ai_move_result_is_rejected_when_same_position_has_replaced_history() {
        let mut expected = expected_ai_position();
        expected.move_history.push(crate::core::TurnRecord {
            game_number: expected.game_number,
            turn_index: expected.turn_index,
            player: expected.turn,
            action_type: "move".into(),
            resignation_level: None,
            dice: expected.dice,
            steps: vec![],
            board_before: Some(expected.board.clone()),
            cube_context_before: Some(expected.cube_decision_context()),
            board_after: expected.board.clone(),
        });
        let mut replaced = expected.clone();
        replaced.move_history[0].action_type = "no_double".into();

        assert!(!same_match_decision_position(
            &replaced,
            &expected,
            TurnPhase::NeedMove,
        ));
    }

    #[test]
    fn pre_roll_cube_fallback_rejects_a_replaced_decision_position() {
        let mut expected = expected_ai_position();
        expected.phase = TurnPhase::NeedRollOrDouble;
        expected.dice = None;

        let mut changed = expected.clone();
        changed.score[0] += 1;
        assert!(!same_match_decision_position(
            &changed,
            &expected,
            TurnPhase::NeedRollOrDouble,
        ));

        let mut changed_history = expected.clone();
        changed_history.move_history.push(crate::core::TurnRecord {
            game_number: expected.game_number,
            turn_index: expected.turn_index,
            player: expected.turn,
            action_type: "no_double".into(),
            resignation_level: None,
            dice: None,
            steps: vec![],
            board_before: Some(expected.board.clone()),
            cube_context_before: Some(expected.cube_decision_context()),
            board_after: expected.board.clone(),
        });
        assert!(!same_match_decision_position(
            &changed_history,
            &expected,
            TurnPhase::NeedRollOrDouble,
        ));
    }

    #[test]
    fn ai_move_result_is_rejected_when_the_board_changes_during_analysis() {
        let expected = expected_ai_position();
        let mut changed = expected.clone();
        changed.board.points[0] += 1;

        assert!(!same_match_decision_position(
            &changed,
            &expected,
            TurnPhase::NeedMove,
        ));

        let mut changed_cube = expected.clone();
        changed_cube.cube.value = 2;
        assert!(!same_match_decision_position(
            &changed_cube,
            &expected,
            TurnPhase::NeedMove,
        ));
    }
}

#[cfg(test)]
mod ai_turn_generation_tests {
    use super::*;

    #[test]
    fn cancellation_invalidates_a_frontend_autoplay_token_without_changing_the_board() {
        let generation = AtomicU64::new(0);
        let token = generation.fetch_add(1, Ordering::SeqCst).wrapping_add(1);
        let state = MatchState::new(GameMode::FreePlay, 0, false, false);

        assert_eq!(generation.load(Ordering::SeqCst), token);
        generation.fetch_add(1, Ordering::SeqCst);

        assert_ne!(generation.load(Ordering::SeqCst), token);
        assert_eq!(state.phase, TurnPhase::OpeningRoll);
    }
}

#[cfg(test)]
mod autoplay_transition_freshness_tests {
    use super::*;

    #[test]
    fn opening_roll_and_next_game_reject_changed_captured_positions() {
        let mut opening = MatchState::new(GameMode::FreePlay, 0, false, false);
        opening.phase = TurnPhase::OpeningRoll;
        assert!(same_match_decision_position(&opening, &opening, TurnPhase::OpeningRoll));
        let mut changed_opening = opening.clone();
        changed_opening.turn_index += 1;
        assert!(!same_match_decision_position(
            &changed_opening,
            &opening,
            TurnPhase::OpeningRoll,
        ));

        let mut completed = MatchState::new(GameMode::MatchPlay, 5, false, false);
        completed.phase = TurnPhase::GameOver;
        assert!(same_match_decision_position(&completed, &completed, TurnPhase::GameOver));
        let mut changed_score = completed.clone();
        changed_score.score[0] += 1;
        assert!(!same_match_decision_position(
            &changed_score,
            &completed,
            TurnPhase::GameOver,
        ));
    }
}

#[cfg(test)]
mod cube_offer_decision_lifecycle_tests {
    use super::*;
    use crate::core::TurnRecord;

    fn expected_decision() -> MatchState {
        let mut state = MatchState::new(GameMode::MatchPlay, 7, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.turn = Player::White;
        state.turn_index = 12;
        state
    }

    fn recorded_action(expected: &MatchState, action_type: &str) -> MatchState {
        let mut current = expected.clone();
        current.turn_index += 1;
        current.move_history.push(TurnRecord {
            game_number: expected.game_number,
            turn_index: expected.turn_index + 1,
            player: expected.turn,
            action_type: action_type.into(),
            resignation_level: None,
            dice: None,
            steps: vec![],
            board_before: Some(expected.board.clone()),
            cube_context_before: Some(expected.cube_decision_context()),
            board_after: expected.board.clone(),
        });
        current
    }

    #[test]
    fn cube_decision_action_rejects_a_replaced_history_prefix() {
        let mut expected = expected_decision();
        expected.move_history.push(TurnRecord {
            game_number: expected.game_number,
            turn_index: 11,
            player: Player::Black,
            action_type: "move".into(),
            resignation_level: None,
            dice: None,
            steps: vec![],
            board_before: Some(expected.board.clone()),
            cube_context_before: Some(expected.cube_decision_context()),
            board_after: expected.board.clone(),
        });
        let mut current = recorded_action(&expected, "double_offer");
        current.phase = TurnPhase::CubeOffered;
        current.cube.offered_by = Some(expected.turn);
        current.move_history[0].action_type = "resignation_declined".into();

        assert!(!cube_decision_action_is_current(&current, &expected));
    }

    #[test]
    fn double_offer_advice_remains_current_only_while_offer_is_pending() {
        let expected = expected_decision();
        let mut current = expected.clone();
        current.offer_double().expect("the captured pre-roll double is legal");
        assert_eq!(current.turn, expected.turn.opponent());
        assert!(cube_decision_action_is_current(&current, &expected));

        let mut wrong_responder = current.clone();
        wrong_responder.turn = expected.turn;
        assert!(!cube_decision_action_is_current(&wrong_responder, &expected));

        current.phase = TurnPhase::NeedRollOrDouble;
        current.cube.offered_by = None;
        assert!(!cube_decision_action_is_current(&current, &expected));
    }

    #[test]
    fn no_double_advice_remains_current_only_for_the_same_players_roll() {
        let expected = expected_decision();
        let mut current = recorded_action(&expected, "no_double");
        current.phase = TurnPhase::NeedMove;
        current.dice = Some(DiceRoll { d1: 3, d2: 5 });
        assert!(cube_decision_action_is_current(&current, &expected));

        current.turn = current.turn.opponent();
        assert!(!cube_decision_action_is_current(&current, &expected));
    }

    #[test]
    fn cube_decision_advice_rejects_a_changed_board_or_wrong_recorded_action() {
        let expected = expected_decision();
        let mut changed_board = recorded_action(&expected, "no_double");
        changed_board.phase = TurnPhase::NeedMove;
        changed_board.dice = Some(DiceRoll { d1: 2, d2: 4 });
        changed_board.board.points[0] += 1;
        assert!(!cube_decision_action_is_current(&changed_board, &expected));

        let mut wrong_action = recorded_action(&expected, "move");
        wrong_action.phase = TurnPhase::NeedMove;
        wrong_action.dice = Some(DiceRoll { d1: 2, d2: 4 });
        assert!(!cube_decision_action_is_current(&wrong_action, &expected));
    }
}

fn ai_roll_position_matches(current: &MatchState, expected: &MatchState) -> bool {
    same_match_decision_position(current, expected, TurnPhase::NeedRollOrDouble)
}

/// Atomic Auto-play roll: if any part of the pre-analysis position changed,
/// return the fresh snapshot without rolling. Manual roll_dice remains unchanged.
#[tauri::command]
pub fn roll_ai_dice_if_unchanged(
    app: State<AppState>,
    expected_state: MatchState,
    expected_generation: u64,
) -> Result<MatchSnapshot, String> {
    transition_ai_match_and_persist(
        &app, &expected_state, expected_generation, TurnPhase::NeedRollOrDouble, true,
        |next| next.roll_dice(None).map(|_| ()),
    )
}

#[tauri::command]
pub fn roll_opening_dice_if_unchanged(
    app: State<AppState>,
    expected_state: MatchState,
    expected_generation: u64,
) -> Result<MatchSnapshot, String> {
    transition_ai_match_and_persist(
        &app, &expected_state, expected_generation, TurnPhase::OpeningRoll, true,
        |next| next.roll_opening_dice(None).map(|_| ()),
    )
}

#[tauri::command]
pub fn roll_opening_dice(app: State<AppState>) -> Result<MatchSnapshot, String> {
    transition_match_and_persist(&app, true, |next| next.roll_opening_dice(None).map(|_| ()))
}

#[tauri::command]
pub fn apply_ai_move_if_unchanged(
    app: State<AppState>,
    expected_state: MatchState,
    steps: Vec<CheckerStep>,
    expected_generation: u64,
) -> Result<MatchSnapshot, String> {
    transition_ai_match_and_persist(
        &app, &expected_state, expected_generation, TurnPhase::NeedMove, true,
        |next| next.apply_move(steps),
    )
}

#[tauri::command]
pub fn apply_move(app: State<AppState>, steps: Vec<CheckerStep>) -> Result<MatchSnapshot, String> {
    transition_match_and_persist(&app, true, |next| next.apply_move(steps))
}

#[tauri::command]
pub fn offer_resignation(
    app: State<AppState>,
    level: ResignationLevel,
) -> Result<MatchSnapshot, String> {
    // Offering may interrupt a partially staged move; preserve transient steps.
    transition_match_and_persist(&app, false, |next| next.offer_resignation(level))
}

#[tauri::command]
pub fn respond_resignation(
    app: State<AppState>,
    accept: bool,
) -> Result<MatchSnapshot, String> {
    transition_match_and_persist(&app, accept, |next| next.respond_resignation(accept))
}

#[tauri::command]
pub fn offer_double(app: State<AppState>) -> Result<MatchSnapshot, String> {
    transition_match_and_persist(&app, true, |next| next.offer_double())
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct CubeOfferAdvice {
    pub recommended_action: String,
    pub no_double_equity: Option<f64>,
    pub double_take_equity: Option<f64>,
    pub double_pass_equity: Option<f64>,
    pub no_double_norm_eq: Option<f64>,
    pub double_take_norm_eq: Option<f64>,
    pub double_pass_norm_eq: Option<f64>,
    pub beaver_take_equity: Option<f64>,
    pub beaver_drop_equity: Option<f64>,
    pub equity_loss_if_double: Option<f64>,
    pub equity_loss_if_no_double: Option<f64>,
    pub primary_unit: String,
    pub grade_unit: String,
    pub explanation_fa: String,
    pub lookahead_rolls: u8,
    pub elapsed_ms: u64,
    pub engine_version: Option<String>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct CubeResponseAdvice {
    pub recommended_action: String,
    pub take_equity: f64,
    pub pass_equity: f64,
    pub beaver_equity: Option<f64>,
    pub equity_loss_emg: f64,
    pub match_mwc_before: Option<f64>,
    pub match_mwc_after_take: Option<f64>,
    pub match_mwc_after_pass: Option<f64>,
    pub match_mwc_status: Option<String>,
    pub match_mwc_met: Option<String>,
    pub explanation_fa: String,
    pub lookahead_rolls: u8,
    pub elapsed_ms: u64,
    pub engine_version: Option<String>,
}


/// A completed Crawford game counts as played at the GameOver boundary,
/// before start_next_game flips the persistent crawford_used flag. During the
/// Crawford game itself, its score is still pre-Post-Crawford.
fn has_crawford_been_played(state: &MatchState) -> bool {
    state.crawford_used
        || (state.is_crawford
            && matches!(state.phase, TurnPhase::GameOver | TurnPhase::MatchOver))
}

fn is_post_crawford_match_score(state: &MatchState, away_white: u32, away_black: u32) -> bool {
    has_crawford_been_played(state) && (away_white == 1 || away_black == 1)
}

/// Calculates responder MWC before the response, after taking (integrating
/// single/gammon/backgammon outcomes at the accepted cube value), and after passing.
/// Take does not leave the score unchanged: its MWC is the expected MET value
/// across the possible game results at the doubled cube stake.
fn cube_response_match_mwc(
    state: &MatchState,
    probabilities: &ProbabilityVector,
) -> Option<(f64, f64, f64, String, String)> {
    if state.mode != GameMode::MatchPlay || state.target_score == 0 {
        return None;
    }
    probabilities.validate().ok()?;
    let offerer = state.cube.offered_by?;
    let responder = offerer.opponent();
    if state.turn != responder || state.cube.value == 0 {
        return None;
    }
    let met = MatchEquityTable::kazaross_xg2();
    let met_name = met.name.clone();
    let crawford_has_been_used = has_crawford_been_played(state);

    let responder_mwc = |score: [u32; 2]| -> Option<(f64, String)> {
        let away_white = state.target_score.saturating_sub(score[0]);
        let away_black = state.target_score.saturating_sub(score[1]);
        let post_crawford = crawford_has_been_used && (away_white == 1 || away_black == 1);
        let result = met.lookup(away_white, away_black, post_crawford);
        let white_mwc = result.mwc?;
        let value = if responder == Player::White { white_mwc } else { 1.0 - white_mwc };
        Some((value, format!("{:?}", result.status)))
    };

    let (before, before_status) = responder_mwc(state.score)?;
    let mut pass_score = state.score;
    pass_score[offerer.index()] = pass_score[offerer.index()].saturating_add(state.cube.value);
    let (after_pass, pass_status) = responder_mwc(pass_score)?;

    // ProbabilityVector is expressed from the responder/on-roll perspective.
    // Split GNUbg's cumulative gammon probabilities into mutually exclusive
    // single, gammon, and backgammon outcomes before applying the MET.
    let p = probabilities;
    let weights = [
        ((p.p0_win - p.p1_win_gammon).max(0.0), responder, 1_u32),
        ((p.p1_win_gammon - p.p2_win_bg).max(0.0), responder, 2_u32),
        (p.p2_win_bg, responder, 3_u32),
        (((1.0 - p.p0_win) - p.p3_lose_gammon).max(0.0), offerer, 1_u32),
        ((p.p3_lose_gammon - p.p4_lose_bg).max(0.0), offerer, 2_u32),
        (p.p4_lose_bg, offerer, 3_u32),
    ];
    let accepted_cube_value = state.cube.value.saturating_mul(2);
    let mut weighted_mwc = 0.0;
    let mut total_probability = 0.0;
    let mut take_statuses: Vec<String> = Vec::new();
    for (probability, winner, multiplier) in weights {
        if probability <= 0.0 { continue; }
        let mut final_score = state.score;
        // While the offer is pending cube.value is still the pre-double stake.
        // Accepting the offer doubles it before any checker play resumes.
        final_score[winner.index()] = final_score[winner.index()]
            .saturating_add(accepted_cube_value.saturating_mul(multiplier));
        let (mwc, status) = responder_mwc(final_score)?;
        weighted_mwc += probability * mwc;
        total_probability += probability;
        if !take_statuses.contains(&status) { take_statuses.push(status); }
    }
    if !total_probability.is_finite() || total_probability <= 0.0 {
        return None;
    }
    let after_take = weighted_mwc / total_probability;
    let status = format!(
        "پیش از پاسخ: {before_status}؛ Take: {}؛ Pass: {pass_status}",
        take_statuses.join("/")
    );
    Some((before, after_take, after_pass, status, met_name))
}

/// Two-ply GNUbg cubeful evaluation is the minimum Tutor depth used for
/// cube-response advice. Zero-ply is only a static evaluation and is too weak
/// to present as a teaching recommendation.
const CUBE_TUTOR_LOOKAHEAD_ROLLS: u8 = 2;

#[tauri::command]
pub async fn get_cube_offer_advice(
    app: State<'_, AppState>,
    decision_state: MatchState,
) -> Result<CubeOfferAdvice, String> {
    if decision_state.mode != GameMode::MoneyGame {
        return Err("Match Play cube advice is evaluated by the MET-aware HedgeHog engine.".into());
    }
    if decision_state.phase != TurnPhase::NeedRollOrDouble || !decision_state.can_double() || decision_state.dice.is_some() {
        return Err("در این وضعیت تصمیم Double/No Double در دسترس نیست.".into());
    }

    let beaver_enabled = beaver_enabled_for_cube(
        decision_state.mode,
        decision_state.beaver,
        decision_state.cube.value,
    );
    let gnubg = Arc::clone(&app.gnubg);
    let analysis_state = decision_state.clone();
    let (analysis, beaver_take) = tauri::async_runtime::spawn_blocking(move || {
        if beaver_enabled {
            let (cube, beaver) = gnubg.analyze_cube_hint_with_beaver(
                &analysis_state,
                CUBE_TUTOR_LOOKAHEAD_ROLLS,
            )?;
            Ok::<_, String>((cube, Some(beaver)))
        } else {
            Ok((gnubg.analyze_cube_hint(&analysis_state, CUBE_TUTOR_LOOKAHEAD_ROLLS)?, None))
        }
    })
    .await
    .map_err(|error| format!("Cube offer analysis worker failed: {error}"))??;

    let beaver_context = if let Some(beaver) = beaver_take {
        let take = beaver * 4.0;
        let drop = beaver_drop_equity_in_base_cube_units(decision_state.cube.value);
        if !take.is_finite() {
            return Err("GNUbg returned an invalid Beaver equity.".into());
        }
        Some((take, drop))
    } else {
        None
    };

    let compare = |action: &str| {
        if let Some((beaver_take_equity, beaver_drop_equity)) = beaver_context {
            compare_beaver_enabled_cube_decision(
                action,
                analysis.no_double_equity,
                analysis.double_pass_equity,
                analysis.double_take_equity,
                beaver_take_equity,
                beaver_drop_equity,
            )
        } else {
            compare_cube_decision(
                action,
                analysis.no_double_equity,
                analysis.double_pass_equity,
                analysis.double_take_equity,
            )
        }
    };
    let double_comparison = compare("double_offer")
        .ok_or("GNUbg returned invalid cubeful equities for Double.")?;
    let no_double_comparison = compare("no_double")
        .ok_or("GNUbg returned invalid cubeful equities for No Double.")?;

    let current = app.current_match.lock().map_err(|_| "Lock poisoned")?;
    let same_live_decision = same_match_decision_position(
        &current,
        &decision_state,
        TurnPhase::NeedRollOrDouble,
    );
    let decision_was_recorded = cube_decision_action_is_current(&current, &decision_state);
    if !same_live_decision && !decision_was_recorded {
        return Err("موقعیت بازی هنگام تحلیل تصمیم کیوب تغییر کرد؛ نتیجهٔ قدیمی کنار گذاشته شد.".into());
    }

    let explanation_fa = if double_comparison.best_action == "Double" {
        "طبق ارزیابی cubeful موتور GNUbg، ارزش Double از No Double بیشتر است؛ پاسخ حریف می‌تواند Take یا Pass باشد.".to_string()
    } else {
        "طبق ارزیابی cubeful موتور GNUbg، نگه‌داشتن کیوب (No Double) از پیشنهاد Double ارزش بیشتری دارد.".to_string()
    };

    Ok(CubeOfferAdvice {
        recommended_action: double_comparison.best_action,
        no_double_equity: Some(analysis.no_double_equity),
        double_take_equity: Some(analysis.double_take_equity),
        double_pass_equity: Some(analysis.double_pass_equity),
        no_double_norm_eq: None,
        double_take_norm_eq: None,
        double_pass_norm_eq: None,
        beaver_take_equity: beaver_context.map(|(take, _)| take),
        beaver_drop_equity: beaver_context.map(|(_, drop)| drop),
        equity_loss_if_double: Some(double_comparison.equity_loss_emg),
        equity_loss_if_no_double: Some(no_double_comparison.equity_loss_emg),
        primary_unit: "EMG".into(),
        grade_unit: "EMG".into(),
        explanation_fa,
        lookahead_rolls: analysis.lookahead_rolls,
        elapsed_ms: analysis.elapsed_ms,
        engine_version: analysis.engine_version,
    })
}



/// Evaluates the human response to a computer cube offer using GNUbg's
/// cubeful equities. The offer is reconstructed to its exact pre-double
/// position; stale responses are rejected if the match changes during analysis.
#[tauri::command]
pub async fn get_cube_response_advice(app: State<'_, AppState>) -> Result<CubeResponseAdvice, String> {
    let offered_state = {
        let guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        if guard.phase != TurnPhase::CubeOffered {
            return Err("پیشنهاد دوبرابر کردن فعالی وجود ندارد.".into());
        }
        if guard.cube.offered_by.is_none() {
            return Err("اطلاعات پیشنهاددهندهٔ کیوب ناقص است.".into());
        }
        if guard.dice.is_some() {
            return Err("وضعیت تاس برای تحلیل کیوب معتبر نیست.".into());
        }
        guard.clone()
    };

    let offerer = offered_state.cube.offered_by.ok_or("Missing cube offerer.")?;
    let mut analysis_state = offered_state.clone();
    analysis_state.turn = offerer;
    analysis_state.phase = TurnPhase::NeedRollOrDouble;
    analysis_state.cube.offered_by = None;
    analysis_state.dice = None;

    let beaver_enabled = beaver_enabled_for_cube(
        analysis_state.mode,
        analysis_state.beaver,
        analysis_state.cube.value,
    );
    let original_cube_value = analysis_state.cube.value;
    let gnubg = Arc::clone(&app.gnubg);
    let (analysis, beaver_take_equity) = tauri::async_runtime::spawn_blocking(move || {
        if beaver_enabled {
            let (cube, beaver_take) = gnubg.analyze_cube_hint_with_beaver(
                &analysis_state,
                CUBE_TUTOR_LOOKAHEAD_ROLLS,
            )?;
            Ok::<_, String>((cube, Some(beaver_take)))
        } else {
            Ok((gnubg.analyze_cube_hint(&analysis_state, CUBE_TUTOR_LOOKAHEAD_ROLLS)?, None))
        }
    })
    .await
    .map_err(|error| format!("Cube analysis worker failed: {error}"))??;

    let beaver_equity = if let Some(beaver_take) = beaver_take_equity {
        // GNUbg's nested analysis is normalized to the 4x Beaver cube.
        // Match the established game-review path by restoring original-cube units.
        let beaver_take_original_scale = beaver_take * 4.0;
        let beaver_drop_equity = beaver_drop_equity_in_base_cube_units(original_cube_value);
        if !beaver_take_original_scale.is_finite() {
            return Err("GNUbg returned an invalid Beaver equity.".into());
        }
        Some(-beaver_take_original_scale.max(beaver_drop_equity))
    } else {
        None
    };

    let comparison = if let Some(beaver_take) = beaver_take_equity {
        let beaver_take_original_scale = beaver_take * 4.0;
        let beaver_drop_equity = beaver_drop_equity_in_base_cube_units(original_cube_value);
        compare_beaver_enabled_cube_decision(
            "double_take",
            analysis.no_double_equity,
            analysis.double_pass_equity,
            analysis.double_take_equity,
            beaver_take_original_scale,
            beaver_drop_equity,
        )
    } else {
        compare_cube_decision(
            "double_take",
            analysis.no_double_equity,
            analysis.double_pass_equity,
            analysis.double_take_equity,
        )
    }
    .ok_or("GNUbg returned invalid cubeful equities; no cube advice was generated.")?;

    let match_mwc = if offered_state.mode == GameMode::MatchPlay {
        let gnubg = Arc::clone(&app.gnubg);
        let probability_state = offered_state.clone();
        let responder_probabilities = tauri::async_runtime::spawn_blocking(move || {
            gnubg.analyze_resignation_probabilities(&probability_state, CUBE_TUTOR_LOOKAHEAD_ROLLS)
        })
        .await
        .map_err(|error| format!("Cube response MWC probability worker failed: {error}"))??;
        cube_response_match_mwc(&offered_state, &responder_probabilities)
    } else {
        None
    };
    let (match_mwc_before, match_mwc_after_take, match_mwc_after_pass, match_mwc_status, match_mwc_met) =
        match_mwc.map_or((None, None, None, None, None), |(before, after_take, after_pass, status, met)| {
            (Some(before), Some(after_take), Some(after_pass), Some(status), Some(met))
        });

    // The MET integration above performs a second engine analysis; revalidate
    // the exact pending offer after it completes so a response to an old cube
    // can never be shown for a replacement position.
    let current = app.current_match.lock().map_err(|_| "Lock poisoned")?;
    if !same_match_decision_position(&current, &offered_state, TurnPhase::CubeOffered) {
        return Err("موقعیت بازی هنگام تحلیل تغییر کرد؛ نتیجهٔ قدیمی کنار گذاشته شد.".into());
    }
    let explanation_fa = match comparison.best_action.to_ascii_lowercase().as_str() {
        "take" => "طبق ارزیابی cubeful موتور GNUbg، ادامهٔ بازی پس از قبول کیوب ارزش بیشتری از رد کردن پیشنهاد دارد.".to_string(),
        "pass" => "طبق ارزیابی cubeful موتور GNUbg، گرفتن امتیاز فعلی و پایان دادن به بازی ارزش بیشتری از ادامهٔ موقعیت دارد.".to_string(),
        "beaver" => "در Money Game با قانون Beaver، ارزیابی سه‌گزینه‌ای GNUbg نشان می‌دهد بیور بهترین پاسخ از نظر ارزش مورد انتظار است.".to_string(),
        _ => "این پیشنهاد بر پایهٔ مقایسهٔ ارزش‌های cubeful گزینه‌های پاسخ توسط GNUbg تولید شده است.".to_string(),
    };

    Ok(CubeResponseAdvice {
        recommended_action: comparison.best_action,
        take_equity: -analysis.double_take_equity,
        pass_equity: -analysis.double_pass_equity,
        beaver_equity,
        equity_loss_emg: comparison.equity_loss_emg,
        match_mwc_before,
        match_mwc_after_take,
        match_mwc_after_pass,
        match_mwc_status,
        match_mwc_met,
        explanation_fa,
        lookahead_rolls: analysis.lookahead_rolls,
        elapsed_ms: analysis.elapsed_ms,
        engine_version: analysis.engine_version,
    })
}

#[tauri::command]
pub fn respond_double(
    app: State<AppState>,
    take: bool,
    is_beaver: bool,
) -> Result<MatchSnapshot, String> {
    transition_match_and_persist(&app, true, |next| next.respond_double(take, is_beaver))
}

#[tauri::command]
pub fn respond_beaver(
    app: State<AppState>,
    take: bool,
) -> Result<MatchSnapshot, String> {
    transition_match_and_persist(&app, true, |next| next.respond_beaver(take))
}

fn validate_beaver_tutor_context(
    offered_state: &MatchState,
    beaverer: Player,
    cube_context: &CubeDecisionContext,
    board_before: &Board,
) -> Result<(), String> {
    if cube_context.mode != GameMode::MoneyGame
        || cube_context.mode != offered_state.mode
        || cube_context.target_score != offered_state.target_score
        || cube_context.score != offered_state.score
        || cube_context.is_crawford != offered_state.is_crawford
        || cube_context.jacoby != offered_state.jacoby
        || !beaver_enabled_for_cube(
            cube_context.mode,
            cube_context.beaver,
            cube_context.cube.value,
        )
        || offered_state.cube.value > 64
        || cube_context.cube.offered_by != Some(beaverer.opponent())
        || cube_context.cube.owner.is_some_and(|owner| owner != beaverer.opponent())
        || cube_context.cube.value == 0
        || !cube_context.cube.value.is_power_of_two()
        || cube_context.cube.value.saturating_mul(4) != offered_state.cube.value
        || board_before != &offered_state.board
    {
        return Err("زمینهٔ تاریخی مکعب با پیشنهاد Beaver فعلی هم‌خوانی ندارد.".into());
    }
    Ok(())
}

fn latest_beaver_offer_record(
    state: &MatchState,
    beaverer: Player,
) -> Option<&TurnRecord> {
    state.move_history.last().filter(|record| {
        record.game_number == state.game_number
            && record.turn_index == state.turn_index
            && record.player == beaverer
            && record.action_type == "beaver_offer"
    })
}

/// Evaluates the original doubler's choice after the opponent has Beavered.
/// Reconstructs the exact pre-double board and cube context from the Beaver record.
#[tauri::command]
pub async fn get_beaver_response_advice(app: State<'_, AppState>) -> Result<CubeResponseAdvice, String> {
    let offered_state = {
        let guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        if guard.phase != TurnPhase::BeaverOffered {
            return Err("پیشنهاد Beaver فعالی وجود ندارد.".into());
        }
        let beaverer = guard.cube.offered_by.ok_or("Missing beaver offerer.")?;
        if guard.mode != GameMode::MoneyGame
            || !guard.beaver
            || guard.cube.owner != Some(beaverer)
            || guard.turn != beaverer.opponent()
            || guard.dice.is_some()
            || !(4..=64).contains(&guard.cube.value)
            || !guard.cube.value.is_power_of_two()
            || guard.cube.value % 4 != 0
        {
            return Err("وضعیت پیشنهاد Beaver برای تحلیل معتبر نیست.".into());
        }
        guard.clone()
    };

    let beaverer = offered_state.cube.offered_by.ok_or("Missing beaver offerer.")?;
    let beaver_record = latest_beaver_offer_record(&offered_state, beaverer)
        .ok_or("تاریخچهٔ پیشنهاد Beaver برای بازسازی موقعیت اصلی پیدا نشد.")?;
    let cube_context = beaver_record.cube_context_before.clone()
        .ok_or("اطلاعات مکعب پیش از پیشنهاد Beaver در تاریخچه موجود نیست.")?;
    let board_before = beaver_record.board_before.clone()
        .ok_or("صفحهٔ پیش از پیشنهاد Beaver در تاریخچه موجود نیست.")?;
    validate_beaver_tutor_context(&offered_state, beaverer, &cube_context, &board_before)?;

    let original_cube_value = cube_context.cube.value;
    let mut analysis_state = offered_state.clone();
    analysis_state.board = board_before;
    analysis_state.mode = cube_context.mode;
    analysis_state.target_score = cube_context.target_score;
    analysis_state.score = cube_context.score;
    analysis_state.is_crawford = cube_context.is_crawford;
    analysis_state.jacoby = cube_context.jacoby;
    analysis_state.beaver = cube_context.beaver;
    analysis_state.cube = cube_context.cube;
    analysis_state.cube.offered_by = None;
    analysis_state.turn = beaverer.opponent();
    analysis_state.phase = TurnPhase::NeedRollOrDouble;
    analysis_state.dice = None;

    let gnubg = Arc::clone(&app.gnubg);
    let (analysis, beaver_take) = tauri::async_runtime::spawn_blocking(move || {
        gnubg.analyze_cube_hint_with_beaver(&analysis_state, CUBE_TUTOR_LOOKAHEAD_ROLLS)
    })
    .await
    .map_err(|error| format!("Beaver response analysis worker failed: {error}"))??;

    let beaver_take_original_scale = beaver_take * 4.0;
    let beaver_drop_equity = beaver_drop_equity_in_base_cube_units(original_cube_value);
    let comparison = compare_beaver_response(
        "beaver_take",
        beaver_take_original_scale,
        beaver_drop_equity,
    ).ok_or("GNUbg returned invalid equities for the Beaver response.")?;

    let current = app.current_match.lock().map_err(|_| "Lock poisoned")?;
    if !same_match_decision_position(&current, &offered_state, TurnPhase::BeaverOffered) {
        return Err("موقعیت بازی هنگام تحلیل Beaver تغییر کرد؛ نتیجهٔ قدیمی کنار گذاشته شد.".into());
    }

    let explanation_fa = if comparison.best_action == "Take Beaver" {
        "طبق ارزیابی cubeful موتور GNUbg، قبول کردن Beaver از رد کردن آن ارزش بیشتری دارد.".to_string()
    } else {
        "طبق ارزیابی cubeful موتور GNUbg، رد کردن Beaver و گرفتن امتیاز فعلی ارزش بیشتری دارد.".to_string()
    };

    Ok(CubeResponseAdvice {
        recommended_action: comparison.best_action,
        take_equity: beaver_take_original_scale,
        pass_equity: beaver_drop_equity,
        beaver_equity: None,
        equity_loss_emg: comparison.equity_loss_emg,
        match_mwc_before: None,
        match_mwc_after_take: None,
        match_mwc_after_pass: None,
        match_mwc_status: None,
        match_mwc_met: None,
        explanation_fa,
        lookahead_rolls: analysis.lookahead_rolls,
        elapsed_ms: analysis.elapsed_ms,
        engine_version: analysis.engine_version,
    })
}

#[tauri::command]
pub fn start_next_game_if_unchanged(
    app: State<AppState>,
    expected_state: MatchState,
    expected_generation: u64,
) -> Result<MatchSnapshot, String> {
    let snap = {
        // Preserve the same lock order and durable-before-publish transition
        // as the user-triggered Start Next Game command.
        let mut current = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        if !ai_request_is_current(
            app.ai_turn_generation.load(Ordering::SeqCst),
            expected_generation,
            &current,
            &expected_state,
            TurnPhase::GameOver,
        ) {
            return Ok(build_snapshot(&current));
        }
        let mut pending = app.pending_steps.lock().map_err(|_| "Pending lock poisoned")?;
        let mut swapped = app.dice_swapped.lock().map_err(|_| "Swapped lock poisoned")?;
        let mut next_state = current.clone();
        next_state.start_next_game()?;
        let vs_computer = *app.vs_computer.lock().map_err(|_| "Mode lock poisoned")?;
        let mut db = app.db.lock().map_err(|_| "DB lock poisoned")?;
        // A settings change may invalidate the token while this transition
        // waits for SQLite; never start the next game with that stale token.
        if app.ai_turn_generation.load(Ordering::SeqCst) != expected_generation {
            return Ok(build_snapshot(&current));
        }
        db.save_autosave(&next_state, &[], false, vs_computer)?;
        app.rollout_cancel.store(true, Ordering::SeqCst);
        app.ai_turn_generation.fetch_add(1, Ordering::SeqCst);
        app.gnubg.cancel_active();
        *current = next_state;
        pending.clear();
        *swapped = false;
        build_snapshot(&current)
    };
    if let Ok(mut last) = app.last_autosave_digest.lock() {
        *last = None;
    }
    Ok(snap)
}

#[tauri::command]
pub fn start_next_game(app: State<AppState>) -> Result<MatchSnapshot, String> {
    let snap = {
        // Match the lock order used by new_match/load_saved_match.
        let mut current = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        let mut pending = app
            .pending_steps
            .lock()
            .map_err(|_| "Pending lock poisoned")?;
        let mut swapped = app
            .dice_swapped
            .lock()
            .map_err(|_| "Swapped lock poisoned")?;
        // Prepare the transition on a copy. A failed state transition or database
        // write must leave the live completed game untouched.
        let mut next_state = current.clone();
        next_state.start_next_game()?;
        let vs_computer = *app
            .vs_computer
            .lock()
            .map_err(|_| "Mode lock poisoned")?;
        let mut db = app.db.lock().map_err(|_| "DB lock poisoned")?;
        db.save_autosave(&next_state, &[], false, vs_computer)?;

        // Publish the new game only after its autosave is durable.
        app.rollout_cancel.store(true, Ordering::SeqCst);
        app.ai_turn_generation.fetch_add(1, Ordering::SeqCst);
        app.gnubg.cancel_active();
        *current = next_state;
        pending.clear();
        *swapped = false;
        build_snapshot(&current)
    };
    if let Ok(mut last) = app.last_autosave_digest.lock() {
        *last = None;
    }
    Ok(snap)
}

/// Persist an imported position before publishing it to the live match.
/// Import is a full position replacement: staged checker steps and dice orientation
/// belong to the outgoing position and must never leak into the imported one.
fn persist_and_publish_imported_match(
    app: &AppState,
    mut imported: MatchState,
) -> Result<MatchSnapshot, String> {
    imported.resolve_forced_pass_if_needed()?;
    imported.validate_for_play()?;
    let snapshot = {
        // Match lifecycle lock order: current -> pending -> dice orientation
        // -> computer mode -> database. Keep all guards until the new autosave
        // is committed so an AI result or UI transition cannot interleave.
        let mut current = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        let mut pending = app.pending_steps.lock().map_err(|_| "Pending lock poisoned")?;
        let mut dice_swapped = app.dice_swapped.lock().map_err(|_| "Swapped lock poisoned")?;
        let vs_computer = *app.vs_computer.lock().map_err(|_| "Mode lock poisoned")?;
        let mut db = app.db.lock().map_err(|_| "DB lock poisoned")?;

        db.save_autosave(&imported, &[], false, vs_computer)?;

        // The import is durable. Only now invalidate the outgoing AI cycle
        // and publish the new state and its clean transient UI state.
        app.rollout_cancel.store(true, Ordering::SeqCst);
        app.ai_turn_generation.fetch_add(1, Ordering::SeqCst);
        app.gnubg.cancel_active();
        *current = imported;
        pending.clear();
        *dice_swapped = false;
        build_snapshot(&current)
    };

    if let Ok(mut last) = app.last_autosave_digest.lock() {
        *last = None;
    }
    Ok(snapshot)
}

#[tauri::command]
pub fn load_xgid_position(app: State<AppState>, xgid: String) -> Result<MatchSnapshot, String> {
    let parsed = decode_xgid(&xgid)?;
    persist_and_publish_imported_match(&app, parsed)
}

#[tauri::command]
pub fn load_ogid_position(app: State<AppState>, ogid: String) -> Result<MatchSnapshot, String> {
    let parsed = decode_ogid(&ogid)?;
    persist_and_publish_imported_match(&app, parsed)
}

#[tauri::command]
pub fn export_ogxm(app: State<AppState>) -> Result<String, String> {
    let guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
    encode_ogxm(&guard)
}

#[tauri::command]
pub fn import_ogxm(app: State<AppState>, ogxm: String) -> Result<MatchSnapshot, String> {
    let parsed = decode_ogxm(&ogxm)?;
    persist_and_publish_imported_match(&app, parsed)
}

/// Computes a post-game error & PR summary for `game_number` (defaults to current game).
/// Uses GNU Backgammon 0-ply when available; returns an empty-PR summary with an explicit
/// note if GNUbg is not installed.
#[tauri::command]
pub async fn analyze_game_summary(
    app: State<'_, AppState>,
    game_number: Option<u32>,
) -> Result<GameSummary, String> {
    let state_snapshot = {
        let guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        guard.clone()
    };
    let target_game = game_number.unwrap_or(state_snapshot.game_number);
    let gnubg = Arc::clone(&app.gnubg);

    tauri::async_runtime::spawn_blocking(move || -> GameSummary {
        if !gnubg.info().capabilities.is_ready {
            let mut empty = compute_game_summary(&[]);
            empty.note =
                "GNU Backgammon CLI is not installed; install GNUbg to compute engine-backed PR and blunders."
                    .into();
            return empty;
        }

        let mut analyses: Vec<TurnAnalysis> = Vec::new();
        let mut missing_legacy_board = false;
        let mut missing_cube_context = false;
        let mut missing_cubeful_equity = false;
        let mut cubeless_checker_fallbacks = 0usize;
        let mut beaver_analysis_failures = 0usize;
        let mut cube_analysis_failures = 0usize;
        let mut prev_board = Board::standard();
        let thresholds = ErrorThresholds::default();

        for rec in state_snapshot
            .move_history
            .iter()
            .filter(|r| r.game_number == target_game)
        {
            // New records carry exact pre-action board and cube/match state.
            // Legacy records remain readable, but cannot be graded as cubeful
            // when the historical match context is absent.
            let board_before = match rec.board_before.clone() {
                Some(board) => board,
                None => {
                    missing_legacy_board = true;
                    prev_board.clone()
                }
            };
            let context = rec.cube_context_before.as_ref();

            if rec.action_type == "move" {
                if let Some(dice) = rec.dice {
                    let legal = generate_legal_moves(&board_before, rec.player, dice);
                    let is_forced = legal.len() <= 1;
                    if !is_forced {
                        let context = context;
                        let mode = context.map(|ctx| ctx.mode).unwrap_or(state_snapshot.mode);
                        let target_score = context
                            .map(|ctx| ctx.target_score)
                            .unwrap_or(state_snapshot.target_score);
                        let jacoby = context.map(|ctx| ctx.jacoby).unwrap_or(state_snapshot.jacoby);
                        let beaver = context.map(|ctx| ctx.beaver).unwrap_or(state_snapshot.beaver);

                        let mut eval_state = MatchState::new(mode, target_score, jacoby, beaver);
                        eval_state.board = board_before.clone();
                        eval_state.turn = rec.player;
                        eval_state.dice = Some(dice);
                        eval_state.phase = TurnPhase::NeedMove;
                        if let Some(ctx) = context {
                            eval_state.score = ctx.score;
                            eval_state.is_crawford = ctx.is_crawford;
                            eval_state.cube = ctx.cube.clone();
                        } else {
                            eval_state.score = state_snapshot.score;
                            eval_state.is_crawford = state_snapshot.is_crawford;
                        }

                        if let Ok(hint) = gnubg.analyze_hint(&eval_state, 0, 32) {
                            if let Some(best) = hint.moves.first() {
                                let played_eval = hint.moves.iter().find(|m| {
                                    m.steps.as_ref().is_some_and(|st| {
                                        validate_and_apply_step_sequence(
                                            &board_before,
                                            rec.player,
                                            dice,
                                            st,
                                        )
                                        .is_some_and(|b| b == rec.board_after)
                                    })
                                });
                                if let Some(played) = played_eval {
                                    let has_historical_context = context.is_some();
                                    let use_cubeful = has_historical_context
                                        && best.equity_kind == "Cubeful"
                                        && played.equity_kind == "Cubeful";
                                    if mode != GameMode::MatchPlay || use_cubeful {
                                        let (best_equity, played_equity) = if use_cubeful {
                                            (best.engine_equity, played.engine_equity)
                                        } else {
                                            cubeless_checker_fallbacks += 1;
                                            (best.cubeless_equity, played.cubeless_equity)
                                        };
                                        // XG2 excludes a checker decision when every
                                        // legal alternative is within 0.001 equity.
                                        // Only apply this when GNUbg returned the full
                                        // legal candidate set; otherwise keep it counted.
                                        let xg2_obvious = hint.moves.len() >= legal.len()
                                            && hint.moves.last().and_then(|worst| {
                                                let worst_equity = if use_cubeful
                                                    && worst.equity_kind == "Cubeful"
                                                {
                                                    worst.engine_equity
                                                } else if !use_cubeful {
                                                    worst.cubeless_equity
                                                } else {
                                                    return None;
                                                };
                                                is_xg2_obvious_checker_move(best_equity, worst_equity)
                                            }).unwrap_or(false);
                                        let loss = (best_equity - played_equity).max(0.0);
                                        let best_board = best.steps.as_ref().and_then(|steps| {
                                            validate_and_apply_step_sequence(
                                                &board_before,
                                                rec.player,
                                                dice,
                                                steps,
                                            )
                                        });
                                        let explanation_fa = best_board
                                            .as_ref()
                                            .map(|board| {
                                                explain_move_difference_fa(
                                                    &rec.board_after,
                                                    board,
                                                    rec.player,
                                                    loss,
                                                )
                                            })
                                            .unwrap_or_else(|| {
                                                format!(
                                                    "حرکت برتر موتور «{}» است؛ اما بازسازی موقعیت نهایی آن برای توضیح تاکتیکی ممکن نشد.",
                                                    best.move_notation
                                                )
                                            });
                                        analyses.push(TurnAnalysis {
                                            turn_index: rec.turn_index,
                                            player: rec.player,
                                            is_cube_decision: false,
                                            is_forced: xg2_obvious,
                                            best_move: best.move_notation.clone(),
                                            best_steps: best.steps.clone(),
                                            explanation_fa,
                                            played_move: played.move_notation.clone(),
                                            best_equity,
                                            played_equity,
                                            equity_loss_emg: loss,
                                            error_class: classify_error(loss, thresholds),
                                        });
                                    } else if context.is_none() {
                                        missing_cube_context = true;
                                    } else {
                                        missing_cubeful_equity = true;
                                    }
                                }
                            }
                        }
                    }
                }
            } else if matches!(
                rec.action_type.as_str(),
                "beaver" | "beaver_offer" | "beaver_take" | "beaver_pass"
            ) {
                let Some(ctx) = context else {
                    missing_cube_context = true;
                    prev_board = rec.board_after.clone();
                    continue;
                };

                if rec.action_type == "beaver" || rec.action_type == "beaver_offer" {
                    // The offer record stores the context immediately before
                    // the original double was accepted as a Beaver. Rebuild
                    // both the ordinary take/pass alternatives and the
                    // four-times cube response that the original doubler faces.
                    let original_doubler = ctx.cube.offered_by.unwrap_or(rec.player.opponent());
                    let mut initial_position =
                        MatchState::new(ctx.mode, ctx.target_score, ctx.jacoby, ctx.beaver);
                    initial_position.board = board_before.clone();
                    initial_position.turn = original_doubler;
                    initial_position.dice = None;
                    initial_position.phase = TurnPhase::NeedRollOrDouble;
                    initial_position.score = ctx.score;
                    initial_position.is_crawford = ctx.is_crawford;
                    initial_position.cube = ctx.cube.clone();
                    // The stored context is captured while the original
                    // double is pending; clear that transient offer marker
                    // before asking GNUbg to evaluate the pre-offer position.
                    initial_position.cube.offered_by = None;

                    let mut beaver_position = initial_position.clone();
                    beaver_position.cube.value = ctx.cube.value.saturating_mul(4);
                    beaver_position.cube.owner = Some(rec.player);
                    beaver_position.cube.offered_by = None;
                    beaver_position.turn = original_doubler;

                    let initial_hint = gnubg.analyze_cube_hint(&initial_position, 0);
                    let beaver_hint = gnubg.analyze_no_double_equity(&beaver_position, 0);
                    match (initial_hint, beaver_hint) {
                        (Ok(initial), Ok(beaver_equity)) => {
                            // Convert the nested 4x-cube equity back to the
                            // original cube scale before comparing it with
                            // the original Double/Take/Pass alternatives.
                            let beaver_take_equity = beaver_equity * 4.0;
                            let drop_equity = beaver_drop_equity_in_base_cube_units(ctx.cube.value);
                            if let Some(comparison) = compare_beaver_offer_decision(
                                &rec.action_type,
                                initial.double_pass_equity,
                                initial.double_take_equity,
                                beaver_take_equity,
                                drop_equity,
                            ) {
                                analyses.push(TurnAnalysis {
                                    turn_index: rec.turn_index,
                                    player: rec.player,
                                    is_cube_decision: true,
                                    is_forced: false,
                                    best_move: comparison.best_action.clone(),
                                    best_steps: None,
                                    explanation_fa: format!(
                                        "تصمیم برتر «{}» بود؛ تصمیم ثبت‌شده «{}» است و اختلاف ارزش آن {:.3} است.",
                                        comparison.best_action,
                                        comparison.played_action,
                                        comparison.equity_loss_emg
                                    ),
                                    played_move: comparison.played_action.clone(),
                                    best_equity: comparison.best_equity,
                                    played_equity: comparison.played_equity,
                                    equity_loss_emg: comparison.equity_loss_emg,
                                    error_class: classify_error(comparison.equity_loss_emg, thresholds),
                                });
                            } else {
                                beaver_analysis_failures += 1;
                            }
                        }
                        _ => beaver_analysis_failures += 1,
                    }
                } else {
                    // The response record carries the exact pending Beaver
                    // cube context: the original doubler is on roll, the
                    // beaverer owns the four-times cube, and dropping loses
                    // half of its displayed value.
                    let beaverer = ctx.cube.offered_by.unwrap_or(rec.player.opponent());
                    let original_doubler = beaverer.opponent();
                    let mut response_position =
                        MatchState::new(ctx.mode, ctx.target_score, ctx.jacoby, ctx.beaver);
                    response_position.board = board_before.clone();
                    response_position.turn = original_doubler;
                    response_position.dice = None;
                    response_position.phase = TurnPhase::NeedRollOrDouble;
                    response_position.score = ctx.score;
                    response_position.is_crawford = ctx.is_crawford;
                    response_position.cube = ctx.cube.clone();
                    response_position.cube.offered_by = None;

                    match gnubg.analyze_no_double_equity(&response_position, 0) {
                        Ok(take_equity) => {
                            // This response is graded entirely at the displayed
                            // four-times cube scale: dropping half the cube is -0.5.
                            let drop_equity = -0.5;
                            if let Some(comparison) = compare_beaver_response(
                                &rec.action_type,
                                take_equity,
                                drop_equity,
                            ) {
                                analyses.push(TurnAnalysis {
                                    turn_index: rec.turn_index,
                                    player: rec.player,
                                    is_cube_decision: true,
                                    is_forced: false,
                                    best_move: comparison.best_action.clone(),
                                    best_steps: None,
                                    explanation_fa: format!(
                                        "تصمیم برتر «{}» بود؛ تصمیم ثبت‌شده «{}» است و اختلاف ارزش آن {:.3} است.",
                                        comparison.best_action,
                                        comparison.played_action,
                                        comparison.equity_loss_emg
                                    ),
                                    played_move: comparison.played_action.clone(),
                                    best_equity: comparison.best_equity,
                                    played_equity: comparison.played_equity,
                                    equity_loss_emg: comparison.equity_loss_emg,
                                    error_class: classify_error(comparison.equity_loss_emg, thresholds),
                                });
                            } else {
                                beaver_analysis_failures += 1;
                            }
                        }
                        Err(_) => beaver_analysis_failures += 1,
                    }
                }
            } else if matches!(
                rec.action_type.as_str(),
                "no_double" | "double_offer" | "double_take" | "double_pass"
            ) {
                let Some(ctx) = context else {
                    missing_cube_context = true;
                    prev_board = rec.board_after.clone();
                    continue;
                };

                let offerer = ctx.cube.offered_by.unwrap_or(rec.player);
                let mut eval_state =
                    MatchState::new(ctx.mode, ctx.target_score, ctx.jacoby, ctx.beaver);
                eval_state.board = board_before.clone();
                eval_state.turn = offerer;
                eval_state.dice = None;
                eval_state.phase = TurnPhase::NeedRollOrDouble;
                eval_state.score = ctx.score;
                eval_state.is_crawford = ctx.is_crawford;
                eval_state.cube = ctx.cube.clone();
                eval_state.cube.offered_by = None;

                match gnubg.analyze_cube_hint(&eval_state, 0) {
                    Ok(cube) => {
                        let beaver_enabled = beaver_enabled_for_cube(
                            ctx.mode,
                            ctx.beaver,
                            ctx.cube.value,
                        );
                        let (comparison, count_decision) = if beaver_enabled {
                            // For a pending double response, rec.player is the
                            // responder; for no-double/double-offer it is the
                            // original doubler. Model the Beaver as a nested
                            // four-times cube response, not as ordinary Take.
                            let responder = if matches!(
                                rec.action_type.as_str(),
                                "double_take" | "double_pass"
                            ) {
                                rec.player
                            } else {
                                rec.player.opponent()
                            };
                            let mut beaver_position = eval_state.clone();
                            beaver_position.cube.value = ctx.cube.value.saturating_mul(4);
                            beaver_position.cube.owner = Some(responder);
                            beaver_position.cube.offered_by = None;
                            beaver_position.turn = offerer;

                            match gnubg.analyze_no_double_equity(&beaver_position, 0) {
                                Ok(beaver_equity) => {
                                    let beaver_drop_equity =
                                        beaver_drop_equity_in_base_cube_units(ctx.cube.value);
                                    let beaver_take_equity =
                                        beaver_equity * 4.0;
                                    let beaver_doubler_equity =
                                        beaver_take_equity.max(beaver_drop_equity);
                                    let best_double_response = cube.double_pass_equity
                                        .min(cube.double_take_equity)
                                        .min(beaver_doubler_equity);
                                    let count_decision = rec.action_type != "no_double"
                                        || is_xg2_counted_no_double(
                                            cube.no_double_equity,
                                            best_double_response,
                                        ).unwrap_or(true);
                                    (
                                        compare_beaver_enabled_cube_decision(
                                            &rec.action_type,
                                            cube.no_double_equity,
                                            cube.double_pass_equity,
                                            cube.double_take_equity,
                                            beaver_take_equity,
                                            beaver_drop_equity,
                                        ),
                                        count_decision,
                                    )
                                }
                                Err(_) => (None, true),
                            }
                        } else {
                            let best_double_response =
                                cube.double_pass_equity.min(cube.double_take_equity);
                            let count_decision = rec.action_type != "no_double"
                                || is_xg2_counted_no_double(
                                    cube.no_double_equity,
                                    best_double_response,
                                ).unwrap_or(true);
                            (
                                compare_cube_decision(
                                    &rec.action_type,
                                    cube.no_double_equity,
                                    cube.double_pass_equity,
                                    cube.double_take_equity,
                                ),
                                count_decision,
                            )
                        };

                        if let Some(comparison) = comparison {
                            analyses.push(TurnAnalysis {
                                turn_index: rec.turn_index,
                                player: rec.player,
                                is_cube_decision: true,
                                is_forced: !count_decision,
                                best_move: comparison.best_action.clone(),
                                best_steps: None,
                                explanation_fa: format!(
                                    "تصمیم برتر «{}» بود؛ تصمیم ثبت‌شده «{}» است و اختلاف ارزش آن {:.3} است.",
                                    comparison.best_action,
                                    comparison.played_action,
                                    comparison.equity_loss_emg
                                ),
                                played_move: comparison.played_action.clone(),
                                best_equity: comparison.best_equity,
                                played_equity: comparison.played_equity,
                                equity_loss_emg: comparison.equity_loss_emg,
                                error_class: classify_error(comparison.equity_loss_emg, thresholds),
                            });
                        } else if beaver_enabled {
                            beaver_analysis_failures += 1;
                        } else {
                            cube_analysis_failures += 1;
                        }
                    }
                    Err(_) => cube_analysis_failures += 1,
                }
            }

            prev_board = rec.board_after.clone();
        }

        let mut summary = compute_game_summary(&analyses);
        summary.note = "GNU Backgammon 0-ply analysis with XG2-style PR decision counting: checker choices within 0.001 equity are excluded, and obvious No-double choices at least 0.200 EMG better than the best double response are excluded. This matches XG2's documented counting thresholds, but GNUbg evaluations and analysis depth are not numerically identical to XG2.".into();
        if missing_legacy_board {
            summary.note.push_str(" Some legacy turns lack an exact pre-action board and may be reconstructed incompletely.");
        }
        if missing_cube_context {
            summary.note.push_str(" Legacy decisions without historical cube/match context were omitted rather than graded with the current score or cube.");
        }
        if missing_cubeful_equity {
            summary.note.push_str(" Some Match Play checker decisions were omitted because GNUbg did not return cubeful EMG for those records.");
        }
        if cubeless_checker_fallbacks > 0 {
            summary.note.push_str(&format!(" {} checker decision(s) were graded with cubeless equity because historical cubeful context or EMG was unavailable; these scores do not include doubling-cube effects.", cubeless_checker_fallbacks));
        }
        if beaver_analysis_failures > 0 {
            summary.note.push_str(&format!(" GNUbg Beaver-specific cubeful analysis could not be completed for {} recorded decision(s); those decisions were omitted rather than approximated as ordinary take/pass decisions.", beaver_analysis_failures));
        }
        if cube_analysis_failures > 0 {
            summary.note.push_str(&format!(" GNUbg cube analysis failed for {} recorded decision(s); those decisions were omitted.", cube_analysis_failures));
        }
        summary
    })
    .await
    .map_err(|e| format!("Game summary worker failed: {}", e))
}

#[tauri::command]
pub fn save_current_match(app: State<AppState>) -> Result<String, String> {
    let guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
    let db = app.db.lock().map_err(|_| "DB lock poisoned")?;
    db.save_match(&guard)?;
    Ok(guard.id.clone())
}

fn is_reselecting_active_match(active_id: &str, selected_id: &str) -> bool {
    active_id == selected_id
}

#[tauri::command]
pub fn load_saved_match(app: State<AppState>, id: String) -> Result<MatchSnapshot, String> {
    let snap = {
        // Canonical lifecycle order: current -> pending -> dice orientation
        // -> computer mode -> DB. The DB transaction archives the outgoing
        // position and installs the selected match as active autosave atomically.
        let mut current = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        let mut pending = app
            .pending_steps
            .lock()
            .map_err(|_| "Pending lock poisoned")?;
        let mut dice_swapped = app
            .dice_swapped
            .lock()
            .map_err(|_| "Swapped lock poisoned")?;
        let vs_computer = app
            .vs_computer
            .lock()
            .map_err(|_| "Mode lock poisoned")?;

        if is_reselecting_active_match(&current.id, &id) {
            // Selecting the active match is a no-op: preserve its staged move.
            build_snapshot(&current)
        } else {
            let loaded = {
                let mut db = app.db.lock().map_err(|_| "DB lock poisoned")?;
                let mut loaded = db.load_match(&id)?;
                let now = crate::core::clock::now_ms();
                resume_clock_for_active_match(&mut loaded, *vs_computer, now);
                loaded.validate_for_play()?;
                loaded.resolve_forced_pass_if_needed()?;
                db.archive_and_activate_saved_match(
                    &current,
                    &pending,
                    &loaded,
                    *vs_computer,
                )?;
                loaded
            };

            // Persistence succeeded. Only now invalidate old analysis and
            // publish the selected state plus its clean transient UI state.
            app.rollout_cancel.store(true, Ordering::SeqCst);
            app.ai_turn_generation.fetch_add(1, Ordering::SeqCst);
            app.gnubg.cancel_active();
            *current = loaded;
            pending.clear();
            *dice_swapped = false;
            if let Ok(mut last) = app.last_autosave_digest.lock() {
                *last = None;
            }
            build_snapshot(&current)
        }
    };
    Ok(snap)
}

#[tauri::command]
pub fn list_saved_matches(app: State<AppState>) -> Result<Vec<SavedMatchSummary>, String> {
    let db = app.db.lock().map_err(|_| "DB lock poisoned")?;
    db.list_matches()
}

#[tauri::command]
pub fn delete_saved_match(app: State<AppState>, id: String) -> Result<(), String> {
    if id.trim().is_empty() {
        return Err("A saved match ID is required.".into());
    }
    let db = app.db.lock().map_err(|_| "DB lock poisoned")?;
    db.delete_match(&id)
}

#[tauri::command]
pub fn get_engine_info(app: State<AppState>) -> Result<EngineInfo, String> {
    Ok(app.gnubg.info())
}

#[tauri::command]
pub fn set_engine_path(app: State<AppState>, path: String) -> Result<EngineInfo, String> {
    let trimmed = path.trim().to_string();
    {
        let db = app.db.lock().map_err(|_| "DB lock poisoned")?;
        db.set_setting("gnubg_path", &trimmed)?;
    }
    app.gnubg
        .set_path(if trimmed.is_empty() { None } else { Some(trimmed) })?;
    Ok(app.gnubg.info())
}

/// Creates an isolated, manually rolled snapshot for the Transcribe workspace.
#[tauri::command]
pub fn get_transcribe_snapshot(
    ogid: String,
    d1: u8,
    d2: u8,
) -> Result<MatchSnapshot, String> {
    let mut position = decode_ogid(&ogid)?;
    position.set_manual_dice(d1, d2)?;
    Ok(build_snapshot(&position))
}

/// Applies a transcribed move to a local MatchState snapshot without touching AppState.
#[tauri::command]
pub fn apply_transcribe_move(
    position_before: MatchState,
    steps: Vec<CheckerStep>,
) -> Result<MatchSnapshot, String> {
    let mut position = position_before;
    position.apply_move(steps)?;
    Ok(build_snapshot(&position))
}

/// Validate a manually transcribed checker move against the official legal-move generator.
/// The position is decoded and mutated only as a local snapshot; the active match is untouched.
#[tauri::command]
pub fn validate_transcribe_move(
    ogid: String,
    d1: u8,
    d2: u8,
    notation: String,
) -> Result<String, String> {
    let mut position = decode_ogid(&ogid)?;
    position.set_manual_dice(d1, d2)?;
    let dice = position.dice.ok_or("Transcribe position has no active dice.")?;
    let steps = resolve_gnubg_notation_steps(&position.board, position.turn, dice, &notation)
        .ok_or("حرکت ثبت‌شده با این موقعیت و تاس‌ها مطابقت ندارد یا حرکت کامل و قانونی نیست.")?;
    position.apply_move(steps)?;
    Ok(encode_ogid(&position))
}

/// Analyze a transcribed position without replacing or mutating the live match.
#[tauri::command]
pub async fn analyze_transcribe_position(
    app: State<'_, AppState>,
    ogid: String,
    d1: u8,
    d2: u8,
    lookahead_rolls: u8,
) -> Result<HintAnalysisResult, String> {
    if lookahead_rolls > 2 {
        return Err("Transcribe analysis depth must be between 0 and 2 ply.".into());
    }
    let mut position = decode_ogid(&ogid)?;
    position.set_manual_dice(d1, d2)?;
    let engine_kind = *app.active_engine.lock().map_err(|_| "Engine lock poisoned")?;
    app.gnubg.prepare_analysis()?;
    let gnubg = Arc::clone(&app.gnubg);
    tauri::async_runtime::spawn_blocking(move || {
        if engine_kind == EngineKind::Gnubg {
            if !gnubg.info().capabilities.is_ready {
                return Err("GNU Backgammon was selected, but the engine is not ready.".into());
            }
            return gnubg.analyze_hint(&position, lookahead_rolls, 12)
                .map_err(|error| format!("Transcribe analysis failed: {error}"));
        }
        if engine_kind == EngineKind::Auto && gnubg.info().capabilities.is_ready {
            if let Ok(result) = gnubg.analyze_hint(&position, lookahead_rolls, 12) {
                return Ok(result);
            }
        }
        HeuristicEngine::new().analyze_hint(&position, lookahead_rolls, 12)
    })
    .await
    .map_err(|error| format!("Transcribe analysis worker failed: {error}"))?
}

#[tauri::command]
pub async fn analyze_current_hint(
    app: State<'_, AppState>,
    lookahead_rolls: u8,
) -> Result<HintAnalysisResult, String> {
    let (state, engine_kind) = {
        let guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        let kind = *app
            .active_engine
            .lock()
            .map_err(|_| "Engine lock poisoned")?;
        (guard.clone(), kind)
    };
    app.gnubg.prepare_analysis()?;
    let gnubg = Arc::clone(&app.gnubg);
    tauri::async_runtime::spawn_blocking(move || {
        // An explicit GNUbg selection must never silently downgrade to the
        // approximate heuristic engine: doing so would misrepresent analysis
        // quality and make offline packaging failures invisible.
        if engine_kind == EngineKind::Gnubg {
            if !gnubg.info().capabilities.is_ready {
                return Err("GNU Backgammon was selected, but the bundled/configured engine is not ready.".into());
            }
            return gnubg
                .analyze_hint(&state, lookahead_rolls, 12)
                .map_err(|error| format!("GNU Backgammon analysis failed: {}", error));
        }
        if engine_kind == EngineKind::Auto && gnubg.info().capabilities.is_ready {
            if let Ok(result) = gnubg.analyze_hint(&state, lookahead_rolls, 12) {
                return Ok(result);
            }
        }
        HeuristicEngine::new().analyze_hint(&state, lookahead_rolls, 12)
    })
    .await
    .map_err(|e| format!("Analysis worker task failed: {}", e))?
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct MoveDecisionEvaluation {
    pub match_id: String,
    pub game_number: u32,
    pub turn_index: u32,
    pub player: Player,
    pub engine_id: String,
    pub depth_label: String,
    pub played_move: String,
    pub best_move: String,
    pub played_equity: f64,
    pub best_equity: f64,
    pub equity_loss: f64,
    /// Normalized EMG loss used for Tutor error labels even when the display unit is MWC.
    pub error_loss_emg: f64,
    pub best_steps: Option<Vec<CheckerStep>>,
    pub score_label: String,
    pub error_class: String,
    pub explanation_fa: String,
}

/// GNUbg's current hint parser exposes money-game Equity, not match-winning chance.
/// Keep this boundary explicit so Match Play is never graded with money-game thresholds.
fn validate_gnubg_tutor_mode(mode: GameMode) -> Result<(), String> {
    if mode == GameMode::MatchPlay {
        Err("GNUbg Tutor cannot yet grade Match Play: its current hint output is parsed as money-game Equity, not MET-aware MWC. Select HedgeHog for Match Play MWC evaluation; no money-game error class was applied.".into())
    } else {
        Ok(())
    }
}

/// Evaluates a completed decision against the exact pre-move snapshot.
/// Requires GNUbg-backed equity; the heuristic fallback is deliberately not used for grading.
#[tauri::command]
pub async fn analyze_move_decision(
    app: State<'_, AppState>,
    position_before: MatchState,
    played_steps: Vec<CheckerStep>,
    lookahead_rolls: u8,
) -> Result<MoveDecisionEvaluation, String> {
    validate_gnubg_tutor_mode(position_before.mode)?;
    let selected_engine = *app.active_engine.lock().map_err(|_| "Engine lock poisoned")?;
    if selected_engine == EngineKind::Heuristic {
        return Err("ارزیابی Equity مربی با موتور Heuristic انجام نمی‌شود؛ برای نمره‌دهی معتبر از GNUbg در بازی پولی یا HedgeHog برای MWC مسابقه استفاده کنید.".into());
    }
    let gnubg = Arc::clone(&app.gnubg);
    tauri::async_runtime::spawn_blocking(move || {
        if position_before.phase != TurnPhase::NeedMove {
            return Err("Tutor evaluation requires the position immediately before a checker move.".into());
        }
        let dice = position_before.dice.ok_or("Tutor evaluation requires the original dice roll.")?;
        let played_board = validate_and_apply_step_sequence(
            &position_before.board,
            position_before.turn,
            dice,
            &played_steps,
        )
        .ok_or("The submitted move is not a complete legal move for the saved position.")?;

        if !gnubg.info().capabilities.is_ready {
            return Err("A GNU Backgammon engine is required for reliable Tutor grading. The heuristic fallback can suggest moves but cannot provide equity-based grades.".into());
        }

        let hint = gnubg.analyze_hint(&position_before, lookahead_rolls.min(4), 32)?;
        let best = hint.moves.first().ok_or("GNU Backgammon returned no ranked moves.")?;
        let best_steps = best.steps.as_ref().ok_or("The engine's best move could not be resolved to legal checker steps.")?;
        let best_board = validate_and_apply_step_sequence(
            &position_before.board,
            position_before.turn,
            dice,
            best_steps,
        )
        .ok_or("The engine's best move failed legal-move validation.")?;

        let played = hint.moves.iter().find(|candidate| {
            candidate.steps.as_ref().is_some_and(|steps| {
                validate_and_apply_step_sequence(
                    &position_before.board,
                    position_before.turn,
                    dice,
                    steps,
                )
                .is_some_and(|board| board == played_board)
            })
        })
        .ok_or("GNU Backgammon did not return an equity for the move that was played; no grade was generated.")?;

        let equity_loss = (best.engine_equity - played.engine_equity).max(0.0);
        let error_class = format!("{:?}", classify_error(equity_loss, tutor_error_thresholds()));
        let explanation_fa = explain_move_difference_fa(
            &played_board,
            &best_board,
            position_before.turn,
            equity_loss,
        );

        Ok(MoveDecisionEvaluation {
            match_id: position_before.id,
            game_number: position_before.game_number,
            turn_index: position_before.turn_index,
            player: position_before.turn,
            engine_id: hint.engine_id,
            depth_label: hint.native_ply_label,
            played_move: played.move_notation.clone(),
            best_move: best.move_notation.clone(),
            played_equity: played.engine_equity,
            best_equity: best.engine_equity,
            equity_loss,
            error_loss_emg: equity_loss,
            best_steps: Some(best_steps.clone()),
            score_label: "افت Equity".into(),
            error_class,
            explanation_fa,
        })
    })
    .await
    .map_err(|e| format!("Tutor evaluation worker failed: {}", e))?
}

#[tauri::command]
pub fn cancel_engine_analysis(app: State<AppState>) -> Result<(), String> {
    app.gnubg.cancel_active();
    Ok(())
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct MatchMwcInfo {
    pub met_name: String,
    pub status: String,
    pub source_note: String,
    pub mwc_white: Option<f64>,
    pub mwc_black: Option<f64>,
    pub is_post_crawford: bool,
}

#[tauri::command]
pub fn get_current_mwc(app: State<AppState>) -> Result<Option<MatchMwcInfo>, String> {
    let state = app.current_match.lock().map_err(|_| "Lock poisoned")?;
    if state.mode != GameMode::MatchPlay || state.target_score == 0 {
        return Ok(None);
    }
    let away_w = state.target_score.saturating_sub(state.score[0]);
    let away_b = state.target_score.saturating_sub(state.score[1]);
    let is_post_crawford = is_post_crawford_match_score(&state, away_w, away_b);
    let met = MatchEquityTable::kazaross_xg2();
    let res = met.lookup(away_w, away_b, is_post_crawford);
    Ok(Some(MatchMwcInfo {
        met_name: met.name,
        status: format!("{:?}", res.status),
        source_note: res.source_note,
        mwc_white: res.mwc,
        mwc_black: res.mwc.map(|v| 1.0 - v),
        is_post_crawford,
    }))
}

/// Explains the strategic difference between `played_steps` and `best_steps` in Persian
/// by resolving both sequences via `validate_and_apply_step_sequence` so deduplicated
/// alternative step paths are handled identically to canonical paths.
pub fn explain_move_for_state(
    state: &MatchState,
    played_steps: &[CheckerStep],
    best_steps: &[CheckerStep],
    equity_loss: f64,
) -> Result<String, String> {
    let dice = state.dice.ok_or("No dice rolled.")?;
    let played_board =
        validate_and_apply_step_sequence(&state.board, state.turn, dice, played_steps)
            .ok_or("Played move not found in legal moves.")?;
    let best_board =
        validate_and_apply_step_sequence(&state.board, state.turn, dice, best_steps)
            .ok_or("Best move not found in legal moves.")?;

    Ok(explain_move_difference_fa(
        &played_board,
        &best_board,
        state.turn,
        equity_loss,
    ))
}

#[tauri::command]
pub fn explain_move_persian(
    app: State<AppState>,
    played_steps: Vec<CheckerStep>,
    best_steps: Vec<CheckerStep>,
    equity_loss: f64,
) -> Result<String, String> {
    let state = app.current_match.lock().map_err(|_| "Lock poisoned")?;
    explain_move_for_state(&state, &played_steps, &best_steps, equity_loss)
}

#[tauri::command]
pub async fn run_position_rollout(
    app: State<'_, AppState>,
    profile: RolloutProfile,
    job_id: Option<String>,
    min_trials: Option<usize>,
    max_trials: Option<usize>,
) -> Result<RolloutResult, String> {
    app.rollout_cancel.store(false, Ordering::SeqCst);
    let (board, turn, xgid) = {
        let state = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        (state.board.clone(), state.turn, encode_xgid(&state))
    };

    let expected_config = build_rollout_config(profile, min_trials, max_trials)?;
    let jid = job_id.unwrap_or_else(|| format!("rollout-{}-{:?}-{}-{}", xgid, profile, expected_config.min_trials, expected_config.max_trials));
    let existing_cp: Option<RolloutCheckpoint> = {
        let db = app.db.lock().map_err(|_| "DB lock poisoned")?;
        match db.load_rollout_checkpoint(&jid)? {
            Some(json) => {
                let cp: RolloutCheckpoint = serde_json::from_str(&json)
                    .map_err(|e| format!("Corrupted rollout checkpoint: {}", e))?;
                cp.validate_match(&xgid, &expected_config, HEURISTIC_POLICY_VERSION)?;
                Some(cp)
            }
            None => None,
        }
    };

    let checkpoint = existing_cp.unwrap_or_else(|| RolloutCheckpoint {
        job_id: jid.clone(),
        xgid: xgid.clone(),
        policy_version: HEURISTIC_POLICY_VERSION.to_string(),
        config: expected_config,
        completed_trials: 0,
        unfinished_games: 0,
        total_attempts: 0,
        sum_x: 0.0,
        sum_x2: 0.0,
        wins: 0,
        gammons: 0,
        backgammons: 0,
    });

    let cancel_flag = Arc::clone(&app.rollout_cancel);
    let res = tauri::async_runtime::spawn_blocking(move || {
        run_rollout_sync(checkpoint, &board, turn.opponent(), &cancel_flag)
    })
    .await
    .map_err(|e| format!("Rollout worker task failed: {}", e))?;

    if let Ok(cp_json) = serde_json::to_string(&res.checkpoint) {
        if let Ok(db) = app.db.lock() {
            let _ = db.save_rollout_checkpoint(&jid, &xgid, &cp_json);
        }
    }
    Ok(res)
}

#[tauri::command]
pub fn cancel_rollout(app: State<AppState>) -> Result<(), String> {
    app.rollout_cancel.store(true, Ordering::SeqCst);
    Ok(())
}

#[tauri::command]
pub fn reset_rollout_checkpoint(app: State<AppState>, job_id: String) -> Result<(), String> {
    if job_id.trim().is_empty() {
        return Err("A rollout job ID is required.".into());
    }
    let db = app.db.lock().map_err(|_| "DB lock poisoned")?;
    db.delete_rollout_checkpoint(&job_id)
}

fn apply_ai_move_result(
    state: &mut MatchState,
    chosen_steps: Option<Vec<CheckerStep>>,
) -> Result<(), String> {
    let steps = chosen_steps.ok_or_else(|| {
        "AI could not produce a legal move for the current position.".to_string()
    })?;
    state.apply_move(steps)
}

fn pick_move_with_engine(
    kind: EngineKind,
    gnubg: &GnuBgAdapter,
    state: &MatchState,
    lookahead_rolls: u8,
) -> Option<Vec<CheckerStep>> {
    let heuristic = HeuristicEngine::new();
    match kind {
        EngineKind::Heuristic => heuristic.pick_best_move(state),
        EngineKind::Auto | EngineKind::Gnubg => gnubg
            .pick_best_move_with_depth(state, lookahead_rolls)
            .or_else(|| heuristic.pick_best_move(state)),
    }
}

#[tauri::command]
pub fn get_active_engine_kind(app: State<AppState>) -> Result<EngineKind, String> {
    let guard = app.active_engine.lock().map_err(|_| "Engine lock poisoned")?;
    Ok(*guard)
}

fn set_active_engine_kind_state(app: &AppState, kind: EngineKind) -> Result<EngineKind, String> {
    let mut active = app.active_engine.lock().map_err(|_| "Engine lock poisoned")?;
    if *active == kind {
        return Ok(kind);
    }

    // Persist the engine choice before publishing it or invalidating the
    // current AI generation. A failed settings write leaves both untouched.
    let mut db = app.db.lock().map_err(|_| "DB lock poisoned")?;
    db.set_setting("active_engine", kind.as_setting_str())?;
    *active = kind;
    app.rollout_cancel.store(true, Ordering::SeqCst);
    app.ai_turn_generation.fetch_add(1, Ordering::SeqCst);
    app.gnubg.cancel_active();
    Ok(kind)
}

#[tauri::command]
pub fn set_active_engine_kind(app: State<AppState>, kind: EngineKind) -> Result<EngineKind, String> {
    set_active_engine_kind_state(&app, kind)
}

/// Computes the AI's chosen legal move steps for the current `NeedMove` state without applying them yet,
/// allowing the UI to animate each step smoothly before committing via `apply_move`.
#[tauri::command]
pub async fn get_ai_best_move(
    app: State<'_, AppState>,
    expected_state: MatchState,
    expected_generation: u64,
    lookahead_rolls: u8,
) -> Result<Option<Vec<CheckerStep>>, String> {
    let (state_for_ai, engine_kind) = {
        let guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        if !ai_request_is_current(
            app.ai_turn_generation.load(Ordering::SeqCst),
            expected_generation,
            &guard,
            &expected_state,
            TurnPhase::NeedMove,
        ) || guard.dice.is_none() {
            return Ok(None);
        }
        let kind = *app
            .active_engine
            .lock()
            .map_err(|_| "Engine lock poisoned")?;
        (guard.clone(), kind)
    };

    let gnubg = Arc::clone(&app.gnubg);
    let analysis_state = state_for_ai.clone();
    let steps = tauri::async_runtime::spawn_blocking(move || -> Option<Vec<CheckerStep>> {
        pick_move_with_engine(engine_kind, &gnubg, &analysis_state, lookahead_rolls)
    })
    .await
    .map_err(|e| format!("AI move calculation failed: {}", e))?;

    // A worker result is useful only while the exact position that requested it
    // remains live. Do not animate or expose a stale move after a match switch,
    // manual action, engine cancellation, or replacement AI cycle.
    let current = app.current_match.lock().map_err(|_| "Lock poisoned")?;
    if !ai_request_is_current(
        app.ai_turn_generation.load(Ordering::SeqCst),
        expected_generation,
        &current,
        &state_for_ai,
        TurnPhase::NeedMove,
    ) {
        return Ok(None);
    }
    Ok(steps)
}

/// Conservative pip-count fallback used when the AI must answer a cube offer.
/// The difference is measured from the responder's perspective: being more than
/// 28 pips behind is treated as too risky to take. This keeps White and Black symmetric.
fn should_ai_take_cube(responder: Player, pip_white: u32, pip_black: u32) -> bool {
    let (own_pips, opponent_pips) = match responder {
        Player::White => (pip_white, pip_black),
        Player::Black => (pip_black, pip_white),
    };
    own_pips as i64 - opponent_pips as i64 <= 28
}

/// Returns whether the active auto-play side can ask GNUbg for a cube decision.
fn can_auto_offer_cube(state: &MatchState) -> bool {
    state.phase == TurnPhase::NeedRollOrDouble && state.can_double()
}

/** The computer controls Black in a normal human-vs-computer game. In Auto-play,
 * both colors are computer-controlled and either side may make the cube decision.
 */
fn can_apply_hedgehog_cube_decision(
    state: &MatchState,
    vs_computer: bool,
    auto_play: bool,
) -> bool {
    (auto_play || (vs_computer && state.turn == Player::Black))
        && state.phase == TurnPhase::NeedRollOrDouble
}

/// Reads GNUbg's recommended action without confusing "No double" with "Double".
fn should_ai_offer_double(proper_cube_action: Option<&str>) -> bool {
    proper_cube_action
        .and_then(|action| action.split(',').next())
        .is_some_and(|action| action.trim().eq_ignore_ascii_case("double"))
}

/// Beaver is a legal response only when the four-times cube remains
/// within the maximum supported cube value (64). Keep advice, Auto-play,
/// and game-review branches on the same rule as MatchState::respond_double.
fn beaver_enabled_for_cube(mode: GameMode, beaver_enabled: bool, cube_value: u32) -> bool {
    mode == GameMode::MoneyGame
        && beaver_enabled
        && cube_value > 0
        && cube_value <= 16
        && cube_value.is_power_of_two()
}

fn beaver_drop_equity_in_base_cube_units(original_cube_value: u32) -> f64 {
    // A Beaver raises the original cube by 4x. Dropping awards the beaverer
    // half of that displayed cube: two original-cube units, i.e. 2 * value
    // when GNUbg equities are expressed in one-point-cube units.
    -((original_cube_value.saturating_mul(2)) as f64)
}

/// Chooses whether the original doubler should offer when the responder may
/// Beaver. The ordinary cube equities and drop value use the original-cube
/// scale; GNUbg's nested Beaver take equity is normalized to the 4x cube and
/// is multiplied by four before comparison.
fn should_ai_offer_double_with_beaver(
    no_double_equity: f64,
    double_pass_equity: f64,
    double_take_equity: f64,
    beaver_take_equity: f64,
    beaver_drop_equity: f64,
) -> Option<bool> {
    let values = [
        no_double_equity,
        double_pass_equity,
        double_take_equity,
        beaver_take_equity,
        beaver_drop_equity,
    ];
    if values.iter().any(|value| !value.is_finite()) {
        return None;
    }
    // GNUbg normalizes each cube position to its displayed cube value.
    // The nested Beaver evaluation is on a 4x cube, so scale it back to
    // the original cube's units before comparing it with the first double.
    let beaver_take_at_original_scale = beaver_take_equity * 4.0;
    if !beaver_take_at_original_scale.is_finite() {
        return None;
    }
    let beaver_response = beaver_take_at_original_scale.max(beaver_drop_equity);
    let best_double_response = double_pass_equity
        .min(double_take_equity)
        .min(beaver_response);
    // Strict comparison keeps ties conservative: do not double on equal equity.
    Some(best_double_response > no_double_equity)
}

/// Reconstructs the legal no-dice position from immediately before a pending double.
fn cube_offer_analysis_position(state: &MatchState) -> Option<MatchState> {
    if state.phase != TurnPhase::CubeOffered || state.dice.is_some() {
        return None;
    }
    let offerer = state.cube.offered_by?;
    let mut position = state.clone();
    position.phase = TurnPhase::NeedRollOrDouble;
    position.turn = offerer;
    position.cube.offered_by = None;
    Some(position)
}

/// GNUbg cube equities are from the doubler's perspective; the responder takes
/// when taking leaves the doubler with no better equity than passing.
fn should_ai_take_cube_from_equities(double_take: f64, double_pass: f64) -> Option<bool> {
    if !double_take.is_finite() || !double_pass.is_finite() {
        return None;
    }
    Some(double_take <= double_pass)
}

/// Chooses the computer's response to a pending Double. In Beaver Money Games,
/// compare Take, Pass, and Beaver from the responder's perspective using GNUbg's
/// cubeful equities; otherwise retain the ordinary two-option comparison.
fn ai_cube_response_action(
    beaver_enabled: bool,
    cube_value: u32,
    no_double_equity: f64,
    double_pass_equity: f64,
    double_take_equity: f64,
    beaver_take_equity: Option<f64>,
) -> Option<&'static str> {
    if beaver_enabled {
        let beaver_take_original_scale = beaver_take_equity? * 4.0;
        let beaver_drop_equity = beaver_drop_equity_in_base_cube_units(cube_value);
        let comparison = compare_beaver_enabled_cube_decision(
            "double_take",
            no_double_equity,
            double_pass_equity,
            double_take_equity,
            beaver_take_original_scale,
            beaver_drop_equity,
        )?;
        return match comparison.best_action.as_str() {
            "Beaver" => Some("Beaver"),
            "Take" => Some("Take"),
            "Pass" => Some("Pass"),
            _ => None,
        };
    }

    should_ai_take_cube_from_equities(double_take_equity, double_pass_equity)
        .map(|take| if take { "Take" } else { "Pass" })
}

fn should_ai_accept_resignation(
    state: &MatchState,
    offer: ResignationOffer,
    probabilities: Option<ProbabilityVector>,
) -> bool {
    let responder = offer.offered_by.opponent();
    let jacoby_single = state.mode == GameMode::MoneyGame && state.jacoby && state.cube.value == 1;
    let effective_level = if jacoby_single
        && matches!(offer.level, ResignationLevel::Gammon | ResignationLevel::Backgammon)
    {
        ResignationLevel::Single
    } else {
        offer.level
    };
    let accept_points = match effective_level {
        ResignationLevel::Single => state.cube.value,
        ResignationLevel::Gammon => state.cube.value.saturating_mul(2),
        ResignationLevel::Backgammon => state.cube.value.saturating_mul(3),
        ResignationLevel::Match => state.target_score.saturating_sub(state.score[responder.index()]),
    };
    let accept_would_win_match = effective_level == ResignationLevel::Match
        || (state.mode == GameMode::MatchPlay
            && state.score[responder.index()].saturating_add(accept_points) >= state.target_score);

    probabilities
        .and_then(|p| should_accept_xg2_resignation(
            effective_level,
            accept_would_win_match,
            // ProbabilityVector is from the offerer's point of view. p3 is
            // the responder's chance to win a gammon or backgammon.
            p.p3_lose_gammon,
        ).ok())
        .unwrap_or(effective_level != ResignationLevel::Single || accept_would_win_match)
}

#[cfg(test)]
mod jacoby_resignation_response_tests {
    use super::*;

    #[test]
    fn jacoby_centered_cube_resignation_is_treated_as_single_for_ai_response() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, true, false);
        state.jacoby = true;
        state.cube.value = 1;

        for level in [ResignationLevel::Gammon, ResignationLevel::Backgammon] {
            let offer = ResignationOffer {
                offered_by: Player::White,
                level,
                resume_phase: TurnPhase::NeedMove,
            };
            assert!(!should_ai_accept_resignation(&state, offer, None));
        }
    }

    #[test]
    fn jacoby_resignation_uses_gammon_level_after_cube_has_been_turned() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, true, false);
        state.jacoby = true;
        state.cube.value = 2;
        let offer = ResignationOffer {
            offered_by: Player::White,
            level: ResignationLevel::Gammon,
            resume_phase: TurnPhase::NeedMove,
        };
        assert!(should_ai_accept_resignation(&state, offer, None));
    }
}

/// Reconstructs the position after a Beaver has been offered, from the
/// original doubler's perspective. The beaverer owns the four-times cube;
/// the original doubler is now on roll and must choose take or drop.
fn beaver_response_analysis_position(state: &MatchState) -> Option<MatchState> {
    if state.phase != TurnPhase::BeaverOffered || state.dice.is_some() {
        return None;
    }
    let beaverer = state.cube.offered_by?;
    let mut position = state.clone();
    position.phase = TurnPhase::NeedRollOrDouble;
    position.turn = beaverer.opponent();
    position.cube.offered_by = None;
    Some(position)
}

/// Compare continuing at the Beaver value with dropping the Beaver.
/// GNUbg's no-double equity is from the original doubler's perspective.
fn should_ai_take_beaver_from_equity(take_equity: f64, drop_equity: f64) -> Option<bool> {
    if !take_equity.is_finite() || !drop_equity.is_finite() {
        return None;
    }
    Some(take_equity >= drop_equity)
}

#[tauri::command]
pub async fn check_ai_cube(app: State<'_, AppState>) -> Result<MatchSnapshot, String> {
    let expected_generation = app.ai_turn_generation.load(Ordering::SeqCst);
    let cube_state = {
        let guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        if can_auto_offer_cube(&guard) {
            Some(guard.clone())
        } else {
            return Ok(build_snapshot(&guard));
        }
    };

    let cube_state = cube_state.expect("eligible cube state was just cloned");
    let gnubg = Arc::clone(&app.gnubg);
    let analysis_state = cube_state.clone();
    let should_double = tauri::async_runtime::spawn_blocking(move || {
        let beaver_enabled = beaver_enabled_for_cube(
            analysis_state.mode,
            analysis_state.beaver,
            analysis_state.cube.value,
        );
        if beaver_enabled {
            // GNUbg's ordinary cube hint omits Beaver as a third response.
            // Fetch both evaluations in one CLI session to keep Auto-play
            // responsive while still modelling the nested four-times cube.
            let (cube_hint, beaver_take_equity) = gnubg
                .analyze_cube_hint_with_beaver(&analysis_state, 0)
                .ok()?;
            let beaver_drop_equity =
                beaver_drop_equity_in_base_cube_units(analysis_state.cube.value);
            should_ai_offer_double_with_beaver(
                cube_hint.no_double_equity,
                cube_hint.double_pass_equity,
                cube_hint.double_take_equity,
                beaver_take_equity,
                beaver_drop_equity,
            )
        } else {
            let cube_hint = gnubg.analyze_cube_hint(&analysis_state, 0).ok()?;
            Some(should_ai_offer_double(
                cube_hint.proper_cube_action.as_deref(),
            ))
        }
    })
    .await
    .ok()
    .flatten()
    .unwrap_or(false);

    if should_double {
        transition_ai_match_and_persist(
            &app, &cube_state, expected_generation, TurnPhase::NeedRollOrDouble, true,
            |next| {
                if !next.can_double() || !can_auto_offer_cube(next) {
                    return Err("Cube decision is no longer legal.".into());
                }
                next.offer_double()
            },
        )
    } else {
        let guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        Ok(build_snapshot(&guard))
    }
}

fn should_apply_hedgehog_cube_offer(
    state: &MatchState,
    should_double: bool,
    cube_disabled: bool,
) -> bool {
    should_double && !cube_disabled && state.can_double() && can_auto_offer_cube(state)
}

fn apply_hedgehog_cube_decision(
    state: &mut MatchState,
    should_double: bool,
    cube_disabled: bool,
) -> Result<(), String> {
    if !should_double || cube_disabled {
        return Ok(());
    }
    if !should_apply_hedgehog_cube_offer(state, should_double, cube_disabled) {
        return Err("Cube decision is no longer legal.".into());
    }
    state.offer_double()
}

#[cfg(test)]
mod hedgehog_cube_only_tests {
    use super::*;

    #[test]
    fn pre_roll_hedgehog_decision_can_only_offer_a_cube_not_resignation() {
        let mut no_double = MatchState::new(GameMode::MoneyGame, 0, false, false);
        no_double.phase = TurnPhase::NeedRollOrDouble;
        apply_hedgehog_cube_decision(&mut no_double, false, false).unwrap();
        assert_eq!(no_double.phase, TurnPhase::NeedRollOrDouble);
        assert!(no_double.resignation_offer.is_none());

        let mut double = MatchState::new(GameMode::MoneyGame, 0, false, false);
        double.phase = TurnPhase::NeedRollOrDouble;
        apply_hedgehog_cube_decision(&mut double, true, false).unwrap();
        assert_eq!(double.phase, TurnPhase::CubeOffered);
        assert!(double.resignation_offer.is_none());

        let mut cube_disabled = MatchState::new(GameMode::MoneyGame, 0, false, false);
        cube_disabled.phase = TurnPhase::NeedRollOrDouble;
        apply_hedgehog_cube_decision(&mut cube_disabled, true, true).unwrap();
        assert_eq!(cube_disabled.phase, TurnPhase::NeedRollOrDouble);
        assert!(cube_disabled.resignation_offer.is_none());
    }
}

/// Applies a HedgeHog pre-roll cube decision only if the exact analyzed position is still live.
/// This command intentionally does not evaluate or offer resignation.
#[tauri::command]
pub fn apply_ai_cube_decision_from_hedgehog(
    app: State<AppState>,
    expected_state: MatchState,
    expected_generation: u64,
    should_double: bool,
    cube_disabled: bool,
    auto_play: bool,
) -> Result<MatchSnapshot, String> {
    {
        let guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        let vs_computer = *app.vs_computer.lock().map_err(|_| "Mode lock poisoned")?;
        if !ai_request_is_current(
            app.ai_turn_generation.load(Ordering::SeqCst),
            expected_generation,
            &guard,
            &expected_state,
            TurnPhase::NeedRollOrDouble,
        ) || !can_apply_hedgehog_cube_decision(&guard, vs_computer, auto_play) {
            return Ok(build_snapshot(&guard));
        }
    }
    if should_double && !cube_disabled {
        transition_ai_match_and_persist(
            &app, &expected_state, expected_generation, TurnPhase::NeedRollOrDouble, true,
            |next| apply_hedgehog_cube_decision(next, should_double, cube_disabled),
        )
    } else {
        let guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        Ok(build_snapshot(&guard))
    }
}

/// Evaluates only the computer's legal pre-roll cube decision.
/// The live AI never initiates a resignation offer; it only responds to player offers.
#[tauri::command]
pub async fn check_ai_turn_decision(
    app: State<'_, AppState>,
    expected_state: MatchState,
    expected_generation: u64,
    include_cube: bool,
    auto_play: bool,
) -> Result<MatchSnapshot, String> {
    let state = {
        // Match the current-match -> vs-computer lock order used by New Match.
        let guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        if !ai_request_is_current(
            app.ai_turn_generation.load(Ordering::SeqCst),
            expected_generation,
            &guard,
            &expected_state,
            TurnPhase::NeedRollOrDouble,
        ) {
            return Ok(build_snapshot(&guard));
        }
        let vs_computer = *app.vs_computer.lock().map_err(|_| "Mode lock poisoned")?;
        let ai_controlled_turn = (vs_computer && guard.turn == Player::Black) || auto_play;
        if !ai_controlled_turn
            || guard.phase != TurnPhase::NeedRollOrDouble
            || guard.dice.is_some()
            || guard.resignation_offer.is_some()
        {
            return Ok(build_snapshot(&guard));
        }
        guard.clone()
    };

    // The AI may choose a cube action, but it never initiates a resignation offer.
    let cube_eligible = include_cube && can_auto_offer_cube(&state);
    if !cube_eligible {
        let guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        return Ok(build_snapshot(&guard));
    }
    if app.gnubg.get_path().is_none() || app.gnubg.prepare_analysis().is_err() {
        let guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        return Ok(build_snapshot(&guard));
    }

    let analysis_state = state.clone();
    let gnubg = Arc::clone(&app.gnubg);
    let analysis = tauri::async_runtime::spawn_blocking(move || {
        gnubg.analyze_ai_turn_pre_roll(&analysis_state, false, cube_eligible)
    })
    .await;

    let (_, cube_hint, beaver_take_equity) = match analysis {
        Ok(Ok(result)) => result,
        _ => (None, None, None),
    };

    let beaver_enabled = cube_eligible
        && beaver_enabled_for_cube(state.mode, state.beaver, state.cube.value);
    let should_double = if beaver_enabled {
        cube_hint
            .as_ref()
            .zip(beaver_take_equity)
            .and_then(|(hint, take_equity)| {
                let drop_equity = beaver_drop_equity_in_base_cube_units(state.cube.value);
                should_ai_offer_double_with_beaver(
                    hint.no_double_equity,
                    hint.double_pass_equity,
                    hint.double_take_equity,
                    take_equity,
                    drop_equity,
                )
            })
            .unwrap_or(false)
    } else {
        cube_hint
            .as_ref()
            .is_some_and(|hint| should_ai_offer_double(hint.proper_cube_action.as_deref()))
    };

    if should_double {
        transition_ai_match_and_persist(
            &app, &state, expected_generation, TurnPhase::NeedRollOrDouble, true,
            |next| {
                if !next.can_double() || !can_auto_offer_cube(next) {
                    return Err("Cube decision is no longer legal.".into());
                }
                next.offer_double()
            },
        )
    } else {
        let guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        Ok(build_snapshot(&guard))
    }
}

/// Starts a new frontend-driven Auto-play cycle and returns its cancellation token.
#[tauri::command]
pub fn begin_ai_turn(app: State<AppState>) -> Result<u64, String> {
    let _current = app.current_match.lock().map_err(|_| "Lock poisoned")?;
    // A replacement Auto-play effect supersedes any previous engine search.
    app.gnubg.cancel_active();
    Ok(app.ai_turn_generation.fetch_add(1, Ordering::SeqCst).wrapping_add(1))
}

/// Invalidates an in-flight AI response/turn before the UI leaves the live board.
#[tauri::command]
pub fn cancel_ai_turn(app: State<AppState>) -> Result<MatchSnapshot, String> {
    // Serialize cancellation with the final state mutation: either the AI action
    // commits first and is returned below, or cancellation wins. Returning the
    // authoritative snapshot prevents the UI from retaining pre-roll state when
    // an AI turn was interrupted after rolling but before applying its move.
    {
        let _current = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        app.ai_turn_generation.fetch_add(1, Ordering::SeqCst);
        app.gnubg.cancel_active();
    }
    persist_autosave_state(&app, false)?;
    // Read the authoritative state after persistence, not from the earlier
    // cancellation lock scope: a user action may have committed between them.
    let current = app.current_match.lock().map_err(|_| "Lock poisoned")?;
    Ok(build_snapshot(&current))
}

fn is_ai_controlled_decision(state: &MatchState, vs_computer: bool, auto_play: bool) -> bool {
    let decision_player = if state.phase == TurnPhase::ResignationOffered {
        match state.resignation_offer {
            Some(offer) if offer.offered_by == state.turn => offer.offered_by.opponent(),
            _ => return false,
        }
    } else {
        state.turn
    };
    auto_play || (vs_computer && decision_player == Player::Black)
}

#[cfg(test)]
mod ai_decision_control_tests {
    use super::*;

    #[test]
    fn resignation_decision_belongs_to_the_responder_not_the_offerer() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        state.phase = TurnPhase::ResignationOffered;
        state.turn = Player::White;
        state.resignation_offer = Some(ResignationOffer {
            offered_by: Player::White,
            level: ResignationLevel::Single,
            resume_phase: TurnPhase::NeedRollOrDouble,
        });
        assert!(is_ai_controlled_decision(&state, true, false));

        state.turn = Player::Black;
        state.resignation_offer = Some(ResignationOffer {
            offered_by: Player::Black,
            level: ResignationLevel::Single,
            resume_phase: TurnPhase::NeedRollOrDouble,
        });
        assert!(!is_ai_controlled_decision(&state, true, false));
        assert!(is_ai_controlled_decision(&state, false, true));
    }

    #[test]
    fn cube_and_checker_decisions_follow_the_active_turn_owner() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        state.phase = TurnPhase::CubeOffered;
        state.turn = Player::Black;
        assert!(is_ai_controlled_decision(&state, true, false));
        state.turn = Player::White;
        assert!(!is_ai_controlled_decision(&state, true, false));
        state.phase = TurnPhase::NeedMove;
        state.turn = Player::Black;
        assert!(is_ai_controlled_decision(&state, true, false));
    }
}

/// Executes a full AI turn for the active player (responds to cube if offered, rolls dice if needed,
/// chooses the best move via GNUbg if ready or native heuristic otherwise, and applies it).
#[tauri::command]
pub async fn play_ai_turn(
    app: State<'_, AppState>,
    expected_state: MatchState,
    expected_generation: u64,
    auto_play: bool,
) -> Result<MatchSnapshot, String> {
    let ai_turn_generation = expected_generation;
    // Auto-play uses the established one-ply default when no explicit depth is requested.
    let lookahead_rolls = 1;
    // Bind this IPC request to the exact position that caused the frontend to
    // schedule it. A valid generation alone is insufficient if an older
    // request is queued while the board changes through another command.
    // Capture one immutable decision snapshot. Every response branch below
    // must analyze and commit against this exact state; re-reading the live
    // match between branches could otherwise answer a newer offer with an old IPC.
    let decision_state = {
        let guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        let vs_computer = *app.vs_computer.lock().map_err(|_| "Mode lock poisoned")?;
        if !ai_request_is_current(
            app.ai_turn_generation.load(Ordering::SeqCst),
            expected_generation,
            &guard,
            &expected_state,
            expected_state.phase,
        ) || !is_ai_controlled_decision(&guard, vs_computer, auto_play) {
            return Ok(build_snapshot(&guard));
        }
        guard.clone()
    };
    // A resignation is a decision for the opponent, not the player who offered it.
    // Analyze from the responder's perspective and expose only that response in Play.
    let pending_resignation =
        (decision_state.phase == TurnPhase::ResignationOffered).then(|| decision_state.clone());

    if let Some(offered_state) = pending_resignation {
        let offer = offered_state.resignation_offer.ok_or("Missing resignation offer details.")?;
        let responder = offer.offered_by.opponent();
        let mut response_state = offered_state.clone();
        // Keep the offerer's original on-roll perspective (and dice, if the
        // offer was made mid-turn). The responder's gammon-win probability is
        // the offerer's cumulative lose-gammon probability p3.
        response_state.phase = offer.resume_phase;
        response_state.resignation_offer = None;

        let gnubg = Arc::clone(&app.gnubg);
        let probabilities = tauri::async_runtime::spawn_blocking(move || {
            gnubg.analyze_resignation_probabilities(&response_state, 0).ok()
        })
        .await
        .ok()
        .flatten();

        // If the engine is unavailable, do not surrender on a single-game offer
        // without evidence; XG2 accepts gammon, backgammon, and match-winning offers.
        let accept = should_ai_accept_resignation(&offered_state, offer, probabilities);

        let snapshot = transition_ai_match_and_persist(
            &app,
            &offered_state,
            ai_turn_generation,
            TurnPhase::ResignationOffered,
            accept,
            |next| next.respond_resignation(accept),
        )?;
        // A declined offer resumes the interrupted move; an accepted offer ends it.
        return Ok(snapshot);
    }

    // A Beaver is a separate cube decision by the original doubler. Analyze
    // the actual four-times cube position first. If GNUbg is unavailable,
    // retain the explicit pip-count fallback so Auto-play can still finish;
    // that fallback is heuristic, not an engine-grade cube evaluation.
    let pending_beaver_offer =
        (decision_state.phase == TurnPhase::BeaverOffered).then(|| decision_state.clone());

    if let Some(offered_state) = pending_beaver_offer {
        let analysis_state = beaver_response_analysis_position(&offered_state)
            .ok_or("Could not reconstruct the position after the Beaver offer.")?;
        let gnubg = Arc::clone(&app.gnubg);
        let hint_state = analysis_state;
        let take_equity = tauri::async_runtime::spawn_blocking(move || {
            gnubg.analyze_no_double_equity(&hint_state, CUBE_TUTOR_LOOKAHEAD_ROLLS).ok()
        })
        .await
        .ok()
        .flatten();
        // The pending Beaver cube is already 4x. GNUbg normalizes the
        // no-double equity to that displayed cube, so dropping half of it
        // is -0.5 in the same normalized units.
        let drop_equity = -0.5;
        let take = take_equity
            .and_then(|equity| should_ai_take_beaver_from_equity(equity, drop_equity))
            .unwrap_or_else(|| {
                let pip_white = offered_state.board.pip_count(Player::White);
                let pip_black = offered_state.board.pip_count(Player::Black);
                let responder = offered_state.cube.offered_by
                    .map(Player::opponent)
                    .unwrap_or(offered_state.turn);
                should_ai_take_cube(responder, pip_white, pip_black)
            });

        let snapshot = transition_ai_match_and_persist(
            &app,
            &offered_state,
            ai_turn_generation,
            TurnPhase::BeaverOffered,
            true,
            |next| next.respond_beaver(take),
        )?;
        return Ok(snapshot);
    }

    let pending_cube_offer =
        (decision_state.phase == TurnPhase::CubeOffered).then(|| decision_state.clone());

    if let Some(offered_state) = pending_cube_offer {
        let analysis_state = cube_offer_analysis_position(&offered_state)
            .ok_or("Could not reconstruct the position before the cube offer.")?;
        let offerer = offered_state.cube.offered_by.ok_or("Missing cube offerer.")?;
        let responder = offerer.opponent();
        let gnubg = Arc::clone(&app.gnubg);
        let beaver_enabled = beaver_enabled_for_cube(
            offered_state.mode,
            offered_state.beaver,
            offered_state.cube.value,
        );
        let analysis = tauri::async_runtime::spawn_blocking(move || {
            if beaver_enabled {
                let (hint, beaver_take) = gnubg.analyze_cube_hint_with_beaver(
                    &analysis_state,
                    CUBE_TUTOR_LOOKAHEAD_ROLLS,
                )?;
                Ok::<_, String>((hint, Some(beaver_take)))
            } else {
                Ok((gnubg.analyze_cube_hint(&analysis_state, CUBE_TUTOR_LOOKAHEAD_ROLLS)?, None))
            }
        })
        .await
        .ok()
        .and_then(Result::ok);

        let pip_white = offered_state.board.pip_count(Player::White);
        let pip_black = offered_state.board.pip_count(Player::Black);
        let action = analysis.as_ref()
            .and_then(|(hint, beaver_take)| ai_cube_response_action(
                beaver_enabled,
                offered_state.cube.value,
                hint.no_double_equity,
                hint.double_pass_equity,
                hint.double_take_equity,
                *beaver_take,
            ))
            .unwrap_or_else(|| {
                if should_ai_take_cube(responder, pip_white, pip_black) { "Take" } else { "Pass" }
            });
        let (take, is_beaver) = match action {
            "Beaver" => (true, true),
            "Take" => (true, false),
            _ => (false, false),
        };

        let snapshot = transition_ai_match_and_persist(
            &app,
            &offered_state,
            ai_turn_generation,
            TurnPhase::CubeOffered,
            true,
            |next| next.respond_double(take, is_beaver),
        )?;
        return Ok(snapshot);
    }

    let pre_roll_or_move_state = decision_state;
    if matches!(
        pre_roll_or_move_state.phase,
        TurnPhase::GameOver | TurnPhase::MatchOver
    ) {
        let guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        return Ok(build_snapshot(&guard));
    }
    let state_for_ai = if pre_roll_or_move_state.phase == TurnPhase::NeedRollOrDouble {
        transition_ai_match_and_persist(
            &app,
            &pre_roll_or_move_state,
            ai_turn_generation,
            TurnPhase::NeedRollOrDouble,
            true,
            |next| next.roll_dice(None).map(|_| ()),
        )?.state
    } else {
        pre_roll_or_move_state
    };
    if state_for_ai.phase != TurnPhase::NeedMove {
        let guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        return Ok(build_snapshot(&guard));
    }

    let engine_kind = *app
        .active_engine
        .lock()
        .map_err(|_| "Engine lock poisoned")?;
    let gnubg = Arc::clone(&app.gnubg);
    // Keep the exact position used by the worker so a result cannot be applied
    // to a different saved match or a newer turn that happens to be NeedMove.
    let expected_state_for_commit = state_for_ai.clone();
    let chosen_steps = tauri::async_runtime::spawn_blocking(move || -> Option<Vec<CheckerStep>> {
        pick_move_with_engine(engine_kind, &gnubg, &state_for_ai, lookahead_rolls)
    })
    .await
    .map_err(|e| format!("AI turn worker failed: {}", e))?;

    let snap = transition_ai_match_and_persist(
        &app,
        &expected_state_for_commit,
        ai_turn_generation,
        TurnPhase::NeedMove,
        true,
        |next| apply_ai_move_result(next, chosen_steps),
    )?;
    Ok(snap)
}

#[tauri::command]
pub fn check_resumable_game(app: State<AppState>) -> Result<Option<ResumePromptInfo>, String> {
    let db = app.db.lock().map_err(|_| "DB lock poisoned")?;
    if let Some(rec) = db.load_autosave()? {
        if is_unfinished_resumable(&rec.state, &rec.pending_steps) {
            return Ok(Some(ResumePromptInfo {
                mode: format!("{:?}", rec.state.mode),
                target_score: rec.state.target_score,
                score_white: rec.state.score[0],
                score_black: rec.state.score[1],
                game_number: rec.state.game_number,
                turn: rec.state.turn,
                vs_computer: rec.vs_computer,
                updated_at: rec.updated_at,
            }));
        }
    }
    Ok(None)
}

fn resumable_move_dice(state: &MatchState) -> Result<Option<DiceRoll>, String> {
    let dice = match state.phase {
        TurnPhase::NeedMove => Some(
            state.dice.ok_or_else(|| "Autosaved NeedMove state has no dice.".to_string())?,
        ),
        TurnPhase::NeedRollOrDouble => {
            if state.dice.is_some() {
                return Err("Autosaved NeedRollOrDouble state contains stale dice.".into());
            }
            None
        }
        TurnPhase::ResignationOffered => {
            let offer = state.resignation_offer
                .ok_or_else(|| "Autosaved resignation offer is missing its metadata.".to_string())?;
            if offer.offered_by != state.turn {
                return Err("Autosaved resignation offer belongs to the wrong player.".into());
            }
            match offer.resume_phase {
                TurnPhase::NeedMove => Some(
                    state.dice.ok_or_else(|| "Autosaved resignation turn has no dice.".to_string())?,
                ),
                TurnPhase::NeedRollOrDouble => {
                    if state.dice.is_some() {
                        return Err("Autosaved pre-roll resignation contains stale dice.".into());
                    }
                    None
                }
                _ => return Err("Autosaved resignation cannot resume this turn phase.".into()),
            }
        }
        _ => None,
    };

    dice.map(|roll| {
        DiceRoll::new(roll.d1, roll.d2)
            .map_err(|error| format!("Autosaved dice are invalid: {error}"))
    }).transpose()
}

/// Restore only a legal staged-move prefix. Corrupt transient UI data is
/// discarded while the underlying valid match position remains resumable.
fn sanitize_resume_pending_steps(
    state: &MatchState,
    pending_steps: &[CheckerStep],
    dice_swapped: bool,
) -> Result<(Vec<CheckerStep>, bool), String> {
    let move_dice = resumable_move_dice(state)?;
    let valid = match move_dice {
        Some(roll) => is_valid_partial_step_sequence(
            &state.board,
            state.turn,
            roll,
            pending_steps,
        ),
        None => pending_steps.is_empty(),
    };

    if valid {
        Ok((pending_steps.to_vec(), dice_swapped && move_dice.is_some()))
    } else {
        Ok((Vec::new(), false))
    }
}

#[tauri::command]
pub fn resume_previous_game(app: State<AppState>) -> Result<ResumeGamePayload, String> {
    let payload = {
        // Keep the entire restore under the same lock order as match switching.
        // This prevents a live move or AI result from landing between reading
        // the autosave and publishing its state plus transient UI fields.
        // Global lifecycle lock order: current match before pending steps.
        let mut current = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        let mut pending = app
            .pending_steps
            .lock()
            .map_err(|_| "Pending lock poisoned")?;
        let mut dice_swapped = app
            .dice_swapped
            .lock()
            .map_err(|_| "Swapped lock poisoned")?;
        let mut vs_computer = app
            .vs_computer
            .lock()
            .map_err(|_| "Mode lock poisoned")?;
        let mut db = app.db.lock().map_err(|_| "DB lock poisoned")?;
        let record = db
            .load_autosave()?
            .ok_or_else(|| "No autosaved game found to resume.".to_string())?;
        let mut restored_state = record.state.clone();
        let resume_now = crate::core::clock::now_ms();
        // Restore the saved bank, not elapsed wall time since the last
        // autosave. Re-start only the active human's clock; AI time is free.
        resume_clock_for_active_match(&mut restored_state, record.vs_computer, resume_now);
        restored_state.validate_for_play()?;
        // Older autosaves and imported positions may contain a NeedMove roll
        // with no legal checker move. Resolve that pass before restoring the UI.
        let forced_pass_resolved = restored_state.resolve_forced_pass_if_needed()?;
        let (restored_pending_steps, restored_dice_swapped) = sanitize_resume_pending_steps(
            &restored_state,
            &record.pending_steps,
            record.dice_swapped,
        )?;
        if forced_pass_resolved
            || restored_pending_steps != record.pending_steps
            || restored_dice_swapped != record.dice_swapped
        {
            // Repair malformed transient UI data durably so the same bad prefix
            // cannot reappear on the next Resume attempt.
            db.save_autosave(
                &restored_state,
                &restored_pending_steps,
                restored_dice_swapped,
                record.vs_computer,
            )?;
        }

        // All persisted data has been validated. Invalidate work tied to the
        // outgoing position before atomically restoring the match.
        app.rollout_cancel.store(true, Ordering::SeqCst);
        app.ai_turn_generation.fetch_add(1, Ordering::SeqCst);
        app.gnubg.cancel_active();
        *current = restored_state;
        *pending = restored_pending_steps.clone();
        *dice_swapped = restored_dice_swapped;
        *vs_computer = record.vs_computer;
        ResumeGamePayload {
            snapshot: build_snapshot(&current),
            pending_steps: restored_pending_steps,
            dice_swapped: restored_dice_swapped,
            vs_computer: record.vs_computer,
        }
    };

    if let Ok(mut last) = app.last_autosave_digest.lock() {
        *last = None;
    }
    Ok(payload)
}

#[tauri::command]
pub fn discard_autosave_and_start_new(app: State<AppState>) -> Result<MatchSnapshot, String> {
    let snap = {
        // Use the same lock order as New Match and saved-match switching.
        // Archive the outgoing game and install the new empty autosave before
        // publishing the new in-memory state or cancelling its active analysis.
        // Global lifecycle lock order: current match before pending steps.
        let mut current = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        let mut pending = app
            .pending_steps
            .lock()
            .map_err(|_| "Pending lock poisoned")?;
        let mut swapped = app
            .dice_swapped
            .lock()
            .map_err(|_| "Swapped lock poisoned")?;
        let mut vs_computer = app
            .vs_computer
            .lock()
            .map_err(|_| "Mode lock poisoned")?;
        let next_state = MatchState::new(GameMode::FreePlay, 0, false, false);
        let mut db = app.db.lock().map_err(|_| "DB lock poisoned")?;
        db.archive_and_save_new_match(&current, &pending, &next_state, false)?;

        // The DB transition succeeded. No analysis or partial move from the
        // outgoing match may be applied to this newly created position.
        app.rollout_cancel.store(true, Ordering::SeqCst);
        app.ai_turn_generation.fetch_add(1, Ordering::SeqCst);
        app.gnubg.cancel_active();
        *current = next_state;
        pending.clear();
        *swapped = false;
        *vs_computer = false;
        build_snapshot(&current)
    };

    if let Ok(mut last) = app.last_autosave_digest.lock() {
        *last = None;
    }
    Ok(snap)
}

fn sync_ui_autosave_state(
    app: &AppState,
    pending_steps: Vec<CheckerStep>,
    dice_swapped: bool,
    vs_computer: bool,
) -> Result<(), String> {
    // Keep the same lock order as match transitions. The computer-control
    // mode is part of the active AI decision context, not merely a UI preference.
    let current = app.current_match.lock().map_err(|_| "Lock poisoned")?;
    let mut pending = app.pending_steps.lock().map_err(|_| "Pending lock poisoned")?;
    let mut swapped = app.dice_swapped.lock().map_err(|_| "Swapped lock poisoned")?;
    let mut mode = app.vs_computer.lock().map_err(|_| "Mode lock poisoned")?;
    let mode_changed = *mode != vs_computer;

    let sanitized = sanitize_resume_pending_steps(&current, &pending_steps, dice_swapped)?;
    if sanitized != (pending_steps.clone(), dice_swapped) {
        return Err("UI supplied an invalid staged move or die orientation.".into());
    }

    // Persist before invalidating or publishing. A failed SQLite write must
    // leave the live mode and the currently running AI generation untouched.
    persist_autosave_snapshot(
        app,
        current.clone(),
        pending_steps.clone(),
        dice_swapped,
        vs_computer,
    )?;

    if mode_changed {
        app.rollout_cancel.store(true, Ordering::SeqCst);
        app.ai_turn_generation.fetch_add(1, Ordering::SeqCst);
        app.gnubg.cancel_active();
    }
    *pending = pending_steps;
    *swapped = dice_swapped;
    *mode = vs_computer;
    Ok(())
}

#[tauri::command]
pub fn sync_ui_autosave(
    app: State<AppState>,
    pending_steps: Vec<CheckerStep>,
    dice_swapped: bool,
    vs_computer: bool,
) -> Result<(), String> {
    sync_ui_autosave_state(&app, pending_steps, dice_swapped, vs_computer)
}


#[cfg(test)]
mod cube_response_match_mwc_tests {
    use super::*;

    fn probabilities() -> ProbabilityVector {
        ProbabilityVector {
            p0_win: 0.60,
            p1_win_gammon: 0.20,
            p2_win_bg: 0.05,
            p3_lose_gammon: 0.10,
            p4_lose_bg: 0.02,
        }
    }

    fn match_state(offerer: Player, crawford_used: bool) -> MatchState {
        let mut state = MatchState::new(GameMode::MatchPlay, 7, false, false);
        state.score = [6, 4]; // White is 1-away; Black is 3-away.
        state.crawford_used = crawford_used;
        state.cube.value = 2;
        state.cube.offered_by = Some(offerer);
        state.turn = offerer.opponent();
        state.phase = TurnPhase::CubeOffered;
        state
    }

    #[test]
    fn take_mwc_is_expected_met_value_of_all_six_game_outcomes() {
        let state = match_state(Player::White, false);
        let (before, after_take, after_pass, status, met) =
            cube_response_match_mwc(&state, &probabilities()).expect("pre-Crawford MET should be available");

        // Before response Black is 3-away against White 1-away (24.9%).
        assert!((before - 0.249).abs() < 0.0001);
        // cube.value=2 is the pre-double stake; Take accepts a 4-point cube.
        // From [White 1-away, Black 3-away], any Black win at 4 points wins
        // the match, while any White win loses it. Black wins with probability
        // .40 single + .15 gammon + .05 backgammon = .60, so Take MWC is 60%.
        assert!((after_take - 0.600).abs() < 0.0001);
        // Passing awards two points to White and ends the match.
        assert!((after_pass - 0.0).abs() < 0.0001);
        assert!(status.contains("Take:"));
        assert!(status.contains("Pass:"));
        assert!(met.contains("Kazaross-XG2"));
    }

    #[test]
    fn three_away_cube_response_take_mwc_is_not_the_pre_response_fifty_percent() {
        let mut state = MatchState::new(GameMode::MatchPlay, 7, false, false);
        state.score = [4, 4]; // Both players are three-away.
        state.cube.value = 1; // Centered cube before the offered double.
        state.cube.offered_by = Some(Player::White);
        state.turn = Player::Black;
        state.phase = TurnPhase::CubeOffered;

        let (before, after_take, after_pass, _, _) =
            cube_response_match_mwc(&state, &probabilities()).expect("exact MET should be available");

        assert!((before - 0.500).abs() < 0.0001);
        // Passing awards one point to White: Black becomes 3-away against
        // White 2-away, which is 40.2% in the Kazaross-XG2 table.
        assert!((after_pass - 0.402).abs() < 0.0001);
        // Take accepts a two-point cube. Its MWC is the probability-weighted
        // MET value of all six possible game outcomes, not the current 50%.
        assert!((after_take - 0.5751).abs() < 0.0001);
        assert!((after_take - before).abs() > 0.01);
    }

    #[test]
    fn three_away_cube_response_mwc_is_symmetric_for_black_offerers() {
        let mut state = MatchState::new(GameMode::MatchPlay, 7, false, false);
        state.score = [4, 4]; // Both players are three-away.
        state.cube.value = 1;
        state.cube.offered_by = Some(Player::Black);
        state.turn = Player::White;
        state.phase = TurnPhase::CubeOffered;

        let (before, after_take, after_pass, _, _) =
            cube_response_match_mwc(&state, &probabilities()).expect("exact MET should be available");

        assert!((before - 0.500).abs() < 0.0001);
        // Passing awards one point to Black; White is now 3-away against
        // Black 2-away, so the responder's MWC is 40.2%.
        assert!((after_pass - 0.402).abs() < 0.0001);
        assert!((after_take - 0.5751).abs() < 0.0001);
    }

    #[test]
    fn actual_post_crawford_position_uses_post_crawford_table_for_before_and_pass() {
        let state = match_state(Player::Black, true);
        let (before, _after_take, after_pass, status, _) =
            cube_response_match_mwc(&state, &probabilities()).expect("post-Crawford MET should be available");

        // White is 1-away and Black is 3-away. Kazaross-XG2 gives
        // the trailer 32.264%, so the leader/responder has 67.736%.
        assert!((before - 0.67736).abs() < 0.0001);
        // Passing awards two points to Black, making the match 1-away/1-away.
        assert!((after_pass - 0.500).abs() < 0.0001);
        assert!(status.contains("Exact"));
    }

    #[test]
    fn non_match_play_and_missing_cube_offer_have_no_match_mwc() {
        let mut money = MatchState::new(GameMode::MoneyGame, 0, false, false);
        money.cube.offered_by = Some(Player::White);
        assert!(cube_response_match_mwc(&money, &probabilities()).is_none());

        let mut match_without_offer = MatchState::new(GameMode::MatchPlay, 7, false, false);
        assert!(cube_response_match_mwc(&match_without_offer, &probabilities()).is_none());
    }

    #[test]
    fn response_mwc_rejects_probabilities_for_the_wrong_player_to_roll() {
        let mut state = match_state(Player::White, false);
        state.turn = Player::White;
        assert!(cube_response_match_mwc(&state, &probabilities()).is_none());
    }
}

#[cfg(test)]
mod gnubg_tutor_mode_tests {
    use super::*;

    #[test]
    fn gnubg_tutor_rejects_match_play_instead_of_using_money_equity_thresholds() {
        let error = validate_gnubg_tutor_mode(GameMode::MatchPlay)
            .expect_err("GNUbg money-game Equity must not classify Match Play errors");
        assert!(error.contains("MWC"));
        assert!(error.contains("no money-game error class"));
    }

    #[test]
    fn gnubg_tutor_allows_money_game_equity_grading() {
        assert!(validate_gnubg_tutor_mode(GameMode::MoneyGame).is_ok());
        assert!(validate_gnubg_tutor_mode(GameMode::FreePlay).is_ok());
    }
}

#[cfg(test)]
mod hedgehog_move_resolution_tests {
    use super::*;

    #[test]
    fn tutor_grades_played_move_against_best_app_legal_hedgehog_candidate() {
        let mut before = MatchState::new(GameMode::FreePlay, 0, false, false);
        before.phase = TurnPhase::NeedMove;
        before.dice = Some(DiceRoll { d1: 1, d2: 2 });
        let legal = generate_legal_moves(&before.board, before.turn, DiceRoll { d1: 1, d2: 2 });
        assert!(legal.len() >= 2, "test position must have at least two legal moves");

        let played_steps = legal[0].steps.clone();
        let candidates: Vec<HedgeHogTutorCandidate> = legal.iter().take(2).enumerate().map(|(index, candidate)| {
            let mut after = before.clone();
            after.board = candidate.resulting_board.clone();
            after.turn = after.turn.opponent();
            after.phase = TurnPhase::NeedRollOrDouble;
            after.dice = None;
            HedgeHogTutorCandidate {
                resulting_ogid: encode_ogid(&after),
                move_notation: format!("candidate-{index}"),
                equity: if index == 0 { 0.0 } else { 0.12 },
                mwc: None,
            }
        }).collect();

        let result = evaluate_hedgehog_move_decision_sync(before, played_steps, candidates)
            .expect("Tutor should grade a legal played move when HedgeHog includes it");

        assert_eq!(result.played_move, "candidate-0");
        assert_eq!(result.best_move, "candidate-1");
        assert!((result.equity_loss - 0.12).abs() < 1e-9);
        assert_eq!(result.error_class, "Blunder");
        assert!(!result.explanation_fa.trim().is_empty());
    }

    #[test]
    fn tutor_matches_equivalent_checker_orderings_by_final_board_not_notation() {
        let mut before = MatchState::new(GameMode::MatchPlay, 1, false, false);
        before.phase = TurnPhase::NeedMove;
        before.dice = Some(DiceRoll { d1: 6, d2: 2 });

        // Both legal orders move the same checker from 24 to 16:
        // 24/18 18/16 and 24/22 22/16. Their final boards must be identical.
        let engine_order = vec![
            CheckerStep { from: 24, to: 18, hit: false },
            CheckerStep { from: 18, to: 16, hit: false },
        ];
        let user_order = vec![
            CheckerStep { from: 24, to: 22, hit: false },
            CheckerStep { from: 22, to: 16, hit: false },
        ];
        let engine_board = validate_and_apply_step_sequence(
            &before.board, before.turn, before.dice.unwrap(), &engine_order,
        ).expect("first checker ordering must be legal");
        let user_board = validate_and_apply_step_sequence(
            &before.board, before.turn, before.dice.unwrap(), &user_order,
        ).expect("alternative checker ordering must be legal");
        assert_eq!(engine_board, user_board, "equivalent orders must reach the same final board");

        let mut after = before.clone();
        after.board = engine_board;
        after.turn = after.turn.opponent();
        after.phase = TurnPhase::NeedRollOrDouble;
        after.dice = None;
        let resulting_ogid = encode_ogid(&after);
        let candidates = vec![
            HedgeHogTutorCandidate {
                resulting_ogid: resulting_ogid.clone(),
                move_notation: "24/18 18/16".into(),
                equity: 0.0,
                mwc: Some(0.4989),
            },
            HedgeHogTutorCandidate {
                resulting_ogid,
                move_notation: "24/22 22/16".into(),
                equity: 0.0,
                mwc: Some(0.4989),
            },
        ];

        let result = evaluate_hedgehog_move_decision_sync(before, user_order, candidates)
            .expect("Tutor must match the user's equivalent order by resulting board");

        assert_eq!(result.score_label, "افت MWC");
        assert!((result.equity_loss).abs() < 1e-9, "equivalent notation must not create a false move loss");
    }

    #[test]
    fn tutor_does_not_guess_a_grade_when_played_move_is_absent_from_engine_candidates() {
        let mut before = MatchState::new(GameMode::FreePlay, 0, false, false);
        before.phase = TurnPhase::NeedMove;
        before.dice = Some(DiceRoll { d1: 1, d2: 2 });
        let legal = generate_legal_moves(&before.board, before.turn, DiceRoll { d1: 1, d2: 2 });
        assert!(legal.len() >= 2, "test position must have at least two distinct legal moves");
        assert_ne!(legal[0].resulting_board, legal[1].resulting_board);

        let mut engine_after = before.clone();
        engine_after.board = legal[1].resulting_board.clone();
        engine_after.turn = engine_after.turn.opponent();
        engine_after.phase = TurnPhase::NeedRollOrDouble;
        engine_after.dice = None;
        let candidates = vec![HedgeHogTutorCandidate {
            resulting_ogid: encode_ogid(&engine_after),
            move_notation: "engine-ranked-alternative-only".into(),
            equity: 0.25,
            mwc: None,
        }];

        let error = evaluate_hedgehog_move_decision_sync(
            before,
            legal[0].steps.clone(),
            candidates,
        ).expect_err("Tutor must not infer a grade for a move the engine did not evaluate");

        assert!(
            error.contains("did not return a legal evaluation for the move that was played"),
            "unexpected missing-candidate error: {error}"
        );
    }

    #[test]
    fn tutor_rejects_an_incomplete_or_illegal_played_move() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.phase = TurnPhase::NeedMove;
        state.dice = Some(DiceRoll { d1: 1, d2: 2 });

        let error = evaluate_hedgehog_move_decision_sync(state, Vec::new(), Vec::new())
            .expect_err("Tutor must reject an incomplete played move");

        assert!(
            error.contains("complete legal move") || error.contains("legal"),
            "unexpected validation error: {error}"
        );
    }

    #[test]
    fn resolves_official_hedgehog_checker_play_complete_successor() {
        let mut before = MatchState::new(GameMode::FreePlay, 0, false, false);
        before.phase = TurnPhase::NeedMove;
        before.dice = Some(DiceRoll { d1: 1, d2: 2 });
        let legal = generate_legal_moves(&before.board, before.turn, DiceRoll { d1: 1, d2: 2 });
        let candidate = &legal[0];

        let mut after = before.clone();
        after.board = candidate.resulting_board.clone();
        after.turn = after.turn.opponent();
        after.phase = TurnPhase::NeedRollOrDouble;
        after.dice = None;
        let resulting_ogid = encode_ogid(&after);
        assert_eq!(resulting_ogid.split(':').nth(5), Some("C"));

        let resolved = resolve_hedgehog_move(before.clone(), resulting_ogid)
            .expect("official HedgeHog C successor state should resolve");
        let resolved_board = validate_and_apply_step_sequence(
            &before.board,
            before.turn,
            DiceRoll { d1: 1, d2: 2 },
            &resolved,
        ).expect("official HedgeHog successor must resolve to legal steps");
        assert_eq!(resolved_board, candidate.resulting_board);
    }

    #[test]
    fn resolves_terminal_bear_off_successor() {
        let mut before = MatchState::new(GameMode::FreePlay, 0, false, false);
        before.board = Board::empty();
        before.board.off[0] = 14;
        before.board.off[1] = 14;
        before.board.points[0] = 1;
        before.board.points[23] = -1;
        before.turn = Player::White;
        before.phase = TurnPhase::NeedMove;
        before.dice = Some(DiceRoll { d1: 1, d2: 2 });

        let legal = generate_legal_moves(&before.board, Player::White, DiceRoll { d1: 1, d2: 2 });
        let candidate = legal.iter()
            .find(|candidate| candidate.resulting_board.off[0] == 15)
            .expect("one checker should be borne off");
        let mut after = before.clone();
        after.board = candidate.resulting_board.clone();
        after.phase = TurnPhase::GameOver;
        after.dice = None;
        let resulting_ogid = encode_ogid(&after);
        assert_eq!(resulting_ogid.split(':').nth(5), Some("G"));

        let resolved = resolve_hedgehog_move(before.clone(), resulting_ogid)
            .expect("terminal HedgeHog successor should resolve");
        let resolved_board = validate_and_apply_step_sequence(
            &before.board,
            before.turn,
            DiceRoll { d1: 1, d2: 2 },
            &resolved,
        ).expect("terminal successor must resolve to legal steps");
        assert_eq!(resolved_board, candidate.resulting_board);
    }

    #[test]
    fn resolves_successor_with_hedgehog_default_iw_metadata() {
        let mut before = MatchState::new(GameMode::FreePlay, 0, false, false);
        before.phase = TurnPhase::NeedMove;
        before.dice = Some(DiceRoll { d1: 1, d2: 2 });
        let legal = generate_legal_moves(&before.board, before.turn, DiceRoll { d1: 1, d2: 2 });
        let mut after = before.clone();
        after.board = legal[0].resulting_board.clone();
        after.phase = TurnPhase::OpeningRoll;
        after.dice = None;

        // This is the metadata shape returned by the real WASM worker for
        // White's move: the board is updated, but the default B:IW metadata
        // and move_id=0 are stale and must not control the app's turn.
        let mut fields: Vec<String> = encode_ogid(&after)
            .split(':')
            .map(str::to_owned)
            .collect();
        fields[4] = "B".into();
        fields[5] = "IW".into();
        fields[9] = "0".into();
        let raw_successor = fields.join(":");

        let resolved = resolve_hedgehog_move(before.clone(), raw_successor)
            .expect("stale HedgeHog IW metadata must not reject a legal successor");
        let applied = validate_and_apply_step_sequence(
            &before.board,
            before.turn,
            DiceRoll { d1: 1, d2: 2 },
            &resolved,
        ).expect("normalized successor must resolve to legal steps");
        assert_eq!(applied, legal[0].resulting_board);
    }

    #[test]
    fn resolves_real_wasm_white_successor_sample() {
        let mut before = MatchState::new(GameMode::FreePlay, 0, false, false);
        before.phase = TurnPhase::NeedMove;
        before.dice = Some(DiceRoll { d1: 3, d2: 1 });

        // Captured from the real HedgeHog WASM smoke run. The checker board
        // is the legal 3-1 successor; B:IW and move_id=0 are stale defaults.
        let raw_successor =
            "24ccccchhhjjjjj:66666888dddddoo:N0N::B:IW:0:0:0:0".to_string();
        let resolved = resolve_hedgehog_move(before.clone(), raw_successor.clone())
            .expect("real HedgeHog successor must resolve despite default metadata");
        let applied = validate_and_apply_step_sequence(
            &before.board,
            before.turn,
            DiceRoll { d1: 3, d2: 1 },
            &resolved,
        ).expect("real WASM successor must be a legal 3-1 play");
        let decoded = decode_ogid(&raw_successor).unwrap();
        assert_eq!(applied, decoded.board);
    }

    #[test]
    fn resolves_successor_when_hedgehog_color_field_is_stale() {
        let mut before = MatchState::new(GameMode::FreePlay, 0, false, false);
        before.phase = TurnPhase::NeedMove;
        before.dice = Some(DiceRoll { d1: 1, d2: 2 });
        let legal = generate_legal_moves(&before.board, before.turn, DiceRoll { d1: 1, d2: 2 });
        let mut after = before.clone();
        after.board = legal[0].resulting_board.clone();
        // HedgeHog may leave the input color unchanged in its successor.
        after.phase = TurnPhase::NeedRollOrDouble;
        after.dice = None;
        let resolved = resolve_hedgehog_move(before.clone(), encode_ogid(&after))
            .expect("the next player must be inferred from the requested mover");
        let applied = validate_and_apply_step_sequence(
            &before.board,
            before.turn,
            DiceRoll { d1: 1, d2: 2 },
            &resolved,
        ).expect("stale color metadata must not alter legal move resolution");
        assert_eq!(applied, legal[0].resulting_board);
    }

    #[test]
    fn rejects_successor_ogid_that_retains_the_previous_dice() {
        let mut before = MatchState::new(GameMode::FreePlay, 0, false, false);
        before.phase = TurnPhase::NeedMove;
        before.dice = Some(DiceRoll { d1: 1, d2: 2 });
        let legal = generate_legal_moves(&before.board, before.turn, DiceRoll { d1: 1, d2: 2 });
        let mut invalid_after = before.clone();
        invalid_after.board = legal[0].resulting_board.clone();
        invalid_after.turn = invalid_after.turn.opponent();
        invalid_after.phase = TurnPhase::NeedRollOrDouble;
        invalid_after.dice = Some(DiceRoll { d1: 1, d2: 2 });
        let error = resolve_hedgehog_move(before, encode_ogid(&invalid_after))
            .expect_err("a successor must not retain the previous roll");
        assert!(error.contains("retained a dice roll"));
    }

    #[test]
    fn tutor_accepts_candidates_with_hedgehog_default_metadata() {
        let mut before = MatchState::new(GameMode::FreePlay, 0, false, false);
        before.phase = TurnPhase::NeedMove;
        before.dice = Some(DiceRoll { d1: 1, d2: 2 });
        let legal = generate_legal_moves(&before.board, before.turn, DiceRoll { d1: 1, d2: 2 });
        let played_steps = legal[0].steps.clone();
        let mut after = before.clone();
        after.board = legal[0].resulting_board.clone();
        after.phase = TurnPhase::OpeningRoll;
        after.dice = None;
        let mut fields: Vec<String> = encode_ogid(&after)
            .split(':')
            .map(str::to_owned)
            .collect();
        fields[4] = "B".into();
        fields[5] = "IW".into();
        fields[9] = "0".into();
        let candidates = vec![HedgeHogTutorCandidate {
            resulting_ogid: fields.join(":"),
            move_notation: "engine-best".into(),
            equity: 0.5,
            mwc: None,
        }];

        let evaluation = evaluate_hedgehog_move_decision_sync(before, played_steps, candidates)
            .expect("Tutor must normalize HedgeHog's default successor metadata");
        assert_eq!(evaluation.best_move, "engine-best");
    }

    #[test]
    fn resolves_bar_entries_and_bear_off_moves() {
        let mut bar_position = MatchState::new(GameMode::FreePlay, 0, false, false);
        bar_position.phase = TurnPhase::NeedMove;
        bar_position.dice = Some(DiceRoll { d1: 1, d2: 2 });
        bar_position.board.bar[0] = 1;
        bar_position.board.points[5] -= 1;
        assert!(bar_position.board.is_valid());

        let bar_legal = generate_legal_moves(
            &bar_position.board,
            bar_position.turn,
            DiceRoll { d1: 1, d2: 2 },
        );
        assert!(bar_legal.iter().any(|m| m.steps.iter().any(|s| s.from == 25)));
        for candidate in bar_legal {
            let mut after = bar_position.clone();
            after.board = candidate.resulting_board.clone();
            after.turn = after.turn.opponent();
            after.phase = TurnPhase::NeedRollOrDouble;
            after.dice = None;
            let resolved = resolve_hedgehog_move(bar_position.clone(), encode_ogid(&after))
                .expect("bar-entry successor should resolve");
            let applied = validate_and_apply_step_sequence(
                &bar_position.board,
                bar_position.turn,
                DiceRoll { d1: 1, d2: 2 },
                &resolved,
            ).expect("resolved bar-entry move must be legal");
            assert_eq!(applied, candidate.resulting_board);
        }

        let mut bear_off_position = MatchState::new(GameMode::FreePlay, 0, false, false);
        bear_off_position.phase = TurnPhase::NeedMove;
        bear_off_position.dice = Some(DiceRoll { d1: 5, d2: 6 });
        let mut board = Board::empty();
        board.off[0] = 14;
        board.set_relative_at(Player::White, 1, 1);
        board.set_relative_at(Player::Black, 1, 2);
        board.set_relative_at(Player::Black, 6, 5);
        board.set_relative_at(Player::Black, 8, 3);
        board.set_relative_at(Player::Black, 13, 5);
        assert!(board.is_valid());
        bear_off_position.board = board;

        let bear_off_legal = generate_legal_moves(
            &bear_off_position.board,
            bear_off_position.turn,
            DiceRoll { d1: 5, d2: 6 },
        );
        assert!(bear_off_legal.iter().any(|m| m.steps.iter().any(|s| s.to == 0)));
        for candidate in bear_off_legal {
            let mut after = bear_off_position.clone();
            after.board = candidate.resulting_board.clone();
            after.turn = after.turn.opponent();
            after.phase = TurnPhase::NeedRollOrDouble;
            after.dice = None;
            let resolved = resolve_hedgehog_move(bear_off_position.clone(), encode_ogid(&after))
                .expect("bear-off successor should resolve");
            let applied = validate_and_apply_step_sequence(
                &bear_off_position.board,
                bear_off_position.turn,
                DiceRoll { d1: 5, d2: 6 },
                &resolved,
            ).expect("resolved bear-off move must be legal");
            assert_eq!(applied, candidate.resulting_board);
        }
    }

    #[test]
    fn resolves_every_legal_opening_move_for_both_players_and_all_dice_pairs() {
        for player in [Player::White, Player::Black] {
            for d1 in 1..=6 {
                for d2 in 1..=6 {
                    let mut before = MatchState::new(GameMode::FreePlay, 0, false, false);
                    before.turn = player;
                    before.phase = TurnPhase::NeedMove;
                    before.dice = Some(DiceRoll { d1, d2 });

                    let legal = generate_legal_moves(&before.board, before.turn, DiceRoll { d1, d2 });
                    assert!(!legal.is_empty(), "no legal moves for {player:?} with dice {d1}-{d2}");

                    for candidate in legal {
                        let mut after = before.clone();
                        after.board = candidate.resulting_board.clone();
                        after.turn = after.turn.opponent();
                        after.phase = TurnPhase::NeedRollOrDouble;
                        after.dice = None;
                        let resulting_ogid = encode_ogid(&after);

                        let expected_last_mover = match player {
                            Player::White => "W",
                            Player::Black => "B",
                        };
                        assert_eq!(
                            resulting_ogid.split(':').nth(4),
                            Some(expected_last_mover),
                            "OGID must encode the player who just moved"
                        );

                        let resolved = resolve_hedgehog_move(before.clone(), resulting_ogid)
                            .expect("every legal successor should map to an app-legal move");
                        let resolved_board = validate_and_apply_step_sequence(
                            &before.board,
                            before.turn,
                            DiceRoll { d1, d2 },
                            &resolved,
                        ).expect("resolved steps must remain legal");

                        assert_eq!(resolved_board, candidate.resulting_board);
                    }
                }
            }
        }
    }
}


#[cfg(test)]
mod hedgehog_tutor_match_tests {
    use super::*;

    fn match_position_and_candidates() -> (MatchState, Vec<CheckerStep>, Vec<HedgeHogTutorCandidate>) {
        let mut state = MatchState::new(GameMode::MatchPlay, 5, false, false);
        state.score = [2, 1];
        state.phase = TurnPhase::NeedRollOrDouble;
        state.roll_dice(Some(DiceRoll::new(3, 1).unwrap())).unwrap();
        let legal = generate_legal_moves(&state.board, state.turn, state.dice.unwrap());
        assert!(legal.len() > 1);

        let played_steps = legal[0].steps.clone();
        let candidates = legal.iter().enumerate().map(|(index, movement)| {
            let mut after = state.clone();
            after.board = movement.resulting_board.clone();
            after.turn = after.turn.opponent();
            after.dice = None;
            after.phase = TurnPhase::NeedRollOrDouble;
            HedgeHogTutorCandidate {
                resulting_ogid: encode_ogid(&after),
                move_notation: format!("candidate-{index}"),
                equity: 0.0,
                mwc: Some(if index == 0 { 0.61 } else { 0.70 + index as f64 / 100.0 }),
            }
        }).collect();
        (state, played_steps, candidates)
    }

    #[test]
    fn match_play_tutor_displays_mwc_and_classifies_from_normalized_emg() {
        let (state, played_steps, candidates) = match_position_and_candidates();
        let result = evaluate_hedgehog_move_decision_sync(state, played_steps, candidates)
            .expect("valid HedgeHog MWC candidates should be graded in Match Play");

        assert_eq!(result.score_label, "افت MWC");
        assert_eq!(result.error_class, "None");
        assert_eq!(result.error_loss_emg, 0.0);
        assert!((result.played_equity - 0.61).abs() < 1e-9);
        assert!(result.best_equity > result.played_equity);
        assert!((result.equity_loss - (result.best_equity - result.played_equity)).abs() < 1e-9);
        assert!(result.explanation_fa.contains("MWC"));
        assert!(result.explanation_fa.contains("نرمال‌شده"));
        assert!(result.explanation_fa.contains("EMG"));
    }

    #[test]
    fn match_play_tutor_error_labels_use_normalized_emg_not_mwc_loss() {
        let (state, played_steps, mut candidates) = match_position_and_candidates();
        for candidate in &mut candidates {
            candidate.mwc = Some(0.60);
            candidate.equity = 0.0;
        }
        let best_index = candidates.len() - 1;
        candidates[best_index].mwc = Some(0.61);
        candidates[best_index].equity = 0.09;

        let result = evaluate_hedgehog_move_decision_sync(state, played_steps, candidates)
            .expect("valid Match Play candidates should be graded in both currencies");

        assert_eq!(result.score_label, "افت MWC");
        assert_eq!(result.error_class, "Blunder");
        assert!((result.equity_loss - 0.01).abs() < 1e-9);
        assert!((result.error_loss_emg - 0.09).abs() < 1e-9);
    }

    #[test]
    fn match_play_tutor_rejects_missing_or_invalid_mwc_instead_of_falling_back_to_equity() {
        let (state, played_steps, mut candidates) = match_position_and_candidates();
        candidates[1].mwc = Some(f64::NAN);
        let error = evaluate_hedgehog_move_decision_sync(state, played_steps, candidates)
            .expect_err("one invalid MWC candidate must invalidate the Match Play grade");
        assert!(error.contains("valid 0–1 MWC value"));
    }

    #[test]
    fn tutor_rejects_invalid_candidate_board_instead_of_grading_an_incomplete_list() {
        let mut before = MatchState::new(GameMode::FreePlay, 0, false, false);
        before.phase = TurnPhase::NeedMove;
        before.dice = Some(DiceRoll { d1: 1, d2: 2 });
        let legal = generate_legal_moves(&before.board, before.turn, DiceRoll { d1: 1, d2: 2 });
        let played_steps = legal[0].steps.clone();
        let mut candidates: Vec<HedgeHogTutorCandidate> = legal.iter().take(2).enumerate().map(|(index, movement)| {
            let mut after = before.clone();
            after.board = movement.resulting_board.clone();
            after.turn = after.turn.opponent();
            after.phase = TurnPhase::NeedRollOrDouble;
            after.dice = None;
            HedgeHogTutorCandidate {
                resulting_ogid: encode_ogid(&after),
                move_notation: format!("candidate-{index}"),
                equity: index as f64,
                mwc: None,
            }
        }).collect();
        candidates[1].resulting_ogid = "not-an-ogid".into();

        let error = evaluate_hedgehog_move_decision_sync(before, played_steps, candidates)
            .expect_err("invalid engine rows must not be silently removed from the ranking");
        assert!(error.contains("invalid successor OGID"));
    }

    #[test]
    fn real_hedgehog_wasm_candidates_are_graded_by_tutor() {
        let fixture_path = match std::env::var("HEDGEHOG_SMOKE_FIXTURE") {
            Ok(path) => path,
            Err(_) => return, // Local cargo test stays offline and independent of browser artifacts.
        };
        let fixture: serde_json::Value = serde_json::from_slice(
            &std::fs::read(&fixture_path).expect("read real HedgeHog browser smoke fixture")
        ).expect("parse real HedgeHog browser smoke fixture");

        for (scenario_name, expected_best, expected_played, expected_best_mwc, expected_played_mwc, expected_loss, expected_error_class) in [
            ("opening62", Some("24/18 13/11"), Some("24/18 18/16"), Some(0.5042), Some(0.4989), Some(0.0053), "None"),
            ("opening53", Some("8/3 6/3"), Some("8/5 8/3"), Some(0.51336), Some(0.42848), Some(0.08488), "Blunder"),
        ] {
            let scenario = &fixture[scenario_name];
            let d1 = scenario["d1"].as_u64().expect("fixture die 1") as u8;
            let d2 = scenario["d2"].as_u64().expect("fixture die 2") as u8;
            let played_move = scenario["played_move"].as_str().expect("fixture played move");
            let candidates: Vec<HedgeHogTutorCandidate> = serde_json::from_value(
                scenario["candidates"].clone()
            ).expect("deserialize real HedgeHog candidates");
            assert!(!candidates.is_empty(), "{scenario_name} has no real candidates");

            let mut before = MatchState::new(GameMode::MatchPlay, 1, false, false);
            before.score = [0, 0];
            before.phase = TurnPhase::NeedRollOrDouble;
            before.roll_dice(Some(DiceRoll::new(d1, d2).expect("valid fixture dice")))
                .expect("prepare real match position");
            let played_candidate = candidates.iter()
                .find(|candidate| candidate.move_notation == played_move)
                .expect("fixture played move exists in real engine candidates");
            let played_board = decode_ogid(&played_candidate.resulting_ogid)
                .expect("decode real played successor OGID").board;
            let legal = generate_legal_moves(&before.board, before.turn, before.dice.unwrap());
            let played_steps = legal.iter()
                .find(|movement| movement.resulting_board == played_board)
                .expect("real HedgeHog played board is app-legal")
                .steps.clone();

            let result = evaluate_hedgehog_move_decision_sync(before, played_steps, candidates)
                .expect("Tutor grades real HedgeHog browser candidates");
            assert_eq!(result.score_label, "افت MWC");
            assert_eq!(result.error_class, expected_error_class);
            assert!(result.best_equity > result.played_equity);
            assert!((result.equity_loss - (result.best_equity - result.played_equity)).abs() < 1e-9);
            assert_eq!(result.best_move, expected_best.unwrap());
            assert_eq!(result.played_move, expected_played.unwrap());
            assert!((result.best_equity - expected_best_mwc.unwrap()).abs() < 0.002);
            assert!((result.played_equity - expected_played_mwc.unwrap()).abs() < 0.002);
            assert!((result.equity_loss - expected_loss.unwrap()).abs() < 0.002);
        }
    }
}


#[cfg(test)]
mod ai_cube_response_tests {
    use super::*;

    #[test]
    fn ai_roll_rejects_stale_cube_checked_position_without_mutating_current_state() {
        let mut expected = MatchState::new(GameMode::MoneyGame, 0, false, true);
        expected.phase = TurnPhase::NeedRollOrDouble;
        let mut current = expected.clone();
        assert!(ai_roll_position_matches(&current, &expected));

        current.cube.value = 2;
        assert!(!ai_roll_position_matches(&current, &expected));
        current = expected.clone();
        current.board.points[0] = 1;
        assert!(!ai_roll_position_matches(&current, &expected));
        current = expected.clone();
        current.turn_index += 1;
        assert!(!ai_roll_position_matches(&current, &expected));
        current = expected.clone();
        current.phase = TurnPhase::CubeOffered;
        assert!(!ai_roll_position_matches(&current, &expected));
    }

    #[test]
    fn async_cube_decision_rejects_changed_board_or_match_score() {
        let mut expected = MatchState::new(GameMode::MoneyGame, 0, false, true);
        expected.phase = TurnPhase::BeaverOffered;
        expected.turn = Player::White;
        expected.cube.value = 4;
        expected.cube.owner = Some(Player::Black);
        expected.cube.offered_by = Some(Player::Black);
        assert!(same_match_decision_position(
            &expected,
            &expected,
            TurnPhase::BeaverOffered
        ));

        let mut changed = expected.clone();
        changed.score[0] += 1;
        assert!(!same_match_decision_position(
            &changed,
            &expected,
            TurnPhase::BeaverOffered
        ));

        changed = expected.clone();
        changed.board.points[0] += 1;
        assert!(!same_match_decision_position(
            &changed,
            &expected,
            TurnPhase::BeaverOffered
        ));
    }

    #[test]
    fn auto_play_cube_offer_is_available_to_either_side() {
        for player in [Player::White, Player::Black] {
            let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
            state.turn = player;
            state.phase = TurnPhase::NeedRollOrDouble;
            assert!(can_auto_offer_cube(&state), "{player:?} should be eligible");
            assert!(
                can_apply_hedgehog_cube_decision(&state, false, true),
                "Auto-play should allow {player:?} to make the cube decision"
            );
        }
    }

    #[test]
    fn normal_versus_computer_cube_decision_is_limited_to_the_black_ai_turn() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.turn = Player::Black;
        assert!(can_apply_hedgehog_cube_decision(&state, true, false));
        state.turn = Player::White;
        assert!(!can_apply_hedgehog_cube_decision(&state, true, false));
        assert!(!can_apply_hedgehog_cube_decision(&state, false, false));
    }

    #[test]
    fn auto_play_can_evaluate_cube_offers_when_beaver_is_enabled() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, true);
        state.phase = TurnPhase::NeedRollOrDouble;
        assert!(can_auto_offer_cube(&state));
        state.cube.value = 64;
        assert!(!can_auto_offer_cube(&state));
    }

    #[test]
    fn ai_cube_response_can_choose_beaver_when_it_is_best() {
        assert_eq!(
            ai_cube_response_action(true, 2, 0.1, -0.3, -0.2, Some(-0.25)),
            Some("Beaver")
        );
    }

    #[test]
    fn ai_cube_response_compares_take_and_pass_when_beaver_is_not_best() {
        assert_eq!(
            ai_cube_response_action(true, 2, 0.1, -0.2, -0.3, Some(0.0)),
            Some("Take")
        );
        assert_eq!(
            ai_cube_response_action(true, 2, 0.1, -0.4, -0.2, Some(0.0)),
            Some("Pass")
        );
        assert_eq!(
            ai_cube_response_action(false, 2, 0.1, -0.2, -0.3, None),
            Some("Take")
        );
    }

    #[test]
    fn beaver_drop_equity_scales_with_the_original_cube_value() {
        assert_eq!(beaver_drop_equity_in_base_cube_units(1), -2.0);
        assert_eq!(beaver_drop_equity_in_base_cube_units(2), -4.0);
        assert_eq!(beaver_drop_equity_in_base_cube_units(16), -32.0);
    }

    #[test]
    fn two_point_cube_beaver_response_uses_the_four_point_drop_value() {
        // With a two-point original cube, dropping Beaver costs four points.
        // At the original doubler's scale the Beaver take is -3 and drop is -4;
        // the responder prefers Beaver to the ordinary -2.5 Take/Pass branches.
        assert_eq!(
            ai_cube_response_action(true, 2, -2.7, -2.5, -2.5, Some(-0.75)),
            Some("Beaver")
        );
    }

    #[test]
    fn beaver_enabled_ai_double_uses_the_worst_responder_option() {
        // Original doubler prefers no-double (+0.10) to the opponent's
        // best response after a double (-0.40 in original-cube units), so it must not double.
        assert_eq!(
            should_ai_offer_double_with_beaver(0.10, 1.0, 0.20, -0.10, -2.0),
            Some(false)
        );
        // If even the Beaver branch is favorable to the doubler, double.
        assert_eq!(
            should_ai_offer_double_with_beaver(0.10, 1.0, 0.20, 0.30, -2.0),
            Some(true)
        );
        assert_eq!(
            should_ai_offer_double_with_beaver(f64::NAN, 1.0, 0.20, 0.30, -2.0),
            None
        );
    }

    #[test]
    fn cube_hint_recommendation_only_triggers_on_an_actual_double_action() {
        assert!(should_ai_offer_double(Some("Double, take (24.2%)")));
        assert!(should_ai_offer_double(Some("double, pass")));
        assert!(!should_ai_offer_double(Some("No double, take (24.2%)")));
        assert!(!should_ai_offer_double(Some("No double")));
        assert!(!should_ai_offer_double(None));
    }

    #[test]
    fn pip_fallback_is_symmetric_for_white_and_black_responders() {
        assert!(should_ai_take_cube(Player::White, 150, 180));
        assert!(should_ai_take_cube(Player::Black, 180, 150));
        assert!(!should_ai_take_cube(Player::White, 181, 150));
        assert!(!should_ai_take_cube(Player::Black, 150, 181));
    }

    #[test]
    fn pip_fallback_accepts_when_responder_is_ahead_or_within_twenty_eight_pips() {
        assert!(should_ai_take_cube(Player::White, 140, 180));
        assert!(should_ai_take_cube(Player::Black, 150, 178));
        assert!(!should_ai_take_cube(Player::Black, 150, 179));
    }

    #[test]
    fn cubeful_equities_choose_take_from_the_responder_perspective() {
        assert_eq!(should_ai_take_cube_from_equities(-0.15, 1.0), Some(true));
        assert_eq!(should_ai_take_cube_from_equities(0.35, 0.20), Some(false));
        assert_eq!(should_ai_take_cube_from_equities(0.20, 0.20), Some(true));
        assert_eq!(should_ai_take_cube_from_equities(f64::NAN, 1.0), None);
        assert_eq!(should_ai_take_cube_from_equities(0.2, f64::INFINITY), None);
    }

    #[test]
    fn beaver_equity_compares_four_cube_continuation_with_original_cube_drop() {
        assert_eq!(should_ai_take_beaver_from_equity(-0.4, -0.5), Some(true));
        assert_eq!(should_ai_take_beaver_from_equity(-0.6, -0.5), Some(false));
        assert_eq!(should_ai_take_beaver_from_equity(-0.5, -0.5), Some(true));
        assert_eq!(should_ai_take_beaver_from_equity(f64::NAN, -0.5), None);
    }

    #[test]
    fn beaver_tutor_rejects_a_historical_cube_owned_by_the_beaverer() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, true, true);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_double().unwrap();
        let mut context = state.cube_decision_context();
        let board_before = state.board.clone();
        state.respond_double(true, true).unwrap();
        let beaverer = Player::Black;

        assert!(validate_beaver_tutor_context(
            &state,
            beaverer,
            &context,
            &board_before,
        ).is_ok());

        context.cube.owner = Some(beaverer);
        assert!(validate_beaver_tutor_context(
            &state,
            beaverer,
            &context,
            &board_before,
        ).is_err());
    }

    #[test]
    fn beaver_tutor_requires_beaver_offer_to_be_the_latest_history_action() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, true, true);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_double().unwrap();
        state.respond_double(true, true).unwrap();
        let beaverer = Player::Black;

        assert!(latest_beaver_offer_record(&state, beaverer).is_some());

        let mut trailing = state.move_history.last().unwrap().clone();
        trailing.action_type = "no_double".into();
        state.move_history.push(trailing);
        assert!(latest_beaver_offer_record(&state, beaverer).is_none());
    }

    #[test]
    fn beaver_response_reconstruction_uses_original_doubler_and_four_cube() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, true, true);
        state.turn = Player::White;
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_double().unwrap();
        state.respond_double(true, true).unwrap();

        let analysis = beaver_response_analysis_position(&state)
            .expect("pending Beaver should be reconstructed");
        assert_eq!(analysis.phase, TurnPhase::NeedRollOrDouble);
        assert_eq!(analysis.turn, Player::White);
        assert_eq!(analysis.cube.value, 4);
        assert_eq!(analysis.cube.owner, Some(Player::Black));
        assert_eq!(analysis.cube.offered_by, None);
        assert!(analysis.dice.is_none());
    }

    #[test]
    fn pending_cube_offer_is_reconstructed_as_the_original_doubler_position() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, true, true);
        state.turn = Player::Black;
        state.phase = TurnPhase::NeedRollOrDouble;
        state.score = [3, 5];
        state.cube.value = 2;
        state.cube.owner = Some(Player::Black);
        state.offer_double().unwrap();

        let analysis = cube_offer_analysis_position(&state).expect("pending offer should be analyzable");
        assert_eq!(analysis.phase, TurnPhase::NeedRollOrDouble);
        assert_eq!(analysis.turn, Player::Black);
        assert_eq!(analysis.cube.value, 2);
        assert_eq!(analysis.cube.owner, Some(Player::Black));
        assert_eq!(analysis.cube.offered_by, None);
        assert_eq!(analysis.score, [3, 5]);
        assert!(analysis.can_double());
    }

    #[test]
    fn cube_offer_analysis_rejects_non_offer_phases_and_missing_offerers() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        assert!(cube_offer_analysis_position(&state).is_none());
        state.phase = TurnPhase::CubeOffered;
        assert!(cube_offer_analysis_position(&state).is_none());
        state.cube.offered_by = Some(Player::White);
        state.dice = Some(DiceRoll::new(2, 4).unwrap());
        assert!(cube_offer_analysis_position(&state).is_none());
    }

    #[test]
    fn reconstructed_cube_offer_runs_through_real_gnubg_when_staged() {
        let Some(executable) = std::env::var_os("GNUBG_TEST_EXECUTABLE") else {
            return;
        };
        let adapter = GnuBgAdapter::new(Some(
            std::path::PathBuf::from(executable).to_string_lossy().into_owned()
        ));
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        state.turn = Player::Black;
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_double().unwrap();

        let analysis_state = cube_offer_analysis_position(&state)
            .expect("a legal pending double should reconstruct its original position");
        let hint = adapter
            .analyze_cube_hint(&analysis_state, 0)
            .expect("GNUbg should analyze the reconstructed pre-offer position");
        assert!(hint.double_take_equity.is_finite());
        assert!(hint.double_pass_equity.is_finite());

        let mut match_state = MatchState::new(GameMode::MatchPlay, 7, false, false);
        match_state.turn = Player::Black;
        match_state.score = [3, 5];
        match_state.phase = TurnPhase::NeedRollOrDouble;
        match_state.offer_double().unwrap();
        let match_position = cube_offer_analysis_position(&match_state)
            .expect("a legal match-play offer should reconstruct its original position");
        let match_hint = adapter
            .analyze_cube_hint(&match_position, 0)
            .expect("GNUbg should analyze a reconstructed match-play cube response");
        assert!(match_hint.double_take_equity.is_finite());
        assert!(match_hint.double_pass_equity.is_finite());
    }
}


#[cfg(test)]
mod transcribe_command_tests {
    use super::*;

    #[test]
    fn practice_snapshot_builds_legal_moves_without_mutating_the_source_position() {
        let mut position = MatchState::new(GameMode::FreePlay, 0, false, false);
        position.phase = TurnPhase::NeedMove;
        position.dice = Some(DiceRoll::new(6, 1).expect("valid dice"));
        let original_board = position.board.clone();
        let original_turn = position.turn;
        let original_dice = position.dice;
        let snapshot = get_practice_snapshot(position.clone()).expect("practice snapshot");
        assert_eq!(snapshot.state.board, original_board);
        assert_eq!(snapshot.state.turn, original_turn);
        assert_eq!(snapshot.state.dice, original_dice);
        assert!(!snapshot.legal_moves.is_empty());
        assert_eq!(position.board, original_board, "source board must remain unchanged");
        assert_eq!(position.dice, original_dice, "source dice must remain unchanged");

        position.dice = None;
        assert!(get_practice_snapshot(position).is_err());
    }

    #[test]
    fn transcribe_roll_and_move_operate_on_isolated_position_snapshots() {
        let mut starting = MatchState::new(GameMode::FreePlay, 0, false, false);
        starting.phase = TurnPhase::NeedRollOrDouble;
        let ogid = encode_ogid(&starting);

        let rolled = get_transcribe_snapshot(ogid.clone(), 6, 1).expect("transcribe roll should load");
        assert_eq!(rolled.state.phase, TurnPhase::NeedMove);
        assert!(rolled.state.dice.is_some());
        assert!(!rolled.legal_moves.is_empty());

        let original_snapshot = rolled.state.clone();
        let steps = rolled.legal_moves[0].steps.clone();
        let notation = steps.iter().map(|step| {
            format!(
                "{}/{}{}",
                if step.from == 25 { "bar".to_string() } else { step.from.to_string() },
                if step.to == 0 { "off".to_string() } else { step.to.to_string() },
                if step.hit { "*" } else { "" },
            )
        }).collect::<Vec<_>>().join(" ");
        let after = apply_transcribe_move(original_snapshot.clone(), steps)
            .expect("legal transcribed move should apply");
        let validated_ogid = validate_transcribe_move(ogid, 6, 1, notation)
            .expect("recorded notation should validate");
        assert_eq!(validated_ogid, after.ogid);

        assert_eq!(original_snapshot.turn, Player::White);
        assert_eq!(original_snapshot.phase, TurnPhase::NeedMove);
        assert_eq!(after.state.turn, Player::Black);
        assert_eq!(after.state.phase, TurnPhase::NeedRollOrDouble);
        assert!(after.state.dice.is_none());
        assert_eq!(starting.phase, TurnPhase::NeedRollOrDouble);
        assert!(starting.dice.is_none());
    }
}

#[cfg(test)]
mod study_position_preview_tests {
    use super::*;

    #[test]
    fn preview_study_state_resets_history_metadata_without_mutating_the_input() {
        let mut position = MatchState::new(GameMode::FreePlay, 0, false, false);
        position.phase = TurnPhase::NeedMove;
        position.dice = Some(DiceRoll { d1: 1, d2: 2 });
        position.game_number = 8;
        position.turn_index = 21;
        let original = position.clone();

        let snapshot = preview_study_state(position.clone())
            .expect("a valid detached study position should preview");
        assert_eq!(snapshot.state.game_number, 1);
        assert_eq!(snapshot.state.turn_index, 0);
        assert_eq!(snapshot.state.phase, TurnPhase::NeedMove);
        assert!(!snapshot.legal_moves.is_empty());
        assert_eq!(position.turn_index, original.turn_index, "preview must not mutate turn history metadata");
        assert_eq!(position.board.points, original.board.points, "preview must not mutate checker placement");
        assert_eq!(position.dice.map(|roll| (roll.d1, roll.d2)), original.dice.map(|roll| (roll.d1, roll.d2)));
    }

    #[test]
    fn preview_study_state_clears_dice_for_a_pre_roll_position() {
        let mut position = MatchState::new(GameMode::FreePlay, 0, false, false);
        position.phase = TurnPhase::NeedRollOrDouble;
        position.dice = Some(DiceRoll { d1: 3, d2: 5 });

        let snapshot = preview_study_state(position)
            .expect("a valid pre-roll study position should preview");
        assert_eq!(snapshot.state.dice, None);
        assert!(snapshot.legal_moves.is_empty());
    }

    #[test]
    fn preview_study_state_rejects_invalid_checker_totals_and_dice() {
        let mut invalid_board = MatchState::new(GameMode::FreePlay, 0, false, false);
        invalid_board.phase = TurnPhase::NeedRollOrDouble;
        invalid_board.board.points[0] -= 1;
        let board_error = preview_study_state(invalid_board)
            .expect_err("every player must retain exactly fifteen checkers");
        assert!(board_error.contains("۱۵ مهره"));

        let mut invalid_dice = MatchState::new(GameMode::FreePlay, 0, false, false);
        invalid_dice.phase = TurnPhase::NeedMove;
        invalid_dice.dice = Some(DiceRoll { d1: 0, d2: 2 });
        let dice_error = preview_study_state(invalid_dice)
            .expect_err("dice outside 1..=6 must be rejected");
        assert!(dice_error.contains("بین ۱ تا ۶"));
    }
}

#[cfg(test)]
mod hedgehog_tutor_match_play_tests {
    use super::*;
    use crate::analysis::ErrorClass;
    use crate::core::{DiceRoll, GameMode, TurnPhase};

    fn candidate_for(
        position: &MatchState,
        move_sequence: &MoveSequence,
        equity: f64,
        mwc: f64,
        label: &str,
    ) -> HedgeHogTutorCandidate {
        let mut after = position.clone();
        after.board = move_sequence.resulting_board.clone();
        after.turn = position.turn.opponent();
        after.dice = None;
        after.phase = TurnPhase::NeedRollOrDouble;
        HedgeHogTutorCandidate {
            resulting_ogid: encode_ogid(&after),
            move_notation: label.to_string(),
            equity,
            mwc: Some(mwc),
        }
    }

    #[test]
    fn match_play_displays_mwc_but_classifies_tutor_errors_from_normalized_emg() {
        let mut position = MatchState::new(GameMode::MatchPlay, 5, false, false);
        position.phase = TurnPhase::NeedMove;
        let dice = DiceRoll { d1: 6, d2: 1 };
        position.dice = Some(dice);

        let legal = generate_legal_moves(&position.board, position.turn, dice);
        let best_move = legal.first().expect("standard position has a legal move");
        let played_move = legal.iter()
            .find(|candidate| candidate.resulting_board != best_move.resulting_board)
            .expect("standard position has a distinct alternative");

        let candidates = vec![
            candidate_for(&position, best_move, 0.0, 0.55, "best"),
            candidate_for(&position, played_move, -0.06, 0.54, "played"),
        ];
        let evaluation = evaluate_hedgehog_move_decision_sync(
            position,
            played_move.steps.clone(),
            candidates,
        ).expect("legal Match Play candidates should be graded");

        assert_eq!(evaluation.score_label, "افت MWC");
        assert_eq!(evaluation.error_class, "Mistake");
        assert!((evaluation.equity_loss - 0.01).abs() < 1e-9);
        assert!((evaluation.error_loss_emg - 0.06).abs() < 1e-9);
        assert!(evaluation.best_steps.is_some());
    }

    #[test]
    fn tutor_error_thresholds_match_hedgehog_hold_from_settings() {
        let thresholds = tutor_error_thresholds();
        assert_eq!(classify_error(0.049, thresholds), ErrorClass::Inaccuracy);
        assert_eq!(classify_error(0.050, thresholds), ErrorClass::Mistake);
        assert_eq!(classify_error(0.080, thresholds), ErrorClass::Blunder);
    }
}

#[cfg(test)]
mod hedgehog_cube_offer_guard_tests {
    use super::*;

    #[test]
    fn hedge_cube_offer_requires_engine_recommendation_and_legal_cube() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.turn = Player::Black;

        assert!(should_apply_hedgehog_cube_offer(&state, true, false));
        assert!(!should_apply_hedgehog_cube_offer(&state, false, false));
        assert!(!should_apply_hedgehog_cube_offer(&state, true, true));

        state.is_crawford = true;
        assert!(!should_apply_hedgehog_cube_offer(&state, true, false));
    }
}

#[cfg(test)]
mod resignation_response_command_tests {
    use super::*;

    fn offer(level: ResignationLevel) -> ResignationOffer {
        ResignationOffer {
            offered_by: Player::White,
            level,
            resume_phase: TurnPhase::NeedRollOrDouble,
        }
    }

    fn probabilities(offerer_lose_gammon: f64) -> ProbabilityVector {
        ProbabilityVector {
            p0_win: 0.9,
            p1_win_gammon: 0.8,
            p2_win_bg: 0.2,
            p3_lose_gammon: offerer_lose_gammon,
            p4_lose_bg: offerer_lose_gammon.min(0.0005),
        }
    }

    #[test]
    fn single_resignation_uses_the_responder_gammon_probability_not_the_offerer_win_probability() {
        let state = MatchState::new(GameMode::FreePlay, 0, false, false);
        assert!(should_ai_accept_resignation(
            &state,
            offer(ResignationLevel::Single),
            Some(probabilities(0.0009)),
        ));
        assert!(!should_ai_accept_resignation(
            &state,
            offer(ResignationLevel::Single),
            Some(probabilities(0.001)),
        ));
    }

    #[test]
    fn unavailable_engine_declines_single_but_accepts_gammon_and_whole_match_offers() {
        let state = MatchState::new(GameMode::FreePlay, 0, false, false);
        assert!(!should_ai_accept_resignation(&state, offer(ResignationLevel::Single), None));
        assert!(should_ai_accept_resignation(&state, offer(ResignationLevel::Gammon), None));
        assert!(should_ai_accept_resignation(&state, offer(ResignationLevel::Match), None));
    }

    #[test]
    fn accepting_a_single_resignation_that_wins_the_match_overrides_gammon_chance() {
        let mut state = MatchState::new(GameMode::MatchPlay, 5, false, false);
        state.score = [0, 4];
        assert!(should_ai_accept_resignation(
            &state,
            offer(ResignationLevel::Single),
            Some(probabilities(0.1)),
        ));
    }
}


#[cfg(test)]
mod resignation_autosave_tests {
    use super::*;

    fn test_app_state() -> AppState {
        AppState {
            current_match: Mutex::new(MatchState::new(GameMode::MoneyGame, 0, false, false)),
            db: Mutex::new(Database::open_in_memory().expect("in-memory DB")),
            gnubg: Arc::new(GnuBgAdapter::new(None)),
            active_engine: Mutex::new(EngineKind::Auto),
            rollout_cancel: Arc::new(AtomicBool::new(false)),
            ai_turn_generation: Arc::new(std::sync::atomic::AtomicU64::new(0)),
            pending_steps: Mutex::new(vec![CheckerStep { from: 24, to: 23, hit: false }]),
            dice_swapped: Mutex::new(true),
            vs_computer: Mutex::new(false),
            last_autosave_digest: Mutex::new(None),
        }
    }

    #[test]
    fn failed_transition_closure_does_not_publish_or_clear_transient_state() {
        let app = test_app_state();
        let original = app.current_match.lock().unwrap().clone();
        let original_pending = app.pending_steps.lock().unwrap().clone();
        let original_swapped = *app.dice_swapped.lock().unwrap();

        let error = transition_match_and_persist(&app, true, |_next| {
            Err("injected transition failure".to_string())
        }).expect_err("failed transition must be returned");

        assert_eq!(error, "injected transition failure");
        assert_eq!(serde_json::to_string(&*app.current_match.lock().unwrap()).unwrap(), serde_json::to_string(&original).unwrap());
        assert_eq!(*app.pending_steps.lock().unwrap(), original_pending);
        assert_eq!(*app.dice_swapped.lock().unwrap(), original_swapped);
        assert!(app.db.lock().unwrap().load_autosave().unwrap().is_none());
    }

    #[test]
    fn failed_reset_autosave_preserves_staged_steps_and_die_orientation() {
        let app = test_app_state();
        let original_pending = vec![CheckerStep { from: 24, to: 23, hit: false }];
        *app.pending_steps.lock().unwrap() = original_pending.clone();
        *app.dice_swapped.lock().unwrap() = true;
        app.db.lock().unwrap().set_query_only_for_tests(true).unwrap();

        assert!(persist_autosave_state(&app, true).is_err());
        assert_eq!(*app.pending_steps.lock().unwrap(), original_pending);
        assert!(*app.dice_swapped.lock().unwrap());
        assert!(app.db.lock().unwrap().load_autosave().unwrap().is_none());
    }

    #[test]
    fn failed_autosave_does_not_publish_ai_transition_or_clear_transient_state() {
        let app = test_app_state();
        {
            let mut state = app.current_match.lock().unwrap();
            state.phase = TurnPhase::NeedRollOrDouble;
            state.dice = None;
        }
        let original = app.current_match.lock().unwrap().clone();
        let original_pending = app.pending_steps.lock().unwrap().clone();
        let original_swapped = *app.dice_swapped.lock().unwrap();
        app.db.lock().unwrap().set_query_only_for_tests(true).unwrap();

        let error = transition_match_and_persist(&app, true, |next| {
            next.roll_dice(None).map(|_| ())
        }).expect_err("read-only SQLite must reject autosave");

        assert!(error.to_lowercase().contains("readonly") || error.to_lowercase().contains("read-only"));
        assert_eq!(serde_json::to_string(&*app.current_match.lock().unwrap()).unwrap(), serde_json::to_string(&original).unwrap());
        assert_eq!(*app.pending_steps.lock().unwrap(), original_pending);
        assert_eq!(*app.dice_swapped.lock().unwrap(), original_swapped);
        assert!(app.db.lock().unwrap().load_autosave().unwrap().is_none());
    }

    #[test]
    fn changing_computer_control_invalidates_the_active_ai_generation_after_persist() {
        let app = test_app_state();
        app.ai_turn_generation.store(7, Ordering::SeqCst);

        sync_ui_autosave_state(&app, vec![], false, true).unwrap();

        assert_eq!(app.ai_turn_generation.load(Ordering::SeqCst), 8);
        assert!(app.rollout_cancel.load(Ordering::SeqCst));
        assert!(*app.vs_computer.lock().unwrap());
        assert_eq!(app.db.lock().unwrap().load_autosave().unwrap().unwrap().vs_computer, true);
    }

    #[test]
    fn failed_computer_control_autosave_keeps_ai_generation_and_mode_unchanged() {
        let app = test_app_state();
        app.ai_turn_generation.store(7, Ordering::SeqCst);
        app.db.lock().unwrap().set_query_only_for_tests(true).unwrap();

        assert!(sync_ui_autosave_state(&app, vec![], false, true).is_err());

        assert_eq!(app.ai_turn_generation.load(Ordering::SeqCst), 7);
        assert!(!app.rollout_cancel.load(Ordering::SeqCst));
        assert!(!*app.vs_computer.lock().unwrap());
    }

    #[test]
    fn changing_active_engine_invalidates_the_ai_generation_and_persists_first() {
        let app = test_app_state();
        app.ai_turn_generation.store(11, Ordering::SeqCst);

        assert_eq!(set_active_engine_kind_state(&app, EngineKind::Gnubg).unwrap(), EngineKind::Gnubg);

        assert_eq!(app.ai_turn_generation.load(Ordering::SeqCst), 12);
        assert!(app.rollout_cancel.load(Ordering::SeqCst));
        assert_eq!(*app.active_engine.lock().unwrap(), EngineKind::Gnubg);
        assert_eq!(
            app.db.lock().unwrap().get_setting("active_engine").unwrap().as_deref(),
            Some("gnubg")
        );
    }

    #[test]
    fn selecting_the_same_engine_does_not_cancel_a_valid_ai_generation() {
        let app = test_app_state();
        app.ai_turn_generation.store(11, Ordering::SeqCst);

        set_active_engine_kind_state(&app, EngineKind::Auto).unwrap();

        assert_eq!(app.ai_turn_generation.load(Ordering::SeqCst), 11);
        assert!(!app.rollout_cancel.load(Ordering::SeqCst));
    }

    #[test]
    fn failed_engine_setting_write_keeps_engine_and_ai_generation_unchanged() {
        let app = test_app_state();
        app.ai_turn_generation.store(11, Ordering::SeqCst);
        app.db.lock().unwrap().set_query_only_for_tests(true).unwrap();

        assert!(set_active_engine_kind_state(&app, EngineKind::Gnubg).is_err());

        assert_eq!(app.ai_turn_generation.load(Ordering::SeqCst), 11);
        assert!(!app.rollout_cancel.load(Ordering::SeqCst));
        assert_eq!(*app.active_engine.lock().unwrap(), EngineKind::Auto);
    }

    #[test]
    fn failed_ui_autosave_does_not_publish_transient_state() {
        let app = test_app_state();
        {
            let mut state = app.current_match.lock().unwrap();
            state.phase = TurnPhase::NeedMove;
            state.dice = Some(DiceRoll::new(6, 1).unwrap());
        }
        let pending = {
            let state = app.current_match.lock().unwrap();
            generate_legal_moves(&state.board, state.turn, state.dice.unwrap())[0].steps
                .first().copied().into_iter().collect::<Vec<_>>()
        };
        *app.pending_steps.lock().unwrap() = pending.clone();
        *app.dice_swapped.lock().unwrap() = false;
        *app.vs_computer.lock().unwrap() = false;
        app.db.lock().unwrap().set_query_only_for_tests(true).unwrap();

        let error = sync_ui_autosave_state(&app, pending.clone(), true, true)
            .expect_err("read-only SQLite must reject the UI autosave");

        assert!(error.to_lowercase().contains("readonly") || error.to_lowercase().contains("read-only"));
        assert_eq!(*app.pending_steps.lock().unwrap(), pending);
        assert!(!*app.dice_swapped.lock().unwrap());
        assert!(!*app.vs_computer.lock().unwrap());
        assert!(app.db.lock().unwrap().load_autosave().unwrap().is_none());
    }

    #[test]
    fn declining_resignation_preserves_partial_move_and_dice_orientation() {
        let app = test_app_state();
        {
            let mut state = app.current_match.lock().unwrap();
            state.phase = TurnPhase::NeedMove;
            state.dice = Some(DiceRoll::new(3, 5).unwrap());
            state.offer_resignation(ResignationLevel::Single).unwrap();
        }
        // Offering must persist, not clear, the interrupted checker sequence.
        persist_autosave_state(&app, false).expect("persist pending resignation");
        let offered = app.db.lock().unwrap().load_autosave().unwrap().unwrap();
        assert_eq!(offered.state.phase, TurnPhase::ResignationOffered);
        assert_eq!(offered.pending_steps, vec![CheckerStep { from: 24, to: 23, hit: false }]);
        assert!(offered.dice_swapped);

        {
            let mut state = app.current_match.lock().unwrap();
            state.respond_resignation(false).unwrap();
        }
        persist_autosave_state(&app, false).expect("persist declined offer");
        let saved = app.db.lock().unwrap().load_autosave().unwrap().unwrap();
        assert_eq!(saved.state.phase, TurnPhase::NeedMove);
        assert_eq!(saved.state.dice, Some(DiceRoll::new(3, 5).unwrap()));
        assert_eq!(saved.pending_steps, vec![CheckerStep { from: 24, to: 23, hit: false }]);
        assert!(saved.dice_swapped);
    }

    #[test]
    fn accepting_resignation_clears_partial_move_and_dice_orientation() {
        let app = test_app_state();
        {
            let mut state = app.current_match.lock().unwrap();
            state.phase = TurnPhase::NeedMove;
            state.dice = Some(DiceRoll::new(3, 5).unwrap());
            state.offer_resignation(ResignationLevel::Single).unwrap();
        }
        persist_autosave_state(&app, false).expect("persist pending resignation");
        {
            let mut state = app.current_match.lock().unwrap();
            state.respond_resignation(true).unwrap();
        }
        persist_autosave_state(&app, true).expect("persist accepted offer");
        let saved = app.db.lock().unwrap().load_autosave().unwrap().unwrap();
        assert_eq!(saved.state.phase, TurnPhase::GameOver);
        assert!(saved.pending_steps.is_empty());
        assert!(!saved.dice_swapped);
    }

    #[test]
    fn autosave_never_mixes_a_match_turn_with_another_turns_pending_steps() {
        let app = Arc::new(test_app_state());
        {
            let mut current = app.current_match.lock().unwrap();
            current.turn_index = 23;
        }

        let writer_app = Arc::clone(&app);
        let writer = std::thread::spawn(move || {
            for turn_index in 1..=600u32 {
                let mut current = writer_app.current_match.lock().unwrap();
                let mut pending = writer_app.pending_steps.lock().unwrap();
                current.turn_index = turn_index;
                let from = (turn_index % 24 + 1) as u8;
                *pending = vec![CheckerStep {
                    from,
                    to: from.saturating_sub(1),
                    hit: false,
                }];
            }
        });

        for _ in 0..600 {
            persist_autosave_state(&app, false).expect("persist coherent snapshot");
            let saved = app.db.lock().unwrap().load_autosave().unwrap().unwrap();
            let expected_from = (saved.state.turn_index % 24 + 1) as u8;
            assert_eq!(
                saved.pending_steps.first().map(|step| step.from),
                Some(expected_from),
                "autosave mixed turn {} with stale pending steps",
                saved.state.turn_index
            );
        }

        writer.join().expect("concurrent state writer");
        persist_autosave_state(&app, false).expect("persist final coherent snapshot");
        let saved = app.db.lock().unwrap().load_autosave().unwrap().unwrap();
        assert_eq!(
            saved.pending_steps.first().map(|step| step.from),
            Some((saved.state.turn_index % 24 + 1) as u8)
        );
    }
}


#[cfg(test)]
mod resume_pending_move_tests {
    use super::*;

    fn staged_move() -> (MatchState, Vec<CheckerStep>) {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.phase = TurnPhase::NeedMove;
        state.dice = Some(DiceRoll::new(6, 1).unwrap());
        let first = generate_legal_moves(&state.board, state.turn, state.dice.unwrap())[0].steps[0];
        (state, vec![first])
    }

    #[test]
    fn resume_preserves_a_valid_partial_move_and_die_orientation() {
        let (state, pending) = staged_move();
        let (restored, swapped) =
            sanitize_resume_pending_steps(&state, &pending, true).unwrap();

        assert_eq!(restored, pending);
        assert!(swapped);
    }

    #[test]
    fn resume_round_trips_a_valid_staged_move_and_die_orientation_through_sqlite() {
        let (state, pending) = staged_move();
        let mut db = Database::open_in_memory().unwrap();
        db.save_autosave(&state, &pending, true, false).unwrap();

        let record = db.load_autosave().unwrap().expect("staged autosave");
        let (restored, swapped) =
            sanitize_resume_pending_steps(&record.state, &record.pending_steps, record.dice_swapped)
                .unwrap();

        assert_eq!(restored, pending);
        assert!(swapped);
        assert!(!record.vs_computer);
    }

    #[test]
    fn resume_discards_an_invalid_partial_move_and_resets_die_orientation() {
        let (state, _) = staged_move();
        let invalid = vec![CheckerStep { from: 24, to: 1, hit: false }];

        let (restored, swapped) =
            sanitize_resume_pending_steps(&state, &invalid, true).unwrap();

        assert!(restored.is_empty());
        assert!(!swapped);
    }

    #[test]
    fn resume_preserves_a_valid_partial_move_during_a_pending_resignation() {
        let (mut state, pending) = staged_move();
        state.offer_resignation(ResignationLevel::Single).unwrap();

        let (restored, swapped) =
            sanitize_resume_pending_steps(&state, &pending, true).unwrap();

        assert_eq!(restored, pending);
        assert!(swapped);
    }

    #[test]
    fn resume_rejects_a_need_move_state_without_valid_dice() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.phase = TurnPhase::NeedMove;

        assert!(sanitize_resume_pending_steps(&state, &[], false).is_err());
    }

    #[test]
    fn resume_rejects_stale_dice_in_a_pre_roll_state() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.dice = Some(DiceRoll::new(2, 5).unwrap());

        assert!(sanitize_resume_pending_steps(&state, &[], false).is_err());
    }
}


#[cfg(test)]
mod ai_move_result_tests {
    use super::*;

    #[test]
    fn missing_ai_move_is_an_error_and_preserves_the_live_position() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.phase = TurnPhase::NeedMove;
        state.dice = Some(DiceRoll::new(6, 1).unwrap());
        let before = serde_json::to_value(&state).unwrap();

        let result = apply_ai_move_result(&mut state, None);

        assert!(result.is_err());
        assert_eq!(serde_json::to_value(&state).unwrap(), before);
    }

    #[test]
    fn selected_ai_move_is_validated_and_committed() {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.phase = TurnPhase::NeedMove;
        state.dice = Some(DiceRoll::new(6, 1).unwrap());
        let steps = generate_legal_moves(&state.board, state.turn, state.dice.unwrap())[0]
            .steps
            .clone();

        apply_ai_move_result(&mut state, Some(steps)).unwrap();

        assert_eq!(state.phase, TurnPhase::NeedRollOrDouble);
        assert!(state.dice.is_none());
        assert_eq!(state.turn, Player::Black);
        assert_eq!(state.move_history.last().unwrap().action_type, "move");
    }
}


#[cfg(test)]
mod post_crawford_boundary_tests {
    use super::*;

    fn boundary_state(phase: TurnPhase, is_crawford: bool, crawford_used: bool) -> MatchState {
        let mut state = MatchState::new(GameMode::MatchPlay, 7, false, false);
        state.score = [6, 4]; // White is one-away; Black is three-away.
        state.phase = phase;
        state.is_crawford = is_crawford;
        state.crawford_used = crawford_used;
        state
    }

    #[test]
    fn pre_crawford_game_over_boundary_is_not_misclassified_as_post_crawford() {
        let state = boundary_state(TurnPhase::GameOver, false, false);
        assert!(!is_post_crawford_match_score(&state, 1, 3));
    }

    #[test]
    fn active_crawford_game_is_not_post_crawford() {
        let state = boundary_state(TurnPhase::NeedRollOrDouble, true, false);
        assert!(!is_post_crawford_match_score(&state, 1, 3));
    }

    #[test]
    fn completed_crawford_game_uses_post_crawford_before_next_game_starts() {
        let state = boundary_state(TurnPhase::GameOver, true, false);
        assert!(is_post_crawford_match_score(&state, 1, 3));
    }

    #[test]
    fn active_post_crawford_game_uses_post_crawford_table() {
        let state = boundary_state(TurnPhase::NeedRollOrDouble, false, true);
        assert!(is_post_crawford_match_score(&state, 1, 3));
    }

    #[test]
    fn post_crawford_flag_does_not_change_non_one_away_scores() {
        let state = boundary_state(TurnPhase::NeedRollOrDouble, false, true);
        assert!(!is_post_crawford_match_score(&state, 2, 3));
    }
}


#[cfg(test)]
mod autoplay_commit_cancel_race_tests {
    use super::*;
    use std::sync::Barrier;
    use std::thread;

    fn live_need_roll_state() -> MatchState {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.turn = Player::White;
        state.turn_index = 9;
        state
    }

    #[test]
    fn stopped_autoplay_and_ai_commit_are_serialized_by_the_match_lock() {
        // This mirrors the production lock discipline: cancel_ai_turn and
        // transition_ai_match_and_persist both lock current_match before
        // checking/incrementing the generation token.
        for _ in 0..64 {
            let state = Arc::new(Mutex::new(live_need_roll_state()));
            let generation = Arc::new(AtomicU64::new(41));
            let barrier = Arc::new(Barrier::new(3));
            let expected = state.lock().unwrap().clone();

            let commit_state = Arc::clone(&state);
            let commit_generation = Arc::clone(&generation);
            let commit_barrier = Arc::clone(&barrier);
            let commit = thread::spawn(move || {
                commit_barrier.wait();
                let mut current = commit_state.lock().unwrap();
                if ai_request_is_current(
                    commit_generation.load(Ordering::SeqCst),
                    41,
                    &current,
                    &expected,
                    TurnPhase::NeedRollOrDouble,
                ) {
                    current.turn_index += 1;
                    true
                } else {
                    false
                }
            });

            let cancel_state = Arc::clone(&state);
            let cancel_generation = Arc::clone(&generation);
            let cancel_barrier = Arc::clone(&barrier);
            let cancel = thread::spawn(move || {
                cancel_barrier.wait();
                let _current = cancel_state.lock().unwrap();
                cancel_generation.fetch_add(1, Ordering::SeqCst);
            });

            barrier.wait();
            let committed = commit.join().unwrap();
            cancel.join().unwrap();
            let current = state.lock().unwrap();
            assert_eq!(generation.load(Ordering::SeqCst), 42);
            assert_eq!(current.turn_index, if committed { 10 } else { 9 });
        }
    }

    #[test]
    fn cancellation_token_rejects_an_ai_result_even_when_the_board_is_unchanged() {
        let state = live_need_roll_state();
        assert!(ai_request_is_current(7, 7, &state, &state, TurnPhase::NeedRollOrDouble));
        assert!(!ai_request_is_current(8, 7, &state, &state, TurnPhase::NeedRollOrDouble));
    }

    #[test]
    fn manual_state_change_rejects_an_ai_result_even_with_the_same_generation() {
        let expected = live_need_roll_state();
        let mut changed = expected.clone();
        changed.turn_index += 1;
        assert!(!ai_request_is_current(7, 7, &changed, &expected, TurnPhase::NeedRollOrDouble));
    }

    #[test]
    fn starting_the_next_game_invalidates_every_worker_from_the_completed_game() {
        let mut completed = MatchState::new(GameMode::MatchPlay, 5, false, false);
        completed.phase = TurnPhase::GameOver;
        completed.score = [1, 0];
        let old_token = 12;
        let generation = AtomicU64::new(old_token);

        completed.start_next_game().unwrap();
        generation.fetch_add(1, Ordering::SeqCst);

        assert!(!ai_request_is_current(
            generation.load(Ordering::SeqCst),
            old_token,
            &completed,
            &completed,
            TurnPhase::GameOver,
        ));
        assert_eq!(completed.phase, TurnPhase::OpeningRoll);
    }
}


#[cfg(test)]
mod beaver_cube_limit_tests {
    use super::*;

    #[test]
    fn beaver_is_enabled_only_for_money_game_cube_values_up_to_sixteen() {
        for value in [1, 2, 4, 8, 16] {
            assert!(beaver_enabled_for_cube(GameMode::MoneyGame, true, value), "value={value}");
        }
        for value in [0, 3, 12, 32, 64, 128] {
            assert!(!beaver_enabled_for_cube(GameMode::MoneyGame, true, value), "value={value}");
        }
        assert!(!beaver_enabled_for_cube(GameMode::MoneyGame, false, 1));
        assert!(!beaver_enabled_for_cube(GameMode::MatchPlay, true, 1));
        assert!(!beaver_enabled_for_cube(GameMode::FreePlay, true, 1));
    }

    #[test]
    fn beaver_tutor_rejects_a_historical_cube_context_above_sixteen() {
        let mut offered = MatchState::new(GameMode::MoneyGame, 0, false, true);
        offered.phase = TurnPhase::BeaverOffered;
        offered.turn = Player::White;
        offered.cube.value = 128;
        offered.cube.owner = Some(Player::Black);
        offered.cube.offered_by = Some(Player::Black);

        let mut context = offered.cube_decision_context();
        context.cube.value = 32;
        context.cube.owner = None;
        context.cube.offered_by = Some(Player::White);

        assert!(validate_beaver_tutor_context(
            &offered,
            Player::Black,
            &context,
            &offered.board,
        ).is_err());
    }

    #[test]
    fn cube_response_never_selects_beaver_when_the_original_cube_is_thirty_two() {
        assert_eq!(
            ai_cube_response_action(
                beaver_enabled_for_cube(GameMode::MoneyGame, true, 32),
                32,
                0.1,
                -0.2,
                -0.3,
                Some(-0.25),
            ),
            Some("Take")
        );
    }
}


#[cfg(test)]
mod clock_resume_tests {
    use super::*;
    use crate::core::clock::{ClockConfig, ClockMode, ClockState};

    fn timed_match(player: Player, phase: TurnPhase) -> MatchState {
        let mut state = MatchState::new(GameMode::MatchPlay, 5, false, false);
        state.phase = phase;
        state.turn = player;
        let mut config = ClockConfig::default();
        config.mode = ClockMode::Fischer;
        config.base_time_seconds = 60;
        config.reserve_per_point_seconds = 0;
        config.delay_seconds = 0;
        state.clock = ClockState::new(config, 5, player, 1_000).unwrap();
        state.clock.remaining_ms[player.index()] = 42_000;
        state
    }

    #[test]
    fn restoring_a_human_match_restarts_without_charging_closed_time() {
        let mut state = timed_match(Player::White, TurnPhase::NeedRollOrDouble);
        resume_clock_for_active_match(&mut state, false, 90_000);
        assert!(state.clock.running);
        assert!(!state.clock.paused);
        assert_eq!(state.clock.remaining_ms[Player::White.index()], 42_000);
        assert_eq!(state.clock.last_tick_ms, 90_000);
    }

    #[test]
    fn restoring_a_computer_turn_keeps_the_computer_clock_suspended() {
        let mut state = timed_match(Player::Black, TurnPhase::NeedMove);
        resume_clock_for_active_match(&mut state, true, 90_000);
        assert!(!state.clock.running);
        assert_eq!(state.clock.active_player, Player::Black);
        assert_eq!(state.clock.remaining_ms[Player::Black.index()], 42_000);
    }

    #[test]
    fn restoring_an_opening_roll_does_not_start_either_clock() {
        let mut state = timed_match(Player::White, TurnPhase::OpeningRoll);
        resume_clock_for_active_match(&mut state, false, 90_000);
        assert!(!state.clock.running);
    }
}
