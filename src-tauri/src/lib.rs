pub mod analysis;
pub mod commands;
pub mod core;
pub mod engine;
pub mod storage;

use std::sync::atomic::AtomicBool;
use std::sync::{Arc, Mutex};
use tauri::Manager;

use commands::game_commands::{
    analyze_current_hint, analyze_transcribe_position, get_transcribe_snapshot, apply_transcribe_move, validate_transcribe_move, analyze_game_summary, analyze_move_decision, apply_move, apply_ai_move_if_unchanged, cancel_engine_analysis, cancel_rollout,
    check_ai_cube, check_ai_turn_decision, apply_ai_cube_decision_from_hedgehog, get_cube_offer_advice, get_cube_response_advice, get_beaver_response_advice, check_resumable_game, discard_autosave_and_start_new, explain_move_persian, export_ogxm,
    get_active_engine_kind, get_ai_best_move, get_current_mwc, get_engine_info, get_match_snapshot, get_practice_snapshot, preview_ogid_position, preview_study_state,
    resolve_hedgehog_move, get_ogid_after_move, analyze_hedgehog_move_decision,
    import_ogxm, list_saved_matches, delete_saved_match, load_ogid_position, load_saved_match, load_xgid_position,
    new_match, tick_match_clock, set_match_clock_paused, offer_double, offer_resignation, persist_autosave_state, play_ai_turn, respond_double, respond_beaver, respond_resignation,
    resume_previous_game, roll_dice, roll_ai_dice_if_unchanged, begin_ai_turn, cancel_ai_turn, roll_opening_dice, roll_opening_dice_if_unchanged, run_position_rollout, reset_rollout_checkpoint, save_current_match,
    set_active_engine_kind, set_engine_path, start_next_game, start_next_game_if_unchanged, sync_ui_autosave,
    AppState,
};
use core::{GameMode, MatchState};
use engine::{EngineKind, GnuBgAdapter};
use storage::Database;

#[cfg_attr(mobile, tauri::mobile_entry_point)]
pub fn run() {
    tauri::Builder::default()
        .setup(|app| {
            let app_dir = app
                .path()
                .app_data_dir()
                .unwrap_or_else(|_| std::env::temp_dir().join("backgammon-studio"));
            std::fs::create_dir_all(&app_dir).ok();
            let db_path = app_dir.join("backgammon_studio.db");
            let db = Database::open(&db_path).expect("Failed to open SQLite database");
            let saved_gnubg_path = db
                .get_setting("gnubg_path")
                .ok()
                .flatten()
                .filter(|s| !s.trim().is_empty())
                .filter(|path| std::path::Path::new(path).is_file());
            let gnubg_path = saved_gnubg_path;
            let saved_engine_kind = db
                .get_setting("active_engine")
                .ok()
                .flatten()
                .map(|s| EngineKind::from_setting_str(&s))
                .unwrap_or(EngineKind::Auto);

            app.manage(AppState {
                current_match: Mutex::new(MatchState::new(GameMode::FreePlay, 0, false, false)),
                db: Mutex::new(db),
                gnubg: Arc::new(GnuBgAdapter::new(gnubg_path)),
                active_engine: Mutex::new(saved_engine_kind),
                rollout_cancel: Arc::new(AtomicBool::new(false)),
                ai_turn_generation: Arc::new(std::sync::atomic::AtomicU64::new(0)),
                pending_steps: Mutex::new(Vec::new()),
                dice_swapped: Mutex::new(false),
                vs_computer: Mutex::new(true),
                last_autosave_digest: Mutex::new(None),
            });
            Ok(())
        })
        .on_window_event(|window, event| {
            if let tauri::WindowEvent::CloseRequested { .. } = event {
                let state = window.state::<AppState>();
                if let Ok(mut current) = state.current_match.lock() {
                    let now = crate::core::clock::now_ms();
                    let vs_computer = state.vs_computer.lock().map(|value| *value).unwrap_or(false);
                    current.clock.suspend_computer_turn(vs_computer, now);
                    if current.clock.settle(now) {
                        let _ = current.resolve_clock_timeout();
                    }
                    // A closed offline application must not consume clock time while it is not running.
                    current.clock.running = false;
                    current.clock.paused = false;
                    current.clock.last_tick_ms = now;
                }
                let _ = persist_autosave_state(&state, false);
            }
        })
        .invoke_handler(tauri::generate_handler![
            get_match_snapshot,
            get_practice_snapshot,
            preview_ogid_position,
            preview_study_state,
            resolve_hedgehog_move,
            get_ogid_after_move,
            analyze_hedgehog_move_decision,
            new_match,
            tick_match_clock,
            set_match_clock_paused,
            roll_dice,
            roll_ai_dice_if_unchanged,
            roll_opening_dice,
            roll_opening_dice_if_unchanged,
            apply_move,
            apply_ai_move_if_unchanged,
            offer_double,
            respond_double,
            respond_beaver,
            offer_resignation,
            respond_resignation,
            check_ai_cube,
            check_ai_turn_decision,
            apply_ai_cube_decision_from_hedgehog,
            get_cube_offer_advice,
            get_cube_response_advice,
            get_beaver_response_advice,
            play_ai_turn,
            begin_ai_turn,
            cancel_ai_turn,
            get_ai_best_move,
            start_next_game,
            start_next_game_if_unchanged,
            load_xgid_position,
            load_ogid_position,
            export_ogxm,
            import_ogxm,
            analyze_game_summary,
            save_current_match,
            load_saved_match,
            list_saved_matches,
            delete_saved_match,
            check_resumable_game,
            resume_previous_game,
            discard_autosave_and_start_new,
            sync_ui_autosave,
            get_engine_info,
            set_engine_path,
            get_active_engine_kind,
            set_active_engine_kind,
            analyze_current_hint,
            analyze_transcribe_position,
            get_transcribe_snapshot,
            apply_transcribe_move,
            validate_transcribe_move,
            analyze_move_decision,
            cancel_engine_analysis,
            get_current_mwc,
            explain_move_persian,
            run_position_rollout,
            cancel_rollout,
            reset_rollout_checkpoint
        ])
        .run(tauri::generate_context!())
        .expect("error while running tauri application");
}
