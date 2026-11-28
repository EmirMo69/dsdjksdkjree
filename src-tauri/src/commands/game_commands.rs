use std::sync::Mutex;
use serde::{Deserialize, Serialize};
use tauri::State;

use crate::core::{
    decode_xgid, encode_xgid, generate_legal_moves, CheckerStep, DiceRoll, GameMode, MatchState,
    MoveSequence, Player,
};
use crate::engine::{EngineInfo, GnuBgAdapter, HintAnalysisResult};
use crate::storage::{Database, SavedMatchSummary};

pub struct AppState {
    pub current_match: Mutex<MatchState>,
    pub db: Mutex<Database>,
    pub gnubg: GnuBgAdapter,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct MatchSnapshot {
    pub state: MatchState,
    pub xgid: String,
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
        pip_white: state.board.pip_count(Player::White),
        pip_black: state.board.pip_count(Player::Black),
        can_double: state.can_double(),
        legal_moves,
    }
}

#[tauri::command]
pub fn get_match_snapshot(app: State<AppState>) -> Result<MatchSnapshot, String> {
    let guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
    Ok(build_snapshot(&guard))
}

#[tauri::command]
pub fn new_match(
    app: State<AppState>,
    mode: GameMode,
    target_score: u32,
    jacoby: bool,
    beaver: bool,
) -> Result<MatchSnapshot, String> {
    let mut guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
    *guard = MatchState::new(mode, target_score, jacoby, beaver);
    Ok(build_snapshot(&guard))
}

#[tauri::command]
pub fn roll_dice(
    app: State<AppState>,
    d1: Option<u8>,
    d2: Option<u8>,
) -> Result<MatchSnapshot, String> {
    let custom = match (d1, d2) {
        (Some(a), Some(b)) => Some(DiceRoll::new(a, b)?),
        _ => None,
    };
    let mut guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
    guard.roll_dice(custom)?;
    Ok(build_snapshot(&guard))
}

#[tauri::command]
pub fn apply_move(app: State<AppState>, steps: Vec<CheckerStep>) -> Result<MatchSnapshot, String> {
    let mut guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
    guard.apply_move(steps)?;
    Ok(build_snapshot(&guard))
}

#[tauri::command]
pub fn offer_double(app: State<AppState>) -> Result<MatchSnapshot, String> {
    let mut guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
    guard.offer_double()?;
    Ok(build_snapshot(&guard))
}

#[tauri::command]
pub fn respond_double(
    app: State<AppState>,
    take: bool,
    is_beaver: bool,
) -> Result<MatchSnapshot, String> {
    let mut guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
    guard.respond_double(take, is_beaver)?;
    Ok(build_snapshot(&guard))
}

#[tauri::command]
pub fn start_next_game(app: State<AppState>) -> Result<MatchSnapshot, String> {
    let mut guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
    guard.start_next_game()?;
    Ok(build_snapshot(&guard))
}

#[tauri::command]
pub fn load_xgid_position(app: State<AppState>, xgid: String) -> Result<MatchSnapshot, String> {
    let parsed = decode_xgid(&xgid)?;
    let mut guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
    *guard = parsed;
    Ok(build_snapshot(&guard))
}

#[tauri::command]
pub fn save_current_match(app: State<AppState>) -> Result<String, String> {
    let guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
    let db = app.db.lock().map_err(|_| "DB lock poisoned")?;
    db.save_match(&guard)?;
    Ok(guard.id.clone())
}

#[tauri::command]
pub fn load_saved_match(app: State<AppState>, id: String) -> Result<MatchSnapshot, String> {
    let db = app.db.lock().map_err(|_| "DB lock poisoned")?;
    let loaded = db.load_match(&id)?;
    let mut guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
    *guard = loaded;
    Ok(build_snapshot(&guard))
}

#[tauri::command]
pub fn list_saved_matches(app: State<AppState>) -> Result<Vec<SavedMatchSummary>, String> {
    let db = app.db.lock().map_err(|_| "DB lock poisoned")?;
    db.list_matches()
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
    app.gnubg.set_path(if trimmed.is_empty() { None } else { Some(trimmed) });
    Ok(app.gnubg.info())
}

#[tauri::command]
pub fn analyze_current_hint(
    app: State<AppState>,
    lookahead_rolls: u8,
) -> Result<HintAnalysisResult, String> {
    let state = {
        let guard = app.current_match.lock().map_err(|_| "Lock poisoned")?;
        guard.clone()
    };
    app.gnubg.analyze_hint(&state, lookahead_rolls, 12)
}

#[tauri::command]
pub fn cancel_engine_analysis(app: State<AppState>) -> Result<(), String> {
    app.gnubg.cancel_active();
    Ok(())
}
