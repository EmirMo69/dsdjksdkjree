pub mod commands;
pub mod core;
pub mod engine;
pub mod storage;

use std::sync::Mutex;
use tauri::Manager;

use commands::game_commands::{
    apply_move, get_match_snapshot, list_saved_matches, load_saved_match, load_xgid_position,
    new_match, offer_double, respond_double, roll_dice, save_current_match, start_next_game,
    AppState,
};
use core::{GameMode, MatchState};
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

            app.manage(AppState {
                current_match: Mutex::new(MatchState::new(GameMode::FreePlay, 0, false, false)),
                db: Mutex::new(db),
            });
            Ok(())
        })
        .invoke_handler(tauri::generate_handler![
            get_match_snapshot,
            new_match,
            roll_dice,
            apply_move,
            offer_double,
            respond_double,
            start_next_game,
            load_xgid_position,
            save_current_match,
            load_saved_match,
            list_saved_matches
        ])
        .run(tauri::generate_context!())
        .expect("error while running tauri application");
}
