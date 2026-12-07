use serde::{Deserialize, Serialize};

use super::board::{Board, GameOutcomeType};
use super::dice::DiceRoll;
use super::match_state::{CubeDecisionContext, GameMode, MatchState, TurnPhase, TurnRecord};
use super::movegen::CheckerStep;
use super::ogid::{decode_ogid, encode_ogid};
use super::board::Player;

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct OgxmTurn {
    pub game_number: u32,
    pub turn_index: u32,
    pub player: Player,
    pub action_type: String,
    pub dice: Option<DiceRoll>,
    pub steps: Vec<CheckerStep>,
    #[serde(default)]
    pub board_before: Option<Board>,
    #[serde(default)]
    pub cube_context_before: Option<CubeDecisionContext>,
    #[serde(default)]
    pub settle_value_micropoints: Option<i64>,
    pub board_after: Board,
}

fn default_ogxm_cube_limit() -> u32 { 64 }

fn normalize_app_cube_limit(value: u32) -> u32 {
    match value {
        0 | 1 | 2 | 4 | 8 | 16 | 32 | 64 => value,
        _ => 64,
    }
}

fn normalize_hedgehog_cube_limit(value: Option<u64>) -> u32 {
    // HedgeHog validates the actual cube value against this numeric ceiling;
    // the ceiling itself is not restricted to powers of two.
    value.map(|v| v.min(u32::MAX as u64) as u32).unwrap_or(64)
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct OgxmMatch {
    pub format: String,
    pub id: String,
    pub mode: GameMode,
    pub target_score: u32,
    pub score: [u32; 2],
    #[serde(default)]
    pub ogxm_score_micropoints: [i64; 2],
    pub is_crawford: bool,
    pub crawford_used: bool,
    #[serde(default)]
    pub is_last_game: bool,
    #[serde(default)]
    pub max_games: Option<u32>,
    pub jacoby: bool,
    pub beaver: bool,
    #[serde(default)]
    pub raccoon: Option<bool>,
    #[serde(default = "default_ogxm_cube_limit")]
    pub cube_limit: u32,
    pub game_number: u32,
    pub turn_index: u32,
    pub current_ogid: String,
    #[serde(default)]
    pub current_phase: Option<TurnPhase>,
    pub moves: Vec<OgxmTurn>,
}

/// Exports a complete `MatchState` (metadata, current OGID, and full move history) into OGXM JSON.
pub fn encode_ogxm(state: &MatchState) -> Result<String, String> {
    let doc = OgxmMatch {
        format: "OGXM/1.0".to_string(),
        id: state.id.clone(),
        mode: state.mode,
        target_score: state.target_score,
        score: state.score,
        ogxm_score_micropoints: state.ogxm_score_micropoints,
        is_crawford: state.is_crawford,
        crawford_used: state.crawford_used,
        is_last_game: state.is_last_game,
        max_games: state.max_games,
        jacoby: state.jacoby,
        beaver: state.beaver,
        raccoon: Some(state.raccoon),
        cube_limit: state.cube_limit,
        game_number: state.game_number,
        turn_index: state.turn_index,
        current_ogid: encode_ogid(state),
        current_phase: Some(state.phase),
        moves: state
            .move_history
            .iter()
            .map(|r| OgxmTurn {
                game_number: r.game_number,
                turn_index: r.turn_index,
                player: r.player,
                action_type: r.action_type.clone(),
                dice: r.dice,
                steps: r.steps.clone(),
                board_before: r.board_before.clone(),
                cube_context_before: r.cube_context_before.clone(),
                settle_value_micropoints: r.settle_value_micropoints,
                board_after: r.board_after.clone(),
            })
            .collect(),
    };
    serde_json::to_string_pretty(&doc).map_err(|e| format!("Failed to serialize OGXM: {}", e))
}

/// Imports an OGXM JSON match document back into a full `MatchState`.
pub fn decode_ogxm(raw: &str) -> Result<MatchState, String> {
    let value: serde_json::Value = serde_json::from_str(raw.trim())
        .map_err(|e| format!("Invalid OGXM JSON: {}", e))?;
    // Text import accepts both the legacy app snapshot and HedgeHog's official
    // v1/v2 JSON projection, matching the binary-file import path.
    if value.get("ogxm").is_some() || value.get("games").is_some() {
        return decode_hedgehog_ogxm_projection(raw);
    }
    let doc: OgxmMatch =
        serde_json::from_value(value).map_err(|e| format!("Invalid OGXM JSON: {}", e))?;
    if !doc.format.starts_with("OGXM") {
        return Err(format!("Unsupported OGXM format header: {}", doc.format));
    }

    let mut state = decode_ogid(&doc.current_ogid)?;
    state.id = doc.id;
    state.mode = doc.mode;
    state.target_score = doc.target_score;
    state.score = doc.score;
    // Older app snapshots predate the micro-point field; seed their exact
    // integer score so subsequent live awards continue from the right total.
    state.ogxm_score_micropoints = if doc.ogxm_score_micropoints == [0, 0] && doc.score != [0, 0] {
        [doc.score[0] as i64 * 1_000_000, doc.score[1] as i64 * 1_000_000]
    } else {
        doc.ogxm_score_micropoints
    };
    state.is_crawford = doc.is_crawford;
    state.crawford_used = doc.crawford_used;
    state.is_last_game = doc.is_last_game;
    state.max_games = doc.max_games;
    state.jacoby = state.mode == GameMode::MoneyGame && doc.jacoby;
    state.beaver = state.mode == GameMode::MoneyGame && doc.beaver;
    state.raccoon = state.mode == GameMode::MoneyGame && doc.raccoon.unwrap_or(doc.beaver);
    state.cube_limit = normalize_app_cube_limit(doc.cube_limit);
    state.game_number = doc.game_number;
    state.turn_index = doc.turn_index;
    state.phase = doc.current_phase.unwrap_or(state.phase);
    state.move_history = doc
        .moves
        .into_iter()
        .map(|m| TurnRecord {
            game_number: m.game_number,
            turn_index: m.turn_index,
            player: m.player,
            action_type: m.action_type,
            dice: m.dice,
            steps: m.steps,
            board_before: m.board_before,
            cube_context_before: m.cube_context_before,
            settle_value_micropoints: m.settle_value_micropoints,
            board_after: m.board_after,
        })
        .collect();
    state.normalize_legacy_beaver_phase();
    Ok(state)
}


/// Imports HedgeHog's official OGXM JSON projection. Boards are reconstructed from
/// the codec's OGIDs and every checker play is matched against native legal moves.
/// Ports HedgeHog `js/ogxm-view/score.js` score helpers, `src/match/ogxm2_score.cpp` score walking,
/// and the fixed-point JSON conversion from `src/match/ogxm2_json.cpp` (MIT License).
fn clean_match_start_score(doc: &serde_json::Value, key: &str, index: usize, match_length: u32) -> u32 {
    let raw = doc.get("score_start")
        .and_then(serde_json::Value::as_array)
        .and_then(|scores| scores.get(index))
        .or_else(|| doc.get(key))
        .and_then(|v| v.as_f64().or_else(|| v.as_str().and_then(|s| s.parse::<f64>().ok())))
        .unwrap_or(0.0);
    let rounded = if raw.is_finite() { raw.round().max(0.0) as u32 } else { 0 };
    if match_length > 0 { rounded.min(match_length) } else { rounded }
}

fn cap_points_won(match_length: u32, winner_score_before: u32, raw_points: u32) -> u32 {
    if match_length > 0 {
        raw_points.min(match_length.saturating_sub(winner_score_before))
    } else {
        raw_points
    }
}

fn fixed_micro_points(value: &serde_json::Value) -> Option<i64> {
    // HedgeHog OGXM JSON spec J4: settlement equity is expressed to six decimals.
    // Match `fixed_of` in ogxm2_json.cpp (EQUITY_SCALE = 1e6, llround, finite/range check).
    let scaled = value.as_f64()? * 1_000_000.0;
    if !scaled.is_finite() || scaled.abs() > 9.0e15 {
        return None;
    }
    Some(scaled.round() as i64)
}

fn is_crawford_game(
    match_length: u32,
    white_score: u32,
    black_score: u32,
    crawford_used: bool,
) -> bool {
    match_length > 1
        && !crawford_used
        && (white_score == match_length - 1 || black_score == match_length - 1)
}

fn match_score_walk(
    games: &[serde_json::Value],
    match_length: u32,
    start: [u32; 2],
    crawford_before_start: bool,
) -> (Vec<[u32; 2]>, Vec<Option<u32>>, [u32; 2], Vec<bool>, bool, [i64; 2]) {
    const SCORE_UNIT: i64 = 1_000_000;
    let mut score = start;
    let mut score_micropoints = [start[0] as i64 * SCORE_UNIT, start[1] as i64 * SCORE_UNIT];
    let mut crawford_used = crawford_before_start;
    let mut score_after_games = Vec::with_capacity(games.len());
    let mut points_awarded = Vec::with_capacity(games.len());
    let mut crawford_by_game = Vec::with_capacity(games.len());
    for game in games {
        let at_crawford = is_crawford_game(match_length, score[0], score[1], crawford_used);
        crawford_by_game.push(at_crawford);
        crawford_used |= at_crawford;

        let winner = game.get("winner").and_then(serde_json::Value::as_u64);
        let raw_points = game.get("points_won").and_then(serde_json::Value::as_u64).map(|n| n as u32);
        let awarded = match winner {
            Some(0) => {
                if let Some(raw_points) = raw_points {
                    let points = cap_points_won(match_length, score[0], raw_points);
                    score[0] = score[0].saturating_add(points);
                    score_micropoints[0] = score_micropoints[0].saturating_add(points as i64 * SCORE_UNIT);
                    Some(points)
                } else {
                    score_micropoints[0] = score_micropoints[0].saturating_add(settlement_micropoints(game));
                    None
                }
            }
            Some(1) => {
                if let Some(raw_points) = raw_points {
                    let points = cap_points_won(match_length, score[1], raw_points);
                    score[1] = score[1].saturating_add(points);
                    score_micropoints[1] = score_micropoints[1].saturating_add(points as i64 * SCORE_UNIT);
                    Some(points)
                } else {
                    score_micropoints[1] = score_micropoints[1].saturating_add(settlement_micropoints(game));
                    None
                }
            }
            _ => None,
        };
        points_awarded.push(awarded);
        score_after_games.push(score);
    }
    (score_after_games, points_awarded, score, crawford_by_game, crawford_used, score_micropoints)
}

fn settlement_micropoints(game: &serde_json::Value) -> i64 {
    game.get("plies")
        .and_then(serde_json::Value::as_array)
        .into_iter()
        .flatten()
        .filter(|ply| ply.get("action_id").and_then(serde_json::Value::as_u64) == Some(34))
        .filter_map(|ply| ply.get("settle_value").and_then(fixed_micro_points))
        .fold(0i64, |total, value| total.saturating_add(value.saturating_abs()))
}

pub fn decode_hedgehog_ogxm_projection(raw: &str) -> Result<MatchState, String> {
    use super::movegen::generate_legal_moves;
    use serde_json::Value;

    let doc: Value = serde_json::from_str(raw)
        .map_err(|e| format!("Invalid HedgeHog OGXM projection: {e}"))?;
    if doc.get("replay_complete").and_then(Value::as_bool) == Some(false) {
        return Err("HedgeHog OGXM reports an incomplete match replay.".into());
    }
    if let Some(major) = doc.get("ogxm").and_then(|v| v.get("major")).and_then(Value::as_u64) {
        if major > 2 {
            return Err(format!("Unsupported OGXM major version {major}; this importer supports versions 1 and 2."));
        }
    }
    let variant_supported = match doc.get("variant") {
        None => true, // v1 projection compatibility
        Some(Value::String(name)) => name == "backgammon",
        Some(Value::Number(number)) => number.as_u64() == Some(0),
        _ => false,
    };
    if !variant_supported {
        return Err("Unsupported HedgeHog OGXM variant; this board supports standard 15-checker backgammon only.".into());
    }
    let games = doc.get("games").and_then(Value::as_array)
        .ok_or("HedgeHog OGXM projection has no games array.")?;
    if games.is_empty() {
        return Err("OGXM match contains no games.".into());
    }

    let match_length = doc.get("match_length").and_then(Value::as_u64).unwrap_or(0) as u32;
    let mode = if match_length > 0 { GameMode::MatchPlay } else { GameMode::MoneyGame };
    let jacoby_enabled = mode == GameMode::MoneyGame
        && doc.get("jacoby").and_then(Value::as_bool).unwrap_or(false);
    let beaver_enabled = mode == GameMode::MoneyGame
        && doc.get("beavers").and_then(Value::as_bool)
            .or_else(|| doc.get("beaver").and_then(Value::as_bool)).unwrap_or(false);
    let raccoon_enabled = mode == GameMode::MoneyGame
        && doc.get("raccoons").and_then(Value::as_bool).unwrap_or(false);
    let cube_limit = normalize_hedgehog_cube_limit(doc.get("cube_limit").and_then(Value::as_u64));
    let start_score = [
        clean_match_start_score(&doc, "white_score_start", 0, match_length),
        clean_match_start_score(&doc, "black_score_start", 1, match_length),
    ];
    let crawford_before_start = doc.get("crawford_before_start").and_then(Value::as_bool).unwrap_or(false);
    let (score_after_games, points_awarded, walked_score, crawford_by_game, crawford_used, ogxm_score_micropoints) =
        match_score_walk(games, match_length, start_score, crawford_before_start);
    let mut history: Vec<TurnRecord> = Vec::new();
    let mut final_state: Option<MatchState> = None;
    let mut after_beaver: bool;

    for (game_offset, game) in games.iter().enumerate() {
        after_beaver = false;
        let is_crawford = crawford_by_game[game_offset];
        let score_before_game = if game_offset == 0 {
            start_score
        } else {
            score_after_games[game_offset - 1]
        };
        let plies = game.get("plies").and_then(Value::as_array)
            .ok_or_else(|| format!("OGXM game {} has no plies array.", game_offset + 1))?;
        let game_number = game.get("game_index").and_then(Value::as_u64)
            .map(|n| n as u32 + 1).unwrap_or(game_offset as u32 + 1);

        for (ply_offset, ply) in plies.iter().enumerate() {
            let context = format!("Game {game_number}, ply {}", ply_offset + 1);
            let before_id = ply.get("ogid_before").and_then(Value::as_str)
                .ok_or_else(|| format!("{context} has no ogid_before."))?;
            let after_id = ply.get("ogid_after").and_then(Value::as_str)
                .ok_or_else(|| format!("{context} has no ogid_after."))?;
            let before = decode_ogid(before_id)
                .map_err(|e| format!("{context}: invalid pre-move OGID: {e}"))?;
            let mut after = decode_ogid(after_id)
                .map_err(|e| format!("{context}: invalid post-move OGID: {e}"))?;
            if !before.board.is_valid() || !after.board.is_valid() {
                return Err(format!("{context} contains an invalid checker count."));
            }

            let cube_value = before.cube.value.max(after.cube.value);
            if cube_value > cube_limit {
                return Err(format!(
                    "{context} uses cube value {cube_value} above configured cube limit {cube_limit}."
                ));
            }

            let action_id = ply.get("action_id").and_then(Value::as_u64)
                .ok_or_else(|| format!("{context} has no valid OGXM action_id."))? as u32;
            let beaver_was_immediate = after_beaver;
            let raccoon_is_legal = beaver_was_immediate && raccoon_enabled;

            // OGXM 2.3 markers carry no color and do not represent a played action.
            // Like HedgeHog's is_marker() branch, they must not close the immediate
            // Raccoon window after a completed Beaver.
            if matches!(action_id, 24 | 25 | 26 | 30) {
                final_state = Some(after);
                continue;
            }
            after_beaver = false;

            // JSON color is v1 polarity (1 = White, 0 = Black). An illegal
            // set-position belongs to decision_color, not its editing seat.

            let color_value = if action_id == 31 && ply.get("illegal").and_then(Value::as_bool) == Some(true) {
                ply.get("decision_color").and_then(Value::as_u64)
                    .or_else(|| ply.get("color").and_then(Value::as_u64))
            } else {
                ply.get("color").and_then(Value::as_u64)
            }.ok_or_else(|| format!("{context} has no player color."))?;
            let player = match color_value {
                1 => Player::White,
                0 => Player::Black,
                _ => return Err(format!("{context} has invalid color {color_value}.")),
            };
            if before.turn != player {
                return Err(format!("{context} player/color disagrees with ogid_before (expected {:?}, got {:?}).", before.turn, player));
            }

            let d1 = ply.get("d1").and_then(Value::as_u64).unwrap_or(0) as u8;
            let d2 = ply.get("d2").and_then(Value::as_u64).unwrap_or(0) as u8;
            let (action_type, dice, steps) = if action_id <= 20 {
                if !(1..=6).contains(&d1) || !(1..=6).contains(&d2) {
                    return Err(format!("{context} has invalid dice for OGXM roll action {action_id}."));
                }
                let roll = DiceRoll::new(d1, d2)?;
                if ply.get("unplayed_roll").and_then(Value::as_bool) == Some(true) {
                    ("unplayed_roll".to_string(), Some(roll), Vec::new())
                } else {
                    let legal = generate_legal_moves(&before.board, player, roll);
                    let matched = legal.into_iter().find(|candidate| candidate.resulting_board == after.board)
                        .ok_or_else(|| format!("{context} is not a legal {d1}-{d2} play or its resulting OGID does not match."))?;
                    ("move".to_string(), Some(roll), matched.steps)
                }
            } else {
                if action_id != 31 && action_id != 36 && before.board != after.board {
                    return Err(format!("{context} changes the board without a checker-play or position-edit action."));
                }
                let action = match action_id {
                    21 => "double_offer",
                    22 if beaver_was_immediate => return Err(format!("{context} cannot take after a beaver; OGXM records the beaver as the completed response.")),
                    22 => "double_take",
                    23 if beaver_was_immediate => return Err(format!("{context} cannot drop after a beaver; OGXM records the beaver as the completed response.")),
                    23 => "double_pass",
                    29 => "forfeit",
                    31 if ply.get("illegal").and_then(Value::as_bool) == Some(true) => "illegal_move",
                    31 => "position_edit",
                    32 if !beaver_enabled => return Err(format!("{context} uses Beaver but the OGXM rules do not enable it.")),
                    32 => "beaver_offer",
                    33 if raccoon_is_legal => "raccoon_offer",
                    33 => return Err(format!("{context} has a raccoon without an immediately preceding beaver.")),
                    34 => "settle",
                    36 => "cube_set",
                    37 => "pass",
                    _ => return Err(format!("{context} uses unsupported OGXM action_id {action_id}.")),
                };
                match action_id {
                    32 => {
                        let expected_cube = before.cube.value.saturating_mul(4);
                        if after.phase != TurnPhase::NeedRollOrDouble
                            || after.turn != player.opponent()
                            || after.cube.value != expected_cube
                            || after.cube.owner != Some(player)
                            || after.cube.offered_by.is_some()
                        {
                            return Err(format!("{context} has an invalid HedgeHog Beaver transition."));
                        }
                        after_beaver = true;
                    }
                    33 => {
                        let expected_cube = before.cube.value.saturating_mul(2);
                        if after.phase != TurnPhase::NeedRollOrDouble
                            || after.turn != player
                            || after.cube.value != expected_cube
                            || after.cube.owner != Some(player)
                            || after.cube.offered_by.is_some()
                        {
                            return Err(format!("{context} has an invalid HedgeHog Raccoon transition."));
                        }
                    }
                    _ => {}
                }
                let dice = if action_id == 31 && (1..=6).contains(&d1) && (1..=6).contains(&d2) {
                    Some(DiceRoll::new(d1, d2)?)
                } else {
                    None
                };
                (action.to_string(), dice, Vec::new())
            };

            let mut context_before = before.clone();
            context_before.mode = mode;
            context_before.target_score = match_length;
            context_before.score = score_before_game;
            context_before.is_crawford = is_crawford;
            context_before.jacoby = jacoby_enabled;
            context_before.beaver = beaver_enabled;
            context_before.raccoon = raccoon_enabled;
            context_before.cube_limit = cube_limit;

            history.push(TurnRecord {
                game_number,
                turn_index: before.turn_index.saturating_add(1),
                player,
                action_type,
                dice,
                steps,
                board_before: Some(before.board.clone()),
                cube_context_before: Some(context_before.cube_decision_context()),
                settle_value_micropoints: if action_id == 34 {
                    ply.get("settle_value").and_then(fixed_micro_points)
                } else {
                    None
                },
                board_after: after.board.clone(),
            });
            final_state = Some(after);
        }

        // OGXM's replay view leaves a forfeit ply's OGID in its
        // pre-action phase. The GAME record is authoritative for the result.
        if let Some(mut game_end) = final_state.take() {
            if let Some(winner_code) = game.get("winner").and_then(Value::as_u64) {
                let winner = match winner_code {
                    0 => Player::White,
                    1 => Player::Black,
                    _ => return Err(format!("Game {game_number} has invalid winner code {winner_code}.")),
                };
                // A settled game has no `points_won`; do not invent a one-point result.
                let points = points_awarded[game_offset].unwrap_or(0);
                let score_after = score_after_games[game_offset];
                let match_reached = mode == GameMode::MatchPlay
                    && game_offset + 1 == games.len()
                    && (score_after[0] >= match_length || score_after[1] >= match_length);
                game_end.phase = if match_reached {
                    TurnPhase::MatchOver
                } else {
                    TurnPhase::GameOver
                };
                let outcome = game_end.board.outcome()
                    .map(|(_, kind)| kind).unwrap_or(GameOutcomeType::Normal);
                game_end.last_game_winner = Some((winner, outcome, points));
            }
            final_state = Some(game_end);
        }
    }

    let mut state = final_state.ok_or("OGXM match has no replayable plies.")?;
    state.mode = mode;
    state.target_score = if mode == GameMode::MatchPlay { match_length.max(1) } else { 0 };
    state.score = walked_score;
    state.ogxm_score_micropoints = ogxm_score_micropoints;
    state.jacoby = jacoby_enabled;
    state.beaver = beaver_enabled;
    state.raccoon = raccoon_enabled;
    state.cube_limit = cube_limit;
    state.is_crawford = mode == GameMode::MatchPlay
        && games.last().and_then(|g| g.get("is_crawford"))
            .and_then(Value::as_bool).unwrap_or(false);
    state.crawford_used = mode == GameMode::MatchPlay && crawford_used;
    state.is_last_game = doc.get("is_last_game").and_then(Value::as_bool).unwrap_or(false);
    state.max_games = doc.get("max_games").and_then(Value::as_u64).map(|n| n as u32);
    state.game_number = games.last().and_then(|g| g.get("game_index"))
        .and_then(Value::as_u64).map(|n| n as u32 + 1).unwrap_or(games.len() as u32);
    state.move_history = history;
    Ok(state)
}

#[cfg(test)]
mod hedgehog_projection_tests {
    use super::*;

    #[test]
    fn match_score_walk_caps_overshoot_and_seeds_from_transcription_start() {
        let games = serde_json::json!([
            {"winner":0,"points_won":4},
            {"winner":1,"points_won":2},
            {"winner":0,"points_won":3}
        ]);
        let (after, awarded, final_score, crawford_flags, crawford_used, _) = match_score_walk(
            games.as_array().unwrap(), 7, [3, 2], false,
        );
        assert_eq!(after, vec![[7, 2], [7, 4], [7, 4]]);
        assert_eq!(awarded, vec![Some(4), Some(2), Some(0)]);
        assert_eq!(final_score, [7, 4]);
        assert_eq!(crawford_flags, vec![false, false, false]);
        assert!(!crawford_used);
    }

    #[test]
    fn ogxm2_score_start_array_takes_precedence_and_is_clamped() {
        let doc = serde_json::json!({
            "score_start": [9, -2],
            "white_score_start": 3,
            "black_score_start": 4
        });
        assert_eq!(clean_match_start_score(&doc, "white_score_start", 0, 7), 7);
        assert_eq!(clean_match_start_score(&doc, "black_score_start", 1, 7), 0);
    }

    #[test]
    fn match_score_walk_keeps_money_session_points_uncapped() {
        let games = serde_json::json!([{"winner":0,"points_won":4}]);
        let (after, awarded, final_score, crawford_flags, crawford_used, micros) =
            match_score_walk(games.as_array().unwrap(), 0, [3, 2], false);
        assert_eq!(after, vec![[7, 2]]);
        assert_eq!(awarded, vec![Some(4)]);
        assert_eq!(final_score, [7, 2]);
        assert_eq!(micros, [7_000_000, 2_000_000]);
        assert_eq!(crawford_flags, vec![false]);
        assert!(!crawford_used);
    }

    #[test]
    fn score_walk_preserves_settlement_to_six_decimal_places_and_uses_game_winner() {
        let games = serde_json::json!([{
            "winner": 1,
            "plies": [
                {"action_id": 34, "color": 0, "settle_value": -1.234567},
                {"action_id": 21, "color": 1, "settle_value": 9.876543}
            ]
        }]);
        let (after, awarded, final_score, flags, used, micros) =
            match_score_walk(games.as_array().unwrap(), 0, [0, 0], false);
        assert_eq!(after, vec![[0, 0]]);
        assert_eq!(awarded, vec![None]);
        assert_eq!(final_score, [0, 0]);
        assert_eq!(flags, vec![false]);
        assert!(!used);
        // HedgeHog walk_scores adds abs(settle_value) only for Action_settle,
        // to the game winner's score, in SCORE_UNIT=1_000_000 units.
        assert_eq!(micros, [0, 1_234_567]);
    }

    #[test]
    fn score_walk_marks_crawford_once_and_respects_crawford_before_start() {
        let games = serde_json::json!([
            {"winner":0,"points_won":1},
            {"winner":1,"points_won":1}
        ]);
        let (after, _, final_score, flags, used, _) =
            match_score_walk(games.as_array().unwrap(), 7, [6, 3], false);
        assert_eq!(flags, vec![true, false]);
        assert!(used);
        assert_eq!(after, vec![[7, 3], [7, 4]]);
        assert_eq!(final_score, [7, 4]);

        let (_, _, _, flags_after_crawford, used_after_crawford, _) =
            match_score_walk(games.as_array().unwrap(), 7, [6, 3], true);
        assert_eq!(flags_after_crawford, vec![false, false]);
        assert!(used_after_crawford);
    }

    #[test]
    fn score_walk_does_not_invent_a_point_when_points_won_is_missing() {
        let games = serde_json::json!([{"winner":0}]);
        let (_, awarded, final_score, _, _, micros) =
            match_score_walk(games.as_array().unwrap(), 0, [0, 0], false);
        assert_eq!(awarded, vec![None]);
        assert_eq!(final_score, [0, 0]);
        assert_eq!(micros, [0, 0]);
    }

    #[test]
    fn imports_real_hedgehog_projection_ply_and_reconstructs_legal_steps() {
        let projection = r#"{
            "match_length":3,"white_score":0,"black_score":0,"jacoby":false,"replay_complete":true,
            "games":[{"game_index":0,"is_crawford":false,"plies":[{
                "action_id":17,"color":1,"d1":4,"d2":6,
                "moves":[{"from":12,"pips":4},{"from":1,"pips":6}],
                "ogid_before":"11ccccchhhjjjjj:66666888dddddoo:N0N:46:B:IB:0:0:3:0",
                "ogid_after":"17ccccghhhjjjjj:66666888dddddoo:N0N::W:C:0:0:3:1"
            }]}]
        }"#;
        let state = decode_hedgehog_ogxm_projection(projection).unwrap();
        assert_eq!(state.move_history.len(), 1);
        assert_eq!(state.move_history[0].player, Player::White);
        assert_eq!(state.move_history[0].dice, Some(DiceRoll::new(4, 6).unwrap()));
        assert_eq!(state.move_history[0].board_after, state.board);
        assert!(!state.move_history[0].steps.is_empty());
    }

    #[test]
    fn imports_hedgehog_forced_pass_as_a_real_empty_checker_turn() {
        let projection = r#"{
            "match_length":3,"white_score":0,"black_score":0,"replay_complete":true,
            "games":[{"game_index":0,"plies":[{
                "action_id":5,"color":1,"d1":1,"d2":6,"moves":[],
                "ogid_before":"0cccccghhhjjjjj:11223366dddddoo:N0N:16:B:R:0:0:3:4",
                "ogid_after":"0cccccghhhjjjjj:11223366dddddoo:N0N::W:C:0:0:3:5"
            }]}]
        }"#;
        let state = decode_hedgehog_ogxm_projection(projection).unwrap();
        assert_eq!(state.move_history.len(), 1);
        assert_eq!(state.move_history[0].action_type, "move");
        assert!(state.move_history[0].steps.is_empty());
        assert_eq!(state.move_history[0].board_before, Some(state.move_history[0].board_after.clone()));
    }

    #[test]
    fn imports_official_unplayed_roll_and_plural_beavers_rule() {
        let mut before = MatchState::new(GameMode::MoneyGame, 0, false, false);
        before.phase = TurnPhase::NeedMove;
        before.turn = Player::White;
        before.dice = Some(DiceRoll::new(4, 6).unwrap());
        let before_id = encode_ogid(&before);

        let mut after = before.clone();
        after.phase = TurnPhase::NeedRollOrDouble;
        after.turn = Player::Black;
        after.dice = None;
        after.turn_index = 1;
        let after_id = encode_ogid(&after);

        let projection = format!(r#"{{
            "ogxm":{{"major":2,"minor":3}},
            "variant":"backgammon",
            "match_length":0,
            "beavers":true,
            "replay_complete":true,
            "games":[{{"game_index":0,"plies":[{{
                "action_id":17,"color":1,"d1":4,"d2":6,"moves":[],
                "unplayed_roll":true,
                "ogid_before":"{before_id}",
                "ogid_after":"{after_id}"
            }}]}}]
        }}"#);
        let state = decode_hedgehog_ogxm_projection(&projection).unwrap();
        assert!(state.beaver);
        assert_eq!(state.move_history[0].action_type, "unplayed_roll");
        assert!(state.move_history[0].steps.is_empty());
    }

    fn beaver_raccoon_projection(cube_limit: u32) -> String {
        let mut start = MatchState::new(GameMode::MoneyGame, 0, false, false);
        start.phase = TurnPhase::NeedRollOrDouble;
        start.turn = Player::White;
        let start_id = encode_ogid(&start);

        let mut offered = start.clone();
        offered.phase = TurnPhase::CubeOffered;
        offered.turn = Player::Black;
        offered.cube.offered_by = Some(Player::White);
        let offered_id = encode_ogid(&offered);

        let mut beavered = offered.clone();
        beavered.phase = TurnPhase::NeedRollOrDouble;
        beavered.turn = Player::White;
        beavered.cube.value = 4;
        beavered.cube.owner = Some(Player::Black);
        beavered.cube.offered_by = None;
        beavered.move_history.push(TurnRecord {
            game_number: 1, turn_index: 0, player: Player::Black,
            action_type: "beaver_offer".into(), dice: None, steps: vec![],
            board_before: Some(Board::standard()),
            cube_context_before: Some(offered.cube_decision_context()),
            settle_value_micropoints: None,
            board_after: Board::standard(),
        });
        let beavered_id = encode_ogid(&beavered);

        let mut raccooned = beavered.clone();
        raccooned.turn = Player::White;
        raccooned.cube.value = 8;
        raccooned.cube.owner = Some(Player::White);
        raccooned.move_history.push(TurnRecord {
            game_number: 1, turn_index: 0, player: Player::White,
            action_type: "raccoon_offer".into(), dice: None, steps: vec![],
            board_before: Some(Board::standard()),
            cube_context_before: Some(beavered.cube_decision_context()),
            settle_value_micropoints: None,
            board_after: Board::standard(),
        });
        let raccooned_id = encode_ogid(&raccooned);

        format!(r#"{{
            "ogxm":{{"major":2,"minor":3}},
            "variant":"backgammon","match_length":0,"replay_complete":true,
            "beavers":true,"raccoons":true,"cube_limit":{cube_limit},
            "games":[{{"game_index":0,"plies":[
                {{"action_id":21,"color":1,"ogid_before":"{start_id}","ogid_after":"{offered_id}"}},
                {{"action_id":32,"color":0,"ogid_before":"{offered_id}","ogid_after":"{beavered_id}"}},
                {{"action_id":24,"ogid_before":"{beavered_id}","ogid_after":"{beavered_id}"}},
                {{"action_id":33,"color":1,"ogid_before":"{beavered_id}","ogid_after":"{raccooned_id}"}}
            ]}}]
        }}"#)
    }

    fn double_take_projection(cube_limit: u32) -> String {
        let mut start = MatchState::new(GameMode::MoneyGame, 0, false, false);
        start.phase = TurnPhase::NeedRollOrDouble;
        start.turn = Player::White;
        let start_id = encode_ogid(&start);

        let mut offered = start.clone();
        offered.phase = TurnPhase::CubeOffered;
        offered.turn = Player::Black;
        offered.cube.offered_by = Some(Player::White);
        let offered_id = encode_ogid(&offered);

        let mut taken = offered.clone();
        taken.phase = TurnPhase::NeedRollOrDouble;
        taken.turn = Player::White;
        taken.cube.value = 2;
        taken.cube.owner = Some(Player::Black);
        taken.cube.offered_by = None;
        taken.move_history.push(TurnRecord {
            game_number: 1, turn_index: 0, player: Player::Black,
            action_type: "double_take".into(), dice: None, steps: vec![],
            board_before: Some(Board::standard()),
            cube_context_before: Some(offered.cube_decision_context()),
            settle_value_micropoints: None,
            board_after: Board::standard(),
        });
        let taken_id = encode_ogid(&taken);

        format!(r#"{{
            "ogxm":{{"major":2,"minor":3}},
            "variant":"backgammon","match_length":0,"replay_complete":true,
            "cube_limit":{cube_limit},
            "games":[{{"game_index":0,"plies":[
                {{"action_id":21,"color":1,"ogid_before":"{start_id}","ogid_after":"{offered_id}"}},
                {{"action_id":22,"color":0,"ogid_before":"{offered_id}","ogid_after":"{taken_id}"}}
            ]}}]
        }}"#)
    }

    #[test]
    fn beaver_and_raccoon_follow_ogxm_completed_response_semantics() {
        let projection = beaver_raccoon_projection(16);
        let expected_final_ogid = serde_json::from_str::<serde_json::Value>(&projection).unwrap()["games"][0]["plies"][3]["ogid_after"]
            .as_str().unwrap().to_string();
        let state = decode_hedgehog_ogxm_projection(&projection).unwrap();
        assert_eq!(state.phase, TurnPhase::NeedRollOrDouble);
        assert_eq!(state.turn, Player::White);
        assert_eq!(state.cube.value, 8);
        assert_eq!(state.cube.owner, Some(Player::White));
        assert_eq!(state.cube.offered_by, None);
        assert!(state.raccoon);
        assert_eq!(state.cube_limit, 16);
        let beaver_context = state.move_history[1].cube_context_before.as_ref().unwrap();
        assert_eq!(beaver_context.mode, GameMode::MoneyGame);
        assert_eq!(beaver_context.cube_limit, 16);
        assert!(beaver_context.beaver);
        assert!(beaver_context.raccoon);
        assert_eq!(state.move_history[1].action_type, "beaver_offer");
        assert_eq!(state.move_history[2].action_type, "raccoon_offer");
        assert_eq!(encode_ogid(&state), expected_final_ogid);
    }

    #[test]
    fn preserves_explicit_hedgehog_cube_limit_ceilings() {
        assert_eq!(normalize_hedgehog_cube_limit(None), 64);
        assert_eq!(normalize_hedgehog_cube_limit(Some(0)), 0);
        assert_eq!(normalize_hedgehog_cube_limit(Some(3)), 3);
        assert_eq!(normalize_hedgehog_cube_limit(Some(128)), 128);
        assert_eq!(
            normalize_hedgehog_cube_limit(Some(u32::MAX as u64 + 1)),
            u32::MAX
        );
    }

    #[test]
    fn accepts_double_take_within_a_non_power_of_two_cube_limit() {
        assert!(decode_hedgehog_ogxm_projection(&double_take_projection(3)).is_ok());
    }

    #[test]
    fn rejects_zero_cube_limit_with_a_nonzero_initial_cube() {
        let error = decode_hedgehog_ogxm_projection(&double_take_projection(0)).unwrap_err();
        assert!(error.contains("cube value 1 above configured cube limit 0"));
    }

    #[test]
    fn rejects_beaver_above_the_configured_cube_limit() {
        let error = decode_hedgehog_ogxm_projection(&beaver_raccoon_projection(2)).unwrap_err();
        assert!(error.contains("cube value 4 above configured cube limit 2"));
    }

    #[test]
    fn rejects_raccoon_above_the_configured_cube_limit() {
        let error = decode_hedgehog_ogxm_projection(&beaver_raccoon_projection(4)).unwrap_err();
        assert!(error.contains("cube value 8 above configured cube limit 4"));
    }

    #[test]
    fn rejects_double_take_above_the_configured_cube_limit() {
        let error = decode_hedgehog_ogxm_projection(&double_take_projection(1)).unwrap_err();
        assert!(error.contains("cube value 2 above configured cube limit 1"));
    }

    #[test]
    fn rejects_unsupported_ogxm_variants_instead_of_importing_them_as_backgammon() {
        let projection = r#"{"variant":"hypergammon","games":[]}"#;
        assert!(decode_hedgehog_ogxm_projection(projection)
            .unwrap_err().contains("variant"));
    }

    #[test]
    fn replays_official_open_gammon_money_fixture_and_restores_forfeit_terminal_state() {
        let projection = include_str!("../../../reference/hedgehog-public-source/extracted/hedgehog-public-main/js/ogxm-view/tests/fixtures/opengammon_money.json");
        let state = decode_ogxm(projection).unwrap();
        assert_eq!(state.move_history.len(), 98);
        assert_eq!(state.move_history.last().unwrap().action_type, "forfeit");
        assert_eq!(state.phase, TurnPhase::GameOver);
        assert_eq!(state.last_game_winner, Some((Player::White, GameOutcomeType::Normal, 1)));
        assert_eq!(state.score, [65, 8]);
        assert!(!state.beaver);
    }
}

