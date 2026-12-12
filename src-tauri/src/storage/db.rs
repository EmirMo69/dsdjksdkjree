use std::path::Path;
use chrono::Utc;
use rusqlite::{params, Connection, TransactionBehavior};
use serde::{Deserialize, Serialize};

use crate::core::{CheckerStep, GameMode, MatchState, TurnPhase};

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct AutoSaveRecord {
    pub state: MatchState,
    pub pending_steps: Vec<CheckerStep>,
    pub dice_swapped: bool,
    pub vs_computer: bool,
    pub updated_at: String,
}

/// Returns `true` when `state` represents a valid, unfinished game worth offering to resume.
pub fn is_unfinished_resumable(state: &MatchState, pending_steps: &[CheckerStep]) -> bool {
    if state.validate_for_play().is_err() {
        return false;
    }
    match state.phase {
        TurnPhase::MatchOver => false,
        TurnPhase::GameOver if state.mode != GameMode::MatchPlay => false,
        _ => {
            state.game_number > 1
                || state.score[0] > 0
                || state.score[1] > 0
                || state.turn_index > 0
                || !matches!(
                    state.phase,
                    TurnPhase::OpeningRoll | TurnPhase::NeedRollOrDouble
                )
                || state.dice.is_some()
                || !pending_steps.is_empty()
        }
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct SavedMatchSummary {
    pub id: String,
    pub mode: String,
    pub target_score: u32,
    pub score_white: u32,
    pub score_black: u32,
    pub game_number: u32,
    pub updated_at: String,
}

pub struct Database {
    conn: Connection,
}

impl Database {
    pub fn open<P: AsRef<Path>>(path: P) -> Result<Self, String> {
        let conn = Connection::open(path).map_err(|e| format!("Failed to open SQLite DB: {}", e))?;
        let _ = conn.execute_batch("PRAGMA journal_mode = WAL; PRAGMA synchronous = NORMAL;");
        let db = Self { conn };
        db.init_schema()?;
        Ok(db)
    }

    pub fn open_in_memory() -> Result<Self, String> {
        let conn = Connection::open_in_memory()
            .map_err(|e| format!("Failed to open in-memory SQLite DB: {}", e))?;
        let db = Self { conn };
        db.init_schema()?;
        Ok(db)
    }

    #[cfg(test)]
    pub fn set_query_only_for_tests(&self, enabled: bool) -> Result<(), String> {
        self.conn
            .execute_batch(if enabled { "PRAGMA query_only = ON;" } else { "PRAGMA query_only = OFF;" })
            .map_err(|e| format!("Failed to configure test database: {}", e))
    }

    fn init_schema(&self) -> Result<(), String> {
        self.conn
            .execute_batch(
                "
                PRAGMA foreign_keys = ON;

                CREATE TABLE IF NOT EXISTS profiles (
                    id TEXT PRIMARY KEY,
                    name TEXT NOT NULL UNIQUE,
                    created_at TEXT NOT NULL
                );

                CREATE TABLE IF NOT EXISTS matches (
                    id TEXT PRIMARY KEY,
                    mode TEXT NOT NULL,
                    target_score INTEGER NOT NULL,
                    score_white INTEGER NOT NULL,
                    score_black INTEGER NOT NULL,
                    game_number INTEGER NOT NULL,
                    is_ironman INTEGER NOT NULL DEFAULT 0,
                    state_json TEXT NOT NULL,
                    created_at TEXT NOT NULL,
                    updated_at TEXT NOT NULL
                );

                CREATE TABLE IF NOT EXISTS feature_registry (
                    id TEXT PRIMARY KEY,
                    name TEXT NOT NULL,
                    reference_app TEXT NOT NULL,
                    status TEXT NOT NULL,
                    phase INTEGER NOT NULL,
                    updated_at TEXT NOT NULL
                );

                CREATE TABLE IF NOT EXISTS settings (
                    key TEXT PRIMARY KEY,
                    value TEXT NOT NULL,
                    updated_at TEXT NOT NULL
                );

                CREATE TABLE IF NOT EXISTS rollout_checkpoints (
                    job_id TEXT PRIMARY KEY,
                    xgid TEXT NOT NULL,
                    checkpoint_json TEXT NOT NULL,
                    updated_at TEXT NOT NULL
                );

                CREATE TABLE IF NOT EXISTS active_autosave (
                    id TEXT PRIMARY KEY,
                    match_id TEXT NOT NULL,
                    state_json TEXT NOT NULL,
                    pending_steps_json TEXT NOT NULL,
                    dice_swapped INTEGER NOT NULL DEFAULT 0,
                    vs_computer INTEGER NOT NULL DEFAULT 1,
                    updated_at TEXT NOT NULL
                );
                ",
            )
            .map_err(|e| format!("Failed to initialize SQLite schema: {}", e))?;
        Ok(())
    }

    pub fn save_match(&self, state: &MatchState) -> Result<(), String> {
        state.validate_for_play()
            .map_err(|error| format!("Refusing to save an invalid match state: {error}"))?;
        let now = Utc::now().to_rfc3339();
        let state_json = serde_json::to_string(state)
            .map_err(|e| format!("Failed to serialize MatchState: {}", e))?;
        let mode_str = format!("{:?}", state.mode);

        self.conn
            .execute(
                "
                INSERT INTO matches (id, mode, target_score, score_white, score_black, game_number, is_ironman, state_json, created_at, updated_at)
                VALUES (?1, ?2, ?3, ?4, ?5, ?6, 0, ?7, ?8, ?8)
                ON CONFLICT(id) DO UPDATE SET
                    mode = excluded.mode,
                    target_score = excluded.target_score,
                    score_white = excluded.score_white,
                    score_black = excluded.score_black,
                    game_number = excluded.game_number,
                    state_json = excluded.state_json,
                    updated_at = excluded.updated_at
                ",
                params![
                    state.id,
                    mode_str,
                    state.target_score,
                    state.score[0],
                    state.score[1],
                    state.game_number,
                    state_json,
                    now
                ],
            )
            .map_err(|e| format!("Failed to save match: {}", e))?;
        Ok(())
    }

    pub fn load_match(&self, id: &str) -> Result<MatchState, String> {
        let (row_id, json_str): (String, String) = self
            .conn
            .query_row(
                "SELECT id, state_json FROM matches WHERE id = ?1",
                params![id],
                |row| Ok((row.get(0)?, row.get(1)?)),
            )
            .map_err(|e| format!("Match '{}' not found: {}", id, e))?;

        let mut state: MatchState = serde_json::from_str(&json_str)
            .map_err(|e| format!("Failed to deserialize MatchState: {}", e))?;
        state.normalize_legacy_resignation();
        state.validate_for_play()
            .map_err(|error| format!("Saved match state is invalid: {error}"))?;
        if row_id != state.id {
            return Err(format!(
                "Saved match row ID '{row_id}' does not match state ID '{}'.",
                state.id
            ));
        }
        Ok(state)
    }

    pub fn delete_match(&self, id: &str) -> Result<(), String> {
        let deleted = self.conn
            .execute("DELETE FROM matches WHERE id = ?1", params![id])
            .map_err(|e| format!("Failed to delete saved match: {}", e))?;
        if deleted == 0 {
            return Err(format!("Saved match '{}' was not found.", id));
        }
        Ok(())
    }

    pub fn list_matches(&self) -> Result<Vec<SavedMatchSummary>, String> {
        let mut stmt = self
            .conn
            .prepare(
                "SELECT id, mode, target_score, score_white, score_black, game_number, updated_at
                 FROM matches ORDER BY updated_at DESC",
            )
            .map_err(|e| format!("Failed to prepare list_matches: {}", e))?;

        let rows = stmt
            .query_map([], |row| {
                Ok(SavedMatchSummary {
                    id: row.get(0)?,
                    mode: row.get(1)?,
                    target_score: row.get(2)?,
                    score_white: row.get(3)?,
                    score_black: row.get(4)?,
                    game_number: row.get(5)?,
                    updated_at: row.get(6)?,
                })
            })
            .map_err(|e| format!("Failed to query matches: {}", e))?;

        let mut list = Vec::new();
        for item in rows {
            list.push(item.map_err(|e| format!("Row read error: {}", e))?);
        }
        Ok(list)
    }

    pub fn upsert_feature(&self, id: &str, name: &str, reference_app: &str, status: &str, phase: u32) -> Result<(), String> {
        let now = Utc::now().to_rfc3339();
        self.conn
            .execute(
                "
                INSERT INTO feature_registry (id, name, reference_app, status, phase, updated_at)
                VALUES (?1, ?2, ?3, ?4, ?5, ?6)
                ON CONFLICT(id) DO UPDATE SET
                    name = excluded.name,
                    reference_app = excluded.reference_app,
                    status = excluded.status,
                    phase = excluded.phase,
                    updated_at = excluded.updated_at
                ",
                params![id, name, reference_app, status, phase, now],
            )
            .map_err(|e| format!("Failed to upsert feature_registry: {}", e))?;
        Ok(())
    }

    pub fn get_setting(&self, key: &str) -> Result<Option<String>, String> {
        let res = self.conn.query_row(
            "SELECT value FROM settings WHERE key = ?1",
            params![key],
            |row| row.get::<_, String>(0),
        );
        match res {
            Ok(v) => Ok(Some(v)),
            Err(rusqlite::Error::QueryReturnedNoRows) => Ok(None),
            Err(e) => Err(format!("Failed to read setting '{}': {}", key, e)),
        }
    }

    pub fn set_setting(&self, key: &str, value: &str) -> Result<(), String> {
        let now = Utc::now().to_rfc3339();
        self.conn
            .execute(
                "INSERT INTO settings (key, value, updated_at) VALUES (?1, ?2, ?3)
                 ON CONFLICT(key) DO UPDATE SET value = excluded.value, updated_at = excluded.updated_at",
                params![key, value, now],
            )
            .map_err(|e| format!("Failed to save setting '{}': {}", key, e))?;
        Ok(())
    }

    pub fn save_rollout_checkpoint(&self, job_id: &str, xgid: &str, checkpoint_json: &str) -> Result<(), String> {
        let now = Utc::now().to_rfc3339();
        self.conn
            .execute(
                "INSERT INTO rollout_checkpoints (job_id, xgid, checkpoint_json, updated_at) VALUES (?1, ?2, ?3, ?4)
                 ON CONFLICT(job_id) DO UPDATE SET xgid = excluded.xgid, checkpoint_json = excluded.checkpoint_json, updated_at = excluded.updated_at",
                params![job_id, xgid, checkpoint_json, now],
            )
            .map_err(|e| format!("Failed to save rollout checkpoint: {}", e))?;
        Ok(())
    }

    pub fn delete_rollout_checkpoint(&self, job_id: &str) -> Result<(), String> {
        self.conn.execute(
            "DELETE FROM rollout_checkpoints WHERE job_id = ?1",
            params![job_id],
        ).map_err(|e| format!("Failed to reset rollout checkpoint: {}", e))?;
        Ok(())
    }

    pub fn load_rollout_checkpoint(&self, job_id: &str) -> Result<Option<String>, String> {
        let res = self.conn.query_row(
            "SELECT checkpoint_json FROM rollout_checkpoints WHERE job_id = ?1",
            params![job_id],
            |row| row.get::<_, String>(0),
        );
        match res {
            Ok(v) => Ok(Some(v)),
            Err(rusqlite::Error::QueryReturnedNoRows) => Ok(None),
            Err(e) => Err(format!("Failed to load rollout checkpoint: {}", e)),
        }
    }

    pub fn save_autosave(
        &mut self,
        state: &MatchState,
        pending_steps: &[CheckerStep],
        dice_swapped: bool,
        vs_computer: bool,
    ) -> Result<(), String> {
        state.validate_for_play()
            .map_err(|error| format!("Refusing to autosave an invalid match state: {error}"))?;
        let now = Utc::now().to_rfc3339();
        let state_json = serde_json::to_string(state)
            .map_err(|e| format!("Failed to serialize autosave MatchState: {}", e))?;
        let pending_json = serde_json::to_string(pending_steps)
            .map_err(|e| format!("Failed to serialize autosave pending_steps: {}", e))?;

        let tx = self
            .conn
            .transaction_with_behavior(TransactionBehavior::Immediate)
            .map_err(|e| format!("Failed to start autosave transaction: {}", e))?;
        tx.execute(
            "
            INSERT INTO active_autosave (id, match_id, state_json, pending_steps_json, dice_swapped, vs_computer, updated_at)
            VALUES ('current', ?1, ?2, ?3, ?4, ?5, ?6)
            ON CONFLICT(id) DO UPDATE SET
                match_id = excluded.match_id,
                state_json = excluded.state_json,
                pending_steps_json = excluded.pending_steps_json,
                dice_swapped = excluded.dice_swapped,
                vs_computer = excluded.vs_computer,
                updated_at = excluded.updated_at
            ",
            params![
                state.id,
                state_json,
                pending_json,
                if dice_swapped { 1i64 } else { 0i64 },
                if vs_computer { 1i64 } else { 0i64 },
                now
            ],
        )
        .map_err(|e| format!("Failed to write autosave record: {}", e))?;
        tx.commit()
            .map_err(|e| format!("Failed to commit autosave transaction: {}", e))?;
        Ok(())
    }

    pub fn load_autosave(&self) -> Result<Option<AutoSaveRecord>, String> {
        let res = self.conn.query_row(
            "SELECT match_id, state_json, pending_steps_json, dice_swapped, vs_computer, updated_at
             FROM active_autosave WHERE id = 'current'",
            [],
            |row| {
                let match_id: String = row.get(0)?;
                let state_json: String = row.get(1)?;
                let pending_json: String = row.get(2)?;
                let swapped_int: i64 = row.get(3)?;
                let vs_comp_int: i64 = row.get(4)?;
                let updated_at: String = row.get(5)?;
                Ok((match_id, state_json, pending_json, swapped_int != 0, vs_comp_int != 0, updated_at))
            },
        );
        match res {
            Ok((match_id, state_json, pending_json, dice_swapped, vs_computer, updated_at)) => {
                let mut state: MatchState = serde_json::from_str(&state_json)
                    .map_err(|e| format!("Corrupted autosave MatchState: {}", e))?;
                state.normalize_legacy_resignation();
                state.validate_for_play()
                    .map_err(|error| format!("Corrupted autosave MatchState: {error}"))?;
                if match_id != state.id {
                    return Err(format!(
                        "Corrupted autosave: row match ID '{match_id}' does not match state ID '{}'.",
                        state.id
                    ));
                }
                // Pending checker steps are transient UI state; a malformed
                // payload must not make an otherwise valid committed match
                // impossible to resume. Discard and repair only this field.
                let pending_steps: Vec<CheckerStep> = match serde_json::from_str(&pending_json) {
                    Ok(steps) => steps,
                    Err(_) => {
                        let _ = self.conn.execute(
                            "UPDATE active_autosave SET pending_steps_json = '[]' WHERE id = 'current'",
                            [],
                        );
                        Vec::new()
                    }
                };
                Ok(Some(AutoSaveRecord {
                    state,
                    pending_steps,
                    dice_swapped,
                    vs_computer,
                    updated_at,
                }))
            }
            Err(rusqlite::Error::QueryReturnedNoRows) => Ok(None),
            Err(e) => Err(format!("Failed to load autosave: {}", e)),
        }
    }

    pub fn clear_autosave(&self) -> Result<(), String> {
        self.conn
            .execute("DELETE FROM active_autosave WHERE id = 'current'", [])
            .map_err(|e| format!("Failed to clear autosave: {}", e))?;
        Ok(())
    }

    /// Atomically archives the active unfinished game and installs the new match autosave.
    /// A failure in either write rolls back both changes, so Home/New Match cannot leave
    /// the saved-match list and active autosave describing different transitions.
    pub fn archive_and_save_new_match(
        &mut self,
        current: &MatchState,
        pending_steps: &[CheckerStep],
        next_state: &MatchState,
        vs_computer: bool,
    ) -> Result<(), String> {
        // Decode the autosave before opening the write transaction. The caller holds
        // the application DB mutex, so no other app operation can change it meanwhile.
        let autosave = self.load_autosave()?;
        let mut archived_states = Vec::with_capacity(2);
        let archived_autosave_id = autosave.as_ref().and_then(|record| {
            if is_unfinished_resumable(&record.state, &record.pending_steps) {
                archived_states.push(record.state.clone());
                Some(record.state.id.as_str())
            } else {
                None
            }
        });
        if is_unfinished_resumable(current, pending_steps)
            && archived_autosave_id != Some(current.id.as_str())
        {
            archived_states.push(current.clone());
        }

        next_state.validate_for_play()
            .map_err(|error| format!("Refusing to autosave an invalid new match: {error}"))?;
        let now = Utc::now().to_rfc3339();
        let next_json = serde_json::to_string(next_state)
            .map_err(|e| format!("Failed to serialize autosave MatchState: {}", e))?;
        let pending_json = serde_json::to_string(&[] as &[CheckerStep])
            .map_err(|e| format!("Failed to serialize autosave pending_steps: {}", e))?;

        let tx = self.conn
            .transaction_with_behavior(TransactionBehavior::Immediate)
            .map_err(|e| format!("Failed to start new-match transaction: {}", e))?;

        for state in archived_states {
            let state_json = serde_json::to_string(&state)
                .map_err(|e| format!("Failed to serialize archived MatchState: {}", e))?;
            let mode_str = format!("{:?}", state.mode);
            tx.execute(
                "INSERT INTO matches (id, mode, target_score, score_white, score_black, game_number, is_ironman, state_json, created_at, updated_at)\n                 VALUES (?1, ?2, ?3, ?4, ?5, ?6, 0, ?7, ?8, ?8)\n                 ON CONFLICT(id) DO UPDATE SET mode = excluded.mode, target_score = excluded.target_score,\n                 score_white = excluded.score_white, score_black = excluded.score_black, game_number = excluded.game_number,\n                 state_json = excluded.state_json, updated_at = excluded.updated_at",
                params![state.id, mode_str, state.target_score, state.score[0], state.score[1], state.game_number, state_json, now],
            ).map_err(|e| format!("Failed to archive previous match: {}", e))?;
        }

        tx.execute(
            "INSERT INTO active_autosave (id, match_id, state_json, pending_steps_json, dice_swapped, vs_computer, updated_at)\n             VALUES ('current', ?1, ?2, ?3, 0, ?4, ?5)\n             ON CONFLICT(id) DO UPDATE SET match_id = excluded.match_id, state_json = excluded.state_json,\n             pending_steps_json = excluded.pending_steps_json, dice_swapped = 0, vs_computer = excluded.vs_computer,\n             updated_at = excluded.updated_at",
            params![next_state.id, next_json, pending_json, if vs_computer { 1i64 } else { 0i64 }, now],
        ).map_err(|e| format!("Failed to write new-match autosave: {}", e))?;

        tx.commit().map_err(|e| format!("Failed to commit new-match transaction: {}", e))?;
        Ok(())
    }

    /// Atomically archives the outgoing active match and activates an existing saved match.
    /// The selected match remains in the saved list while its state becomes the active autosave.
    pub fn archive_and_activate_saved_match(
        &mut self,
        current: &MatchState,
        pending_steps: &[CheckerStep],
        selected: &MatchState,
        vs_computer: bool,
    ) -> Result<(), String> {
        let autosave = self.load_autosave()?;
        let mut archived_states = Vec::with_capacity(2);
        let archived_autosave_id = autosave.as_ref().and_then(|record| {
            if is_unfinished_resumable(&record.state, &record.pending_steps) {
                archived_states.push(record.state.clone());
                Some(record.state.id.as_str())
            } else {
                None
            }
        });
        if is_unfinished_resumable(current, pending_steps)
            && archived_autosave_id != Some(current.id.as_str())
        {
            archived_states.push(current.clone());
        }
        selected.validate_for_play()
            .map_err(|error| format!("Refusing to activate an invalid saved match: {error}"))?;

        let now = Utc::now().to_rfc3339();
        let selected_json = serde_json::to_string(selected)
            .map_err(|e| format!("Failed to serialize selected MatchState: {}", e))?;
        let pending_json = serde_json::to_string(&[] as &[CheckerStep])
            .map_err(|e| format!("Failed to serialize selected pending_steps: {}", e))?;
        let tx = self.conn
            .transaction_with_behavior(TransactionBehavior::Immediate)
            .map_err(|e| format!("Failed to start saved-match switch transaction: {}", e))?;

        for state in archived_states {
            let state_json = serde_json::to_string(&state)
                .map_err(|e| format!("Failed to serialize archived MatchState: {}", e))?;
            let mode_str = format!("{:?}", state.mode);
            tx.execute(
                "INSERT INTO matches (id, mode, target_score, score_white, score_black, game_number, is_ironman, state_json, created_at, updated_at)
                 VALUES (?1, ?2, ?3, ?4, ?5, ?6, 0, ?7, ?8, ?8)
                 ON CONFLICT(id) DO UPDATE SET mode = excluded.mode, target_score = excluded.target_score,
                 score_white = excluded.score_white, score_black = excluded.score_black, game_number = excluded.game_number,
                 state_json = excluded.state_json, updated_at = excluded.updated_at",
                params![state.id, mode_str, state.target_score, state.score[0], state.score[1], state.game_number, state_json, now],
            ).map_err(|e| format!("Failed to archive outgoing match during switch: {}", e))?;
        }

        tx.execute(
            "INSERT INTO active_autosave (id, match_id, state_json, pending_steps_json, dice_swapped, vs_computer, updated_at)
             VALUES ('current', ?1, ?2, ?3, 0, ?4, ?5)
             ON CONFLICT(id) DO UPDATE SET match_id = excluded.match_id, state_json = excluded.state_json,
             pending_steps_json = excluded.pending_steps_json, dice_swapped = 0, vs_computer = excluded.vs_computer,
             updated_at = excluded.updated_at",
            params![selected.id, selected_json, pending_json, if vs_computer { 1i64 } else { 0i64 }, now],
        ).map_err(|e| format!("Failed to activate selected saved match: {}", e))?;

        tx.commit()
            .map_err(|e| format!("Failed to commit saved-match switch transaction: {}", e))?;
        Ok(())
    }

    /// Archives the resumable autosave and removes it in one transaction for the
    /// explicit Home-screen "start fresh" action.
    pub fn archive_and_clear_autosave(&mut self) -> Result<Option<String>, String> {
        let autosave = self.load_autosave()?;
        let Some(record) = autosave else {
            return Ok(None);
        };
        let archive = is_unfinished_resumable(&record.state, &record.pending_steps);
        let archived_id = archive.then(|| record.state.id.clone());
        let tx = self.conn
            .transaction_with_behavior(TransactionBehavior::Immediate)
            .map_err(|e| format!("Failed to start archive-and-clear transaction: {}", e))?;

        if archive {
            let state = record.state;
            let state_json = serde_json::to_string(&state)
                .map_err(|e| format!("Failed to serialize archived MatchState: {}", e))?;
            let now = Utc::now().to_rfc3339();
            let mode_str = format!("{:?}", state.mode);
            tx.execute(
                "INSERT INTO matches (id, mode, target_score, score_white, score_black, game_number, is_ironman, state_json, created_at, updated_at)\n                 VALUES (?1, ?2, ?3, ?4, ?5, ?6, 0, ?7, ?8, ?8)\n                 ON CONFLICT(id) DO UPDATE SET mode = excluded.mode, target_score = excluded.target_score,\n                 score_white = excluded.score_white, score_black = excluded.score_black, game_number = excluded.game_number,\n                 state_json = excluded.state_json, updated_at = excluded.updated_at",
                params![state.id, mode_str, state.target_score, state.score[0], state.score[1], state.game_number, state_json, now],
            ).map_err(|e| format!("Failed to archive autosaved match: {}", e))?;
        }

        tx.execute("DELETE FROM active_autosave WHERE id = 'current'", [])
            .map_err(|e| format!("Failed to clear active autosave: {}", e))?;
        tx.commit()
            .map_err(|e| format!("Failed to commit archive-and-clear transaction: {}", e))?;
        Ok(archived_id)
    }

    /// Preserves the current unfinished autosave in the `matches` table so starting a new game
    /// never deletes the user's previous game.
    pub fn archive_autosave_to_matches(&self) -> Result<Option<String>, String> {
        if let Some(rec) = self.load_autosave()? {
            if is_unfinished_resumable(&rec.state, &rec.pending_steps) {
                self.save_match(&rec.state)?;
                return Ok(Some(rec.state.id));
            }
        }
        Ok(None)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::core::GameMode;

    #[test]
    fn test_legacy_db_migration_adds_autosave_and_preserves_matches() {
        let dir = std::env::temp_dir();
        let db_path = dir.join(format!("bg_legacy_test_{}.db", uuid::Uuid::new_v4()));
        {
            let conn = Connection::open(&db_path).unwrap();
            conn.execute_batch(
                "
                CREATE TABLE matches (
                    id TEXT PRIMARY KEY,
                    mode TEXT NOT NULL,
                    target_score INTEGER NOT NULL,
                    score_white INTEGER NOT NULL,
                    score_black INTEGER NOT NULL,
                    game_number INTEGER NOT NULL,
                    is_ironman INTEGER NOT NULL DEFAULT 0,
                    state_json TEXT NOT NULL,
                    created_at TEXT NOT NULL,
                    updated_at TEXT NOT NULL
                );
                ",
            )
            .unwrap();
            let legacy_match = MatchState::new(GameMode::MatchPlay, 5, false, false);
            let json = serde_json::to_string(&legacy_match).unwrap();
            conn.execute(
                "INSERT INTO matches (id, mode, target_score, score_white, score_black, game_number, is_ironman, state_json, created_at, updated_at)
                 VALUES (?1, 'MatchPlay', 5, 0, 0, 1, 0, ?2, '2026-01-01T00:00:00Z', '2026-01-01T00:00:00Z')",
                params![legacy_match.id, json],
            )
            .unwrap();
        }

        let mut db = Database::open(&db_path).unwrap();
        let legacy_list = db.list_matches().unwrap();
        assert_eq!(legacy_list.len(), 1);
        assert!(db.load_autosave().unwrap().is_none());

        let mut m = MatchState::new(GameMode::FreePlay, 0, false, false);
        m.phase = TurnPhase::NeedRollOrDouble;
        m.roll_dice(Some(crate::core::DiceRoll::new(4, 2).unwrap())).unwrap();
        db.save_autosave(&m, &[], false, true).unwrap();
        assert!(db.load_autosave().unwrap().is_some());
        assert_eq!(db.list_matches().unwrap().len(), 1);

        let _ = std::fs::remove_file(&db_path);
    }

    #[test]
    fn saved_match_validation_rejects_invalid_states_without_overwriting_existing_data() {
        let db = Database::open_in_memory().unwrap();
        let valid = MatchState::new(GameMode::MatchPlay, 5, false, false);
        db.save_match(&valid).unwrap();

        let mut invalid = valid.clone();
        invalid.phase = TurnPhase::NeedMove;
        assert!(db.save_match(&invalid).is_err());
        assert_eq!(
            serde_json::to_value(db.load_match(&valid.id).unwrap()).unwrap(),
            serde_json::to_value(&valid).unwrap()
        );

        let invalid_json = serde_json::to_string(&invalid).unwrap();
        db.conn.execute(
            "UPDATE matches SET state_json = ?1 WHERE id = ?2",
            params![invalid_json, valid.id],
        ).unwrap();
        assert!(db.load_match(&valid.id).is_err());
    }

    #[test]
    fn saved_match_rejects_mismatched_row_and_state_ids() {
        let db = Database::open_in_memory().unwrap();
        let state = MatchState::new(GameMode::FreePlay, 0, false, false);
        db.save_match(&state).unwrap();

        db.conn.execute(
            "UPDATE matches SET id = ?1 WHERE id = ?2",
            params!["different-match-id", state.id],
        ).unwrap();

        let error = db.load_match("different-match-id").unwrap_err();
        assert!(error.contains("does not match state ID"));
        assert!(error.contains(&state.id));
    }

    #[test]
    fn malformed_pending_steps_do_not_block_resume_of_a_valid_autosave() {
        let mut db = Database::open_in_memory().unwrap();
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        state.phase = TurnPhase::NeedMove;
        state.dice = Some(crate::core::DiceRoll::new(4, 2).unwrap());
        db.save_autosave(&state, &[], true, false).unwrap();
        db.conn.execute(
            "UPDATE active_autosave SET pending_steps_json = 'not-json' WHERE id = 'current'",
            [],
        ).unwrap();

        let record = db.load_autosave().unwrap().expect("valid match remains resumable");
        assert!(record.pending_steps.is_empty());
        assert!(record.dice_swapped);

        let repaired: String = db.conn.query_row(
            "SELECT pending_steps_json FROM active_autosave WHERE id = 'current'",
            [],
            |row| row.get(0),
        ).unwrap();
        assert_eq!(repaired, "[]");
        assert!(db.load_autosave().unwrap().unwrap().pending_steps.is_empty());
    }

    #[test]
    fn invalid_autosave_state_is_rejected_when_loading() {
        let mut db = Database::open_in_memory().unwrap();
        let valid = MatchState::new(GameMode::FreePlay, 0, false, false);
        db.save_autosave(&valid, &[], false, true).unwrap();

        let mut invalid = valid.clone();
        invalid.phase = TurnPhase::NeedMove;
        let invalid_json = serde_json::to_string(&invalid).unwrap();
        db.conn.execute(
            "UPDATE active_autosave SET state_json = ?1 WHERE id = 'current'",
            params![invalid_json],
        ).unwrap();
        assert!(db.load_autosave().unwrap_err().contains("Corrupted autosave MatchState"));
    }

    #[test]
    fn autosave_rejects_mismatched_row_and_state_match_ids() {
        let mut db = Database::open_in_memory().unwrap();
        let state = MatchState::new(GameMode::FreePlay, 0, false, false);
        db.save_autosave(&state, &[], false, true).unwrap();

        db.conn.execute(
            "UPDATE active_autosave SET match_id = ?1 WHERE id = 'current'",
            params!["different-match-id"],
        ).unwrap();

        let error = db.load_autosave().unwrap_err();
        assert!(error.contains("does not match state ID"));
        assert!(error.contains(&state.id));
    }

    #[test]
    fn invalid_match_phase_cannot_overwrite_a_valid_autosave() {
        let mut db = Database::open_in_memory().unwrap();
        let mut valid = MatchState::new(GameMode::MoneyGame, 0, false, false);
        valid.phase = TurnPhase::NeedRollOrDouble;
        valid.turn_index = 1;
        db.save_autosave(&valid, &[], false, false).unwrap();

        let mut invalid = valid.clone();
        invalid.dice = Some(crate::core::DiceRoll::new(2, 5).unwrap());
        assert!(db.save_autosave(&invalid, &[], false, false).is_err());

        let restored = db.load_autosave().unwrap().unwrap();
        assert_eq!(restored.state.phase, TurnPhase::NeedRollOrDouble);
        assert!(restored.state.dice.is_none());
        assert_eq!(restored.state.id, valid.id);
    }

    #[test]
    fn pending_beaver_offer_survives_autosave_and_is_resumable() {
        let mut db = Database::open_in_memory().unwrap();
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, true);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_double().unwrap();
        state.respond_double(true, true).unwrap();

        assert_eq!(state.phase, TurnPhase::BeaverOffered);
        assert!(is_unfinished_resumable(&state, &[]));
        db.save_autosave(&state, &[], false, true).unwrap();

        let restored = db.load_autosave().unwrap().unwrap();
        assert_eq!(restored.state.phase, TurnPhase::BeaverOffered);
        assert_eq!(restored.state.cube.value, 4);
        assert_eq!(restored.state.cube.offered_by, Some(crate::core::Player::Black));
        assert!(is_unfinished_resumable(&restored.state, &restored.pending_steps));
    }

    #[test]
    fn pending_resignation_offer_survives_autosave_and_can_be_declined_after_resume() {
        let mut db = Database::open_in_memory().unwrap();
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, false);
        state.phase = TurnPhase::NeedMove;
        state.dice = Some(crate::core::DiceRoll::new(3, 5).unwrap());
        state.offer_resignation(crate::core::ResignationLevel::Single).unwrap();
        db.save_autosave(
            &state,
            &[CheckerStep { from: 24, to: 23, hit: false }],
            true,
            false,
        ).unwrap();

        let restored = db.load_autosave().unwrap().expect("pending resignation autosave");
        assert_eq!(restored.state.phase, TurnPhase::ResignationOffered);
        assert!(restored.state.resignation_offer.is_some());
        assert_eq!(restored.pending_steps, vec![CheckerStep { from: 24, to: 23, hit: false }]);
        assert!(restored.dice_swapped);

        let mut resumed = restored.state;
        resumed.respond_resignation(false).unwrap();
        assert_eq!(resumed.phase, TurnPhase::NeedMove);
        assert_eq!(resumed.dice, Some(crate::core::DiceRoll::new(3, 5).unwrap()));
    }

    #[test]
    fn rollout_checkpoint_can_be_reset_for_a_fresh_run() {
        let db = Database::open_in_memory().unwrap();
        db.save_rollout_checkpoint("job-1", "XGID=test", "{\"completed_trials\":42}").unwrap();
        assert!(db.load_rollout_checkpoint("job-1").unwrap().is_some());
        db.delete_rollout_checkpoint("job-1").unwrap();
        assert!(db.load_rollout_checkpoint("job-1").unwrap().is_none());
    }

    #[test]
    fn deleting_saved_match_removes_only_the_requested_entry() {
        let db = Database::open_in_memory().unwrap();
        let first = MatchState::new(GameMode::MatchPlay, 5, false, false);
        let second = MatchState::new(GameMode::FreePlay, 0, false, false);
        db.save_match(&first).unwrap();
        db.save_match(&second).unwrap();

        db.delete_match(&first.id).unwrap();
        let remaining = db.list_matches().unwrap();
        assert_eq!(remaining.len(), 1);
        assert_eq!(remaining[0].id, second.id);
        assert!(db.load_match(&first.id).is_err());
        assert!(db.delete_match(&first.id).is_err());
    }

    #[test]
    fn new_match_atomically_archives_autosave_and_live_match_then_resets_runtime_flags() {
        let mut db = Database::open_in_memory().unwrap();
        let mut autosaved = MatchState::new(GameMode::MatchPlay, 7, false, false);
        autosaved.turn_index = 1;
        autosaved.phase = TurnPhase::NeedRollOrDouble;
        let mut live = autosaved.clone();
        live.id = uuid::Uuid::new_v4().to_string();
        live.turn_index = 2;

        db.save_autosave(&autosaved, &[], true, false).unwrap();
        let next = MatchState::new(GameMode::FreePlay, 0, false, false);
        db.archive_and_save_new_match(&live, &[], &next, true).unwrap();

        let mut saved_ids = db.list_matches().unwrap().into_iter().map(|item| item.id).collect::<Vec<_>>();
        saved_ids.sort();
        let mut expected_ids = vec![autosaved.id.clone(), live.id.clone()];
        expected_ids.sort();
        assert_eq!(saved_ids, expected_ids);

        let active = db.load_autosave().unwrap().unwrap();
        assert_eq!(active.state.id, next.id);
        assert!(active.pending_steps.is_empty());
        assert!(!active.dice_swapped);
        assert!(active.vs_computer);
    }

    #[test]
    fn saved_match_switch_atomically_archives_outgoing_and_activates_selected() {
        let mut db = Database::open_in_memory().unwrap();
        let mut outgoing = MatchState::new(GameMode::MatchPlay, 7, false, false);
        outgoing.turn_index = 4;
        outgoing.phase = TurnPhase::NeedRollOrDouble;
        let mut selected = MatchState::new(GameMode::MoneyGame, 0, true, true);
        selected.turn_index = 9;
        selected.phase = TurnPhase::NeedRollOrDouble;
        db.save_match(&selected).unwrap();
        let pending = vec![CheckerStep { from: 24, to: 23, hit: false }];
        db.save_autosave(&outgoing, &pending, true, false).unwrap();

        db.archive_and_activate_saved_match(&outgoing, &pending, &selected, true).unwrap();

        let archived = db.load_match(&outgoing.id).unwrap();
        assert_eq!(archived.turn_index, outgoing.turn_index);
        let active = db.load_autosave().unwrap().unwrap();
        assert_eq!(active.state.id, selected.id);
        assert_eq!(active.state.turn_index, selected.turn_index);
        assert!(active.pending_steps.is_empty());
        assert!(!active.dice_swapped);
        assert!(active.vs_computer);
        assert_eq!(db.load_match(&selected.id).unwrap().turn_index, selected.turn_index);
    }

    #[test]
    fn failed_saved_match_switch_rolls_back_outgoing_archive_and_keeps_old_autosave() {
        let mut db = Database::open_in_memory().unwrap();
        let mut outgoing = MatchState::new(GameMode::MatchPlay, 5, false, false);
        outgoing.turn_index = 3;
        outgoing.phase = TurnPhase::NeedRollOrDouble;
        let selected = MatchState::new(GameMode::FreePlay, 0, false, false);
        db.save_match(&selected).unwrap();
        db.save_autosave(&outgoing, &[], false, false).unwrap();
        db.conn.execute_batch(
            "CREATE TRIGGER reject_saved_match_activation
             BEFORE UPDATE ON active_autosave
             BEGIN SELECT RAISE(ABORT, 'forced activation failure'); END;"
        ).unwrap();

        assert!(db.archive_and_activate_saved_match(&outgoing, &[], &selected, false).is_err());
        assert!(db.load_match(&outgoing.id).is_err(), "outgoing archive must roll back");
        let active = db.load_autosave().unwrap().unwrap();
        assert_eq!(active.state.id, outgoing.id);
        assert_eq!(active.state.turn_index, outgoing.turn_index);
    }

    #[test]
    fn home_start_fresh_archives_old_match_and_persists_clean_free_play_state() {
        let mut db = Database::open_in_memory().unwrap();
        let mut previous = MatchState::new(GameMode::MatchPlay, 7, false, false);
        previous.turn_index = 2;
        previous.phase = TurnPhase::NeedRollOrDouble;
        let pending = vec![];
        db.save_autosave(&previous, &pending, true, true).unwrap();

        let next = MatchState::new(GameMode::FreePlay, 0, false, false);
        db.archive_and_save_new_match(&previous, &pending, &next, false).unwrap();

        let archived = db.load_match(&previous.id).unwrap();
        assert_eq!(
            serde_json::to_string(&archived).unwrap(),
            serde_json::to_string(&previous).unwrap()
        );
        let active = db.load_autosave().unwrap().expect("new Free Play autosave");
        assert_eq!(
            serde_json::to_string(&active.state).unwrap(),
            serde_json::to_string(&next).unwrap()
        );
        assert!(active.pending_steps.is_empty());
        assert!(!active.dice_swapped);
        assert!(!active.vs_computer);
    }

    #[test]
    fn home_start_fresh_atomically_archives_resumable_autosave_and_clears_it() {
        let mut db = Database::open_in_memory().unwrap();
        let mut state = MatchState::new(GameMode::MatchPlay, 5, false, false);
        state.turn_index = 1;
        state.phase = TurnPhase::NeedRollOrDouble;
        db.save_autosave(&state, &[], true, false).unwrap();

        let archived = db.archive_and_clear_autosave().unwrap();
        assert_eq!(archived, Some(state.id.clone()));
        assert_eq!(serde_json::to_value(db.load_match(&state.id).unwrap()).unwrap(), serde_json::to_value(&state).unwrap());
        assert!(db.load_autosave().unwrap().is_none());
    }

    #[test]
    fn home_start_fresh_rolls_back_archive_if_autosave_cannot_be_cleared() {
        let mut db = Database::open_in_memory().unwrap();
        let mut state = MatchState::new(GameMode::MatchPlay, 5, false, false);
        state.turn_index = 1;
        state.phase = TurnPhase::NeedRollOrDouble;
        db.save_autosave(&state, &[], false, true).unwrap();
        db.conn.execute_batch(
            "CREATE TRIGGER reject_autosave_delete
             BEFORE DELETE ON active_autosave
             BEGIN SELECT RAISE(ABORT, 'forced delete failure'); END;"
        ).unwrap();

        assert!(db.archive_and_clear_autosave().is_err());
        assert!(db.load_match(&state.id).is_err(), "archive insert must roll back");
        assert_eq!(serde_json::to_value(db.load_autosave().unwrap().unwrap().state).unwrap(), serde_json::to_value(&state).unwrap());
    }

    #[test]
    fn failed_new_match_autosave_rolls_back_the_previous_match_archive() {
        let mut db = Database::open_in_memory().unwrap();
        let mut current = MatchState::new(GameMode::MatchPlay, 5, false, false);
        current.turn_index = 1;
        current.phase = TurnPhase::NeedRollOrDouble;
        db.save_autosave(&current, &[], false, true).unwrap();

        db.conn.execute_batch(
            "CREATE TRIGGER reject_new_match_autosave
             BEFORE INSERT ON active_autosave
             WHEN NEW.id = 'current'
             BEGIN SELECT RAISE(ABORT, 'forced autosave failure'); END;"
        ).unwrap();

        let next = MatchState::new(GameMode::FreePlay, 0, false, false);
        let result = db.archive_and_save_new_match(&current, &[], &next, true);
        assert!(result.is_err());

        // The archive write ran first inside the transaction, but must be rolled
        // back when installing the replacement autosave fails.
        assert!(db.load_match(&current.id).is_err());
        let autosave = db.load_autosave().unwrap().unwrap();
        assert_eq!(autosave.state.id, current.id);
        assert_eq!(serde_json::to_value(autosave.state).unwrap(), serde_json::to_value(&current).unwrap());
    }

    #[test]
    fn test_corrupted_autosave_returns_error_without_losing_matches_and_recovers() {
        let mut db = Database::open_in_memory().unwrap();
        let saved = MatchState::new(GameMode::MatchPlay, 5, false, false);
        db.save_match(&saved).unwrap();

        db.conn
            .execute(
                "INSERT INTO active_autosave (id, match_id, state_json, pending_steps_json, dice_swapped, vs_computer, updated_at)
                 VALUES ('current', 'bad-id', '{corrupted_json', '[]', 0, 1, '2026-01-01T00:00:00Z')",
                [],
            )
            .unwrap();

        let err = db.load_autosave().unwrap_err();
        assert!(err.contains("Corrupted autosave"));
        assert!(crate::commands::game_commands::archive_before_new_match(&db, &saved, &[]).is_err());
        assert!(crate::commands::game_commands::prepare_new_match_and_persist(
            &mut db,
            &saved,
            &[],
            true,
            GameMode::MatchPlay,
            5,
            false,
            false,
            None,
        )
        .is_err());
        assert_eq!(db.list_matches().unwrap().len(), 1);

        db.clear_autosave().unwrap();
        assert!(db.load_autosave().unwrap().is_none());
    }
}
