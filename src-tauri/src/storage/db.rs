use std::path::Path;
use chrono::Utc;
use rusqlite::{params, Connection};
use serde::{Deserialize, Serialize};

use crate::core::MatchState;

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
                ",
            )
            .map_err(|e| format!("Failed to initialize SQLite schema: {}", e))?;
        Ok(())
    }

    pub fn save_match(&self, state: &MatchState) -> Result<(), String> {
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
        let json_str: String = self
            .conn
            .query_row(
                "SELECT state_json FROM matches WHERE id = ?1",
                params![id],
                |row| row.get(0),
            )
            .map_err(|e| format!("Match '{}' not found: {}", id, e))?;

        serde_json::from_str(&json_str)
            .map_err(|e| format!("Failed to deserialize MatchState: {}", e))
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
}