#[cfg(test)]
mod pre_action_board_ogxm_tests {
    use super::*;
    use crate::core::match_state::GameMode;

    fn sample_match() -> MatchState {
        let mut state = MatchState::new(GameMode::FreePlay, 0, false, false);
        let cube_context_before = state.cube_decision_context();
        state.move_history.push(TurnRecord {
            game_number: 1,
            turn_index: 1,
            player: Player::White,
            action_type: "move".into(),
            dice: None,
            steps: vec![],
            board_before: Some(Board::standard()),
            cube_context_before: Some(cube_context_before),
            settle_value_micropoints: None,
            board_after: Board::standard(),
        });
        state
    }

    #[test]
    fn ogxm_round_trip_preserves_pre_action_board() {
        let encoded = encode_ogxm(&sample_match()).unwrap();
        let decoded = decode_ogxm(&encoded).unwrap();
        assert_eq!(decoded.move_history[0].board_before, Some(Board::standard()));
    }

    #[test]
    fn ogxm_round_trip_preserves_signed_settlement_and_micro_point_score() {
        let mut state = sample_match();
        state.move_history[0].action_type = "settle".into();
        state.move_history[0].settle_value_micropoints = Some(-1_234_567);
        state.ogxm_score_micropoints = [0, 1_234_567];

        let decoded = decode_ogxm(&encode_ogxm(&state).unwrap()).unwrap();
        assert_eq!(decoded.move_history[0].settle_value_micropoints, Some(-1_234_567));
        assert_eq!(decoded.ogxm_score_micropoints, [0, 1_234_567]);
    }

    #[test]
    fn legacy_app_ogxm_seeds_micro_points_from_integer_score() {
        let mut value: serde_json::Value =
            serde_json::from_str(&encode_ogxm(&sample_match()).unwrap()).unwrap();
        value.as_object_mut().unwrap().remove("ogxm_score_micropoints");
        value["score"] = serde_json::json!([3, 2]);

        let decoded = decode_ogxm(&value.to_string()).unwrap();
        assert_eq!(decoded.ogxm_score_micropoints, [3_000_000, 2_000_000]);
    }

    #[test]
    fn ogxm_round_trip_preserves_pending_beaver_phase() {
        let mut state = sample_match();
        state.phase = TurnPhase::NeedRollOrDouble;
        state.turn = Player::White;
        state.cube.value = 4;
        state.cube.owner = Some(Player::Black);
        state.cube.offered_by = None;

        let decoded = decode_ogxm(&encode_ogxm(&state).unwrap()).unwrap();
        assert_eq!(decoded.phase, TurnPhase::NeedRollOrDouble);
        assert_eq!(decoded.turn, Player::White);
        assert_eq!(decoded.cube.value, 4);
        assert_eq!(decoded.cube.offered_by, None);
    }

    #[test]
    fn ogxm_round_trip_preserves_historical_cube_context() {
        let decoded = decode_ogxm(&encode_ogxm(&sample_match()).unwrap()).unwrap();
        let context = decoded.move_history[0].cube_context_before.as_ref().unwrap();
        assert_eq!(context.cube.value, 1);
        assert_eq!(context.mode, GameMode::FreePlay);
    }

    #[test]
    fn legacy_ogxm_without_pre_action_board_still_imports() {
        let encoded = encode_ogxm(&sample_match()).unwrap();
        let mut value: serde_json::Value = serde_json::from_str(&encoded).unwrap();
        value["moves"][0]
            .as_object_mut()
            .unwrap()
            .remove("board_before");
        value["moves"][0]
            .as_object_mut()
            .unwrap()
            .remove("cube_context_before");
        value.as_object_mut().unwrap().remove("current_phase");
        let decoded = decode_ogxm(&value.to_string()).unwrap();
        assert!(decoded.move_history[0].board_before.is_none());
    }
}


#[cfg(test)]
mod legacy_beaver_ogxm_tests {
    use super::*;

    #[test]
    fn legacy_pending_beaver_ogxm_import_normalizes_to_the_hedgehog_position() {
        let mut state = MatchState::new(GameMode::MoneyGame, 0, false, true);
        state.phase = TurnPhase::NeedRollOrDouble;
        state.offer_double().unwrap();
        state.respond_double(true, true).unwrap();
        // Recreate the legacy app format that serialized Beaver as a pending decision.
        state.phase = TurnPhase::BeaverOffered;
        state.cube.offered_by = Some(Player::Black);

        let raw = encode_ogxm(&state).unwrap();
        let restored = decode_ogxm(&raw).unwrap();
        assert_eq!(restored.phase, TurnPhase::NeedRollOrDouble);
        assert_eq!(restored.turn, Player::White);
        assert_eq!(restored.cube.value, 4);
        assert_eq!(restored.cube.owner, Some(Player::Black));
        assert_eq!(restored.cube.offered_by, None);
        assert!(restored.can_raccoon());
    }
}
